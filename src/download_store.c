#define _POSIX_C_SOURCE 200809L
#include "download.h"
#include "download_repository.h"
#include "durable.h"
#include "store_limits.h"
#include <stdlib.h>
#include <inttypes.h>
#include <openssl/rand.h>
typedef DownloadReceipt Receipt;
static Durable journal = {-1, 0, 0};
static char journal_path[4096];
static Receipt *receipts;
static size_t count, capacity;
static uint64_t *totals;
static size_t total_capacity;
static int reserve(void) {
    if (count < capacity)
        return 1;
    size_t next = capacity ? capacity * 2 : 128;
    if (next < capacity || next > SIZE_MAX / sizeof(*receipts))
        return 0;
    Receipt *p = realloc(receipts, next * sizeof(*p));
    if (!p)
        return 0;
    receipts = p;
    capacity = next;
    return 1;
}
/* Validate and reserve before append. Publishing a synced record must not
 * depend on another allocation or parse. Replay uses the same decoder. */
static int prepare_receipt(const DurableRow *row, Receipt *out) {
    Receipt r = {0};
    int n = 0;
    if ((row->kind != 'D' && row->kind != 'd') || row->actor || !row->target ||
        row->target > VAULT_ID_MAX ||
        (row->kind == 'D'
             ? sscanf(row->text, "%79s %32s %u%n", r.subject, r.token, &r.size, &n) != 3
             : sscanf(row->text, "%79s %32s %u %11s%n", r.subject, r.token, &r.size, r.protocol,
                      &n) != 4) ||
        row->text[n] || !download_token_valid(r.token) || r.size > VAULT_MAX_BYTES || !reserve())
        return 0;
    if (row->kind == 'D')
        strcpy(r.protocol, "UNKNOWN");
    if (strcmp(r.protocol, "UNKNOWN") && strcmp(r.protocol, "LINE") &&
        strcmp(r.protocol, "ZMODEM") && strcmp(r.protocol, "XMODEM") &&
        strcmp(r.protocol, "YMODEM") && strcmp(r.protocol, "YMODEM-G") &&
        strcmp(r.protocol, "MLINK") && strcmp(r.protocol, "TEXT") &&
        strcmp(r.protocol, "XMODEM-SUM") && strcmp(r.protocol, "XMODEM-1K"))
        return 0;
    if (!store_reserve((void **)&totals, &total_capacity, (size_t)row->target + 1,
                       sizeof(*totals)) ||
        totals[row->target] == UINT64_MAX)
        return 0;
    r.file = row->target;
    *out = r;
    return 1;
}
static void publish_receipt(Receipt r, uint64_t at) {
    r.at = at;
    receipts[count++] = r;
    totals[r.file]++;
}
static int apply(void *unused, const DurableRow *row) {
    (void)unused;
    int n = 0;
    if (row->kind == 'S') {
        uint64_t total;
        char canonical[24];
        if (count || row->actor || !row->target || row->target > VAULT_ID_MAX ||
            !store_reserve((void **)&totals, &total_capacity, (size_t)row->target + 1,
                           sizeof(*totals)) ||
            totals[row->target] || sscanf(row->text, "%" SCNu64 "%n", &total, &n) != 1 ||
            row->text[n] || !total)
            return 0;
        snprintf(canonical, sizeof(canonical), "%" PRIu64, total);
        if (strcmp(canonical, row->text))
            return 0;
        totals[row->target] = total;
        return 1;
    }
    Receipt r;
    if (!prepare_receipt(row, &r))
        return 0;
    publish_receipt(r, row->time);
    return 1;
}
int download_repository_open(const char *directory) {
    download_repository_close();
    char path[4096];
    int n = snprintf(path, sizeof(path), "%s/downloads.dat", directory);
    if (n > 0 && (size_t)n < sizeof(path))
        strcpy(journal_path, path);
    return n > 0 && (size_t)n < sizeof(path) && dj_open(&journal, path, "LNDOWN01", apply, NULL);
}
void download_repository_close(void) {
    dj_close(&journal);
    free(receipts);
    receipts = NULL;
    count = capacity = 0;
    free(totals);
    totals = NULL;
    total_capacity = 0;
}

int download_repository_ready(void) {
    return journal.fd >= 0 && !journal.broken;
}
size_t download_repository_count(void) {
    return count;
}
int download_repository_get(size_t index, DownloadReceipt *out) {
    if (!out)
        return 0;
    memset(out, 0, sizeof(*out));
    if (!download_repository_ready() || index >= count)
        return 0;
    *out = receipts[index];
    return 1;
}
static void encode_receipt(DurableRow *row, const Receipt *r) {
    row->kind = 'd';
    row->target = r->file;
    snprintf(row->text, sizeof(row->text), "%s %s %u %s", r->subject, r->token, r->size,
             r->protocol);
}
int download_repository_append(const DownloadReceipt *r) {
    Receipt staged;
    DurableRow row = {0};
    encode_receipt(&row, r);
    if (!prepare_receipt(&row, &staged) || !dj_append(&journal, &row)) {
        return 0;
    }
    publish_receipt(staged, row.time);
    return 1;
}
static int download_snapshot(Durable *d, const DurableRow *r) {
    size_t n = strlen(r->text);
    if (n > DJ_TEXT) {
        return 0;
    }
    return dj_snapshot(d->fd, r->kind, ++d->sequence, r->actor, r->target, r->time, r->text, n);
}
typedef struct {
    unsigned char *keep;
    uint64_t *per_file;
    size_t kept;
} Retention;

/* Select newest receipts per board. Do not touch the live journal if
 * selection fails, even after a full board has already been encountered. */
static int select_receipts(Vault *v, Retention *plan) {
    unsigned counts[1025] = {0};
    for (size_t i = count; i > 0; i--) {
        uint32_t file = receipts[i - 1].file;
        unsigned board, limit;
        if (!vault_log_policy(v, file, &board, &limit)) {
            return 0;
        }
        if (limit && counts[board] >= limit) {
            continue;
        }
        plan->keep[i - 1] = 1;
        counts[board]++;
        plan->kept++;
        plan->per_file[file]++;
    }
    return 1;
}

/* Replay adds retained rows to the summaries, so emit only the difference.
 * Write the selected receipts in their original order with original times. */
static int write_retention(Durable *next, const Retention *plan) {
    for (uint32_t id = 1; id < total_capacity; id++) {
        if (totals[id] <= plan->per_file[id]) {
            continue;
        }
        DurableRow row = {0};
        row.kind = 'S';
        row.target = id;
        snprintf(row.text, sizeof(row.text), "%" PRIu64, totals[id] - plan->per_file[id]);
        if (!download_snapshot(next, &row)) {
            return 0;
        }
    }
    for (size_t i = 0; i < count; i++) {
        if (!plan->keep[i]) {
            continue;
        }
        DurableRow row = {0};
        encode_receipt(&row, &receipts[i]);
        row.time = receipts[i].at;
        if (!download_snapshot(next, &row)) {
            return 0;
        }
    }
    return DJ_SYNC(next->fd) == 0;
}

/* Consumes the synced snapshot. Windows replays it after closing both
 * handles. POSIX keeps the replacement open and compacts the live rows
 * only after the directory entry is durable. */
static int publish_retention(Durable next, const char *temp, const Retention *plan) {
#ifdef _WIN32
    (void)plan;
    dj_close(&journal);
    dj_close(&next);
    if (!MoveFileExA(temp, journal_path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        journal.broken = 1;
        return 0;
    }
    count = 0;
    memset(totals, 0, total_capacity * sizeof(*totals));
    return dj_open(&journal, journal_path, "LNDOWN01", apply, NULL);
#else
    if (storage_rename(temp, journal_path)) {
        dj_close(&next);
        journal.broken = 1;
        return 0;
    }
    dj_close(&journal);
    if (storage_database()) {
        uint32_t sequence = next.sequence;
        dj_close(&next);
        next.fd = storage_open(journal_path, O_RDWR, 0600);
        next.sequence = sequence;
        if (next.fd < 0) {
            journal.broken = 1;
            return 0;
        }
    }
    journal = next;
    if (!dj_sync_parent(journal_path)) {
        journal.broken = 1;
        return 0;
    }
    size_t n = 0;
    for (size_t i = 0; i < count; i++) {
        if (plan->keep[i]) {
            receipts[n++] = receipts[i];
        }
    }
    count = n;
    return 1;
#endif
}

static int replace_receipts(const Retention *plan) {
    unsigned char random[8];
    char suffix[17], temp[4160];
    if (RAND_bytes(random, 8) != 1) {
        return 0;
    }
    for (unsigned i = 0; i < 8; i++) {
        snprintf(suffix + i * 2, 3, "%02x", random[i]);
    }
    snprintf(temp, sizeof(temp), "%s.retaining-%s", journal_path, suffix);
    Durable next = {-1, 0, 0};
    if (!dj_open(&next, temp, "LNDOWN01", NULL, NULL) || !write_retention(&next, plan)) {
        dj_close(&next);
        journal.broken = 1;
        return 0;
    }
    return publish_retention(next, temp, plan);
}

int downloads_prune(Vault *v) {
    if (!count) {
        return 1;
    }
    Retention plan = {0};
    plan.keep = calloc(count, 1);
    plan.per_file = calloc(total_capacity, sizeof(*plan.per_file));
    int ok = plan.keep && plan.per_file && select_receipts(v, &plan);
    if (ok && plan.kept != count) {
        ok = replace_receipts(&plan);
    }
    free(plan.keep);
    free(plan.per_file);
    return ok;
}

uint64_t downloads_count(uint32_t id) {
    return id < total_capacity ? totals[id] : 0;
}
