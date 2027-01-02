#define _POSIX_C_SOURCE 200809L
#include "download.h"
#include "download_protocol.h"
#include "download_repository.h"
#include "durable.h"
#include "journal_lock.h"
#include "journal_number.h"
#include "journal_retention.h"
#include "store_limits.h"
#include <stdlib.h>
#include <inttypes.h>
typedef DownloadReceipt Receipt;
static Durable journal = {-1, 0, 0};
static char journal_path[4096];
static Receipt *receipts;
static size_t count, capacity;
static uint64_t *totals;
static size_t total_capacity;
static int reserve_receipt(void) {
    Receipt *grown = store_reserve_append(receipts, count, &capacity, 128, sizeof(*receipts));
    if (!grown) {
        return 0;
    }
    receipts = grown;
    return 1;
}
static int valid_file_row(const DurableRow *row) {
    return !row->actor && row->target && row->target <= VAULT_ID_MAX;
}

/** Reserve the sparse counter shared by summary and detail records.
 * @param file A validated, nonzero file ID.
 * @return Borrowed counter until the next reservation or close. On failure
 * return NULL without changing the existing counters or capacity.
 */
static uint64_t *reserve_total(uint32_t file) {
    void *storage = totals;
    if (!store_reserve(&storage, &total_capacity, (size_t)file + 1, sizeof(*totals))) {
        return NULL;
    }
    totals = storage;
    return &totals[file];
}

/** Decode the fields shared by replay and live appends without reserving storage.
 * @param row Borrowed row. Legacy D records have no protocol field.
 * @param receipt Zeroed staging record, usable only on success.
 * @return Nonzero if the complete payload matches its record format.
 */
static int decode_receipt(const DurableRow *row, Receipt *receipt) {
    if (!valid_file_row(row)) {
        return 0;
    }
    int n = 0;
    if (row->kind == 'D') {
        if (sscanf(row->text, "%79s %32s %u%n", receipt->subject, receipt->token, &receipt->size,
                   &n) != 3) {
            return 0;
        }
        strcpy(receipt->protocol, "UNKNOWN");
    } else if (row->kind == 'd') {
        if (sscanf(row->text, "%79s %32s %u %11s%n", receipt->subject, receipt->token,
                   &receipt->size, receipt->protocol, &n) != 4) {
            return 0;
        }
    } else {
        return 0;
    }
    receipt->file = row->target;
    return !row->text[n] && download_token_valid(receipt->token) &&
           receipt->size <= VAULT_MAX_BYTES;
}

/* Validate and reserve before append. Publishing a synced record must not
 * depend on another allocation or parse. Replay uses the same decoder. */
static int prepare_receipt(const DurableRow *row, Receipt *out) {
    Receipt r = {0};
    if (!decode_receipt(row, &r) || !reserve_receipt()) {
        return 0;
    }
    if (strcmp(r.protocol, "UNKNOWN") &&
        download_protocol_parse(r.protocol) == DOWNLOAD_PROTOCOL_COUNT) {
        return 0;
    }
    const uint64_t *total = reserve_total(r.file);
    if (!total || *total == UINT64_MAX) {
        return 0;
    }
    *out = r;
    return 1;
}
static void publish_receipt(Receipt r, uint64_t at) {
    r.at = at;
    receipts[count++] = r;
    totals[r.file]++;
}

/* Each file can have one positive, canonical baseline before any detail rows. */
static int apply_summary(const DurableRow *row) {
    if (count || !valid_file_row(row)) {
        return 0;
    }
    uint64_t *counter = reserve_total(row->target);
    if (!counter || *counter) {
        return 0;
    }
    const char *cursor = row->text;
    uint64_t total;
    if (!journal_number64(&cursor, UINT64_MAX, '\0', &total) || !total) {
        return 0;
    }
    *counter = total;
    return 1;
}

static int apply(void *unused, const DurableRow *row) {
    (void)unused;
    if (row->kind == 'S') {
        return apply_summary(row);
    }
    Receipt r;
    if (!prepare_receipt(row, &r)) {
        return 0;
    }
    publish_receipt(r, row->time);
    return 1;
}

/* A failed replay can already have applied summaries and details. Discard
 * both on startup and when reopening a replacement on Windows. */
static int replay_journal(void) {
    if (!dj_open(&journal, journal_path, "LNDOWN01", apply, NULL)) {
        download_repository_close();
        return 0;
    }
    return 1;
}

int download_repository_open(const char *directory) {
    download_repository_close();
    int n = snprintf(journal_path, sizeof(journal_path), "%s/downloads.dat", directory);
    return n > 0 && (size_t)n < sizeof(journal_path) && replay_journal();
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
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!download_repository_ready() || index >= count) {
        return 0;
    }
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

typedef struct {
    unsigned char *drop;
    uint64_t *per_file;
} Retention;

/* Read the current policy for every receipt, newest first. A missing mask
 * means that no board has exceeded its limit. The caller owns any allocated
 * mask even if a later policy lookup fails. */
static int select_receipts(Vault *v, Retention *plan) {
    unsigned counts[1025] = {0};
    for (size_t i = count; i > 0; i--) {
        uint32_t file = receipts[i - 1].file;
        unsigned board, limit;
        if (!vault_log_policy(v, file, &board, &limit)) {
            return 0;
        }
        if (!limit || counts[board] < limit) {
            counts[board]++;
            continue;
        }
        if (!plan->drop) {
            plan->drop = calloc(count, sizeof(*plan->drop));
            if (!plan->drop) {
                return 0;
            }
        }
        plan->drop[i - 1] = 1;
    }
    return 1;
}

/* Only a replacement needs per-file totals. Prepare them after selection
 * and before opening a candidate, without repeating any policy lookups. */
static int count_retained(Retention *plan) {
    plan->per_file = calloc(total_capacity, sizeof(*plan->per_file));
    if (!plan->per_file) {
        return 0;
    }
    for (size_t i = 0; i < count; i++) {
        if (!plan->drop[i]) {
            plan->per_file[receipts[i].file]++;
        }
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
        char text[32] = {0};
        snprintf(text, sizeof(text), "%" PRIu64, totals[id] - plan->per_file[id]);
        if (!dj_snapshot(next, 'S', 0, id, 0, text)) {
            return 0;
        }
    }
    for (size_t i = 0; i < count; i++) {
        if (plan->drop[i]) {
            continue;
        }
        DurableRow row = {0};
        encode_receipt(&row, &receipts[i]);
        if (!dj_snapshot(next, row.kind, row.actor, row.target, receipts[i].at, row.text)) {
            return 0;
        }
    }
    return DJ_SYNC(next->fd) == 0;
}

/* Consumes the synced snapshot. Windows replays it after closing both
 * handles. POSIX keeps the replacement open and compacts the live rows
 * only after the directory entry is durable. */
static int publish_retention(Durable next, const char *temp, const Retention *plan) {
    if (!dj_replace_snapshot(&journal, &next, temp, journal_path)) {
        journal.broken = 1;
        return 0;
    }
#ifdef _WIN32
    (void)plan;
    count = 0;
    memset(totals, 0, total_capacity * sizeof(*totals));
    return replay_journal();
#else
    if (!dj_adopt_snapshot(&journal, &next, journal_path) || !journal_sync_parent(journal_path)) {
        journal.broken = 1;
        return 0;
    }
    size_t n = 0;
    for (size_t i = 0; i < count; i++) {
        if (!plan->drop[i]) {
            receipts[n++] = receipts[i];
        }
    }
    count = n;
    return 1;
#endif
}

static int replace_receipts(const Retention *plan) {
    char temp[4160];
    if (!journal_retention_path(journal_path, temp, sizeof(temp))) {
        return 0;
    }
    Durable next = {-1, 0, 0};
    if (!dj_open(&next, temp, "LNDOWN01", NULL, NULL) || !write_retention(&next, plan)) {
        dj_close(&next);
        journal.broken = 1;
        return 0;
    }
    return publish_retention(next, temp, plan);
}

int downloads_prune(Vault *v) {
    if (!download_repository_ready()) {
        return 0;
    }
    if (!count) {
        return 1;
    }
    Retention plan = {0};
    int ok = select_receipts(v, &plan);
    if (ok && plan.drop) {
        ok = count_retained(&plan) && replace_receipts(&plan);
    }
    free(plan.drop);
    free(plan.per_file);
    return ok;
}

uint64_t downloads_count(uint32_t id) {
    return id < total_capacity ? totals[id] : 0;
}
