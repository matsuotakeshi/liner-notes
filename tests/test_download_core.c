#include "download_core.h"
#include "download_repository.h"
#include "download.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
static int ready = 1;
static int random_ok = 1;
static int guard_ok = 1;
static int write_ok = 1;
static int deny;
static int read_failure;
static uint32_t size = 3;
static uint32_t last_id = 12;
static uint32_t error_file;
static unsigned char hash_byte = 7;
static time_t now = 1000;
static unsigned random_counter;
static unsigned commits;
static unsigned prune_calls;
static int prune_ok;
static DownloadReceipt receipts[1024];
static size_t receipt_count;
static size_t bad_index = SIZE_MAX;
static Vault *vault = (Vault *)1;
static Principal alice = {.subject = "member:1", .capabilities = CAP_VAULT_READ};
static Principal bob = {.subject = "member:2", .capabilities = CAP_VAULT_READ};
static Principal admin = {.subject = "member:3", .capabilities = CAP_VAULT_READ | CAP_VAULT_MANAGE};
time_t time(time_t *out) {
    if (out) {
        *out = now;
    }
    return now;
}

int RAND_bytes(unsigned char *p, int n) {
    if (!random_ok) {
        return 0;
    }
    memset(p, 0, (size_t)n);
    unsigned value = ++random_counter;
    for (int i = 0; i < n && i < 4; i++) {
        p[i] = (unsigned char)(value >> (8 * i));
    }
    return 1;
}

int download_repository_ready(void) {
    return ready;
}

int download_repository_open(const char *directory) {
    (void)directory;
    ready = 1;
    return 1;
}

void download_repository_close(void) {
    ready = 0;
    receipt_count = 0;
}

size_t download_repository_count(void) {
    return receipt_count;
}

int download_repository_get(size_t index, DownloadReceipt *out) {
    if (index >= receipt_count || index == bad_index) {
        return 0;
    }
    *out = receipts[index];
    return 1;
}

int downloads_prune(Vault *v) {
    assert(v == vault);
    prune_calls++;
    return prune_ok;
}

int download_repository_append(const DownloadReceipt *r) {
    commits++;
    if (!write_ok) {
        return 0;
    }
    assert(receipt_count < 1024);
    receipts[receipt_count++] = *r;
    return 1;
}

uint64_t downloads_count(uint32_t id) {
    uint64_t n = 0;
    for (size_t i = 0; i < receipt_count; i++) {
        if (receipts[i].file == id) {
            n++;
        }
    }
    return n;
}

uint32_t vault_last_id(Vault *v) {
    assert(v == vault);
    return last_id;
}
VaultResult vault_info(Vault *v, const Principal *p, uint32_t id, VaultEntry *out) {
    assert(v == vault);
    if (id == error_file) {
        return VAULT_STORAGE;
    }
    if (deny || !(p->capabilities & CAP_VAULT_READ) || id == 2) {
        return VAULT_DENIED;
    }
    if (id > last_id) {
        return VAULT_NOT_FOUND;
    }
    memset(out, 0, sizeof(*out));
    out->id = id;
    out->size = size;
    out->sha256[0] = hash_byte;
    return VAULT_OK;
}
VaultResult vault_read_block(Vault *v, const Principal *p, uint32_t id, uint32_t offset,
                             unsigned char *out, size_t capacity, size_t *got) {
    VaultEntry e;
    VaultResult r = vault_info(v, p, id, &e);
    if (r != VAULT_OK) {
        return r;
    }
    if (read_failure) {
        out[0] = '!';
        return VAULT_STORAGE;
    }
    *got = size - offset;
    if (*got > capacity) {
        *got = capacity;
    }
    for (size_t i = 0; i < *got; i++) {
        out[i] = (unsigned char)('A' + (offset + i) % 26);
    }
    return VAULT_OK;
}

void vault_hex(const unsigned char digest[32], char out[65]) {
    for (unsigned i = 0; i < 32; i++) {
        snprintf(out + i * 2, 3, "%02x", digest[i]);
    }
}

static int guard(void *ctx) {
    assert(ctx == &guard_ok);
    return guard_ok;
}

static int zero(const void *p, size_t n) {
    const unsigned char *s = p;
    for (size_t i = 0; i < n; i++) {
        if (s[i]) {
            return 0;
        }
    }
    return 1;
}

static void reset(void) {
    downloads_close();
    assert(downloads_open("ignored"));
    downloads_guard(guard, &guard_ok);
    random_ok = guard_ok = write_ok = 1;
    deny = read_failure = 0;
    size = 3;
    last_id = 12;
    error_file = 0;
    hash_byte = 7;
    now = 1000;
    commits = prune_calls = 0;
    prune_ok = 1;
    bad_index = SIZE_MAX;
}

static DownloadOpened open_file(Principal *p) {
    DownloadOpened out;
    assert(download_core_open(vault, p, 1, DOWNLOAD_ZMODEM, &out) == DOWNLOAD_OK);
    return out;
}

static DownloadDigest digest_of(const DownloadOpened *o) {
    DownloadDigest d = {.valid = 1};
    memcpy(d.bytes, o->sha256, 32);
    return d;
}

static void test_live_retry_after_rotation(void) {
    reset();
    size = 0;
    DownloadOpened opened = open_file(&alice);
    DownloadDigest digest = digest_of(&opened);
    DownloadCompleted done;
    prune_ok = 0;
    memset(&done, 0xff, sizeof(done));
    assert(download_core_finish(vault, &alice, opened.token, &digest, &done) == DOWNLOAD_STORAGE);
    assert(zero(&done, sizeof(done)) && receipt_count == 1 && commits == 1 && prune_calls == 1);

    /* Another operation has retired this receipt. Only the live ticket knows it was written. */
    receipt_count = 0;
    prune_ok = 1;
    guard_ok = 0;
    assert(download_core_finish(vault, &alice, opened.token, &digest, &done) == DOWNLOAD_DENIED);
    guard_ok = 1;
    hash_byte++;
    assert(download_core_finish(vault, &alice, opened.token, &digest, &done) == DOWNLOAD_NOT_FOUND);
    hash_byte--;
    assert(commits == 1 && prune_calls == 1);
    assert(download_core_finish(vault, &alice, opened.token, &digest, &done) == DOWNLOAD_OK);
    assert(done.file == 1 && commits == 1 && prune_calls == 2 && receipt_count == 0);
    assert(download_core_finish(vault, &alice, opened.token, &digest, &done) == DOWNLOAD_TICKET);
    assert(zero(&done, sizeof(done)));
}

static void test_receipt_replay(void) {
    reset();
    size = 0;
    DownloadOpened first = open_file(&alice);
    DownloadOpened second = open_file(&bob);
    DownloadDigest digest = digest_of(&first);
    DownloadCompleted done;
    assert(download_core_finish(vault, &alice, first.token, &digest, &done) == DOWNLOAD_OK);
    assert(download_core_finish(vault, &bob, second.token, &digest, &done) == DOWNLOAD_OK);

    /* Search newest first. A read failure cannot be treated as a missing ticket. */
    bad_index = 1;
    assert(download_core_finish(vault, &alice, first.token, &digest, &done) == DOWNLOAD_STORAGE);
    assert(zero(&done, sizeof(done)));
    bad_index = 0;
    assert(download_core_finish(vault, &bob, second.token, &digest, &done) == DOWNLOAD_OK);
    bad_index = SIZE_MAX;
    error_file = 1;
    assert(download_core_finish(vault, &alice, first.token, &digest, &done) == DOWNLOAD_TICKET);
    error_file = 0;
    digest.bytes[0]++;
    assert(download_core_finish(vault, &alice, first.token, &digest, &done) == DOWNLOAD_TICKET);
    digest.bytes[0]--;
    assert(download_core_finish(vault, &alice, first.token, &digest, &done) == DOWNLOAD_OK);
    assert(done.file == 1 && commits == 2 && prune_calls == 2);
}

static void test_access_and_completion(void) {
    reset();
    DownloadOpened opened;
    DownloadCompleted done;
    DownloadBlock data;
    ready = 0;
    assert(download_core_open(vault, &alice, 1, DOWNLOAD_LINE, &opened) == DOWNLOAD_STORAGE &&
           zero(&opened, sizeof(opened)));
    ready = 1;
    Principal nobody = {0};
    assert(download_core_open(vault, &nobody, 1, DOWNLOAD_LINE, &opened) == DOWNLOAD_DENIED);
    assert(download_core_open(vault, &alice, 0, DOWNLOAD_LINE, &opened) == DOWNLOAD_INVALID);
    assert(download_core_open(vault, &alice, 1, (DownloadProtocol)99, &opened) == DOWNLOAD_INVALID);
    random_ok = 0;
    assert(download_core_open(vault, &alice, 1, DOWNLOAD_LINE, &opened) == DOWNLOAD_STORAGE);
    random_ok = 1;
    opened = open_file(&alice);
    DownloadDigest digest = digest_of(&opened);
    assert(download_core_fetch(vault, &bob, opened.token, 0, VAULT_CHUNK, &data) ==
               DOWNLOAD_TICKET &&
           zero(&data, sizeof(data)));
    assert(download_core_finish(vault, &alice, opened.token, &digest, &done) == DOWNLOAD_INVALID &&
           !commits);
    assert(download_core_fetch(vault, &alice, opened.token, 1, VAULT_CHUNK, &data) ==
           DOWNLOAD_INVALID);
    assert(download_core_fetch(vault, &alice, opened.token, 0, 1, &data) == DOWNLOAD_INVALID);
    hash_byte++;
    assert(download_core_fetch(vault, &alice, opened.token, 0, VAULT_CHUNK, &data) ==
           DOWNLOAD_NOT_FOUND);
    hash_byte--;
    size++;
    assert(download_core_fetch(vault, &alice, opened.token, 0, VAULT_CHUNK, &data) ==
           DOWNLOAD_NOT_FOUND);
    size--;
    read_failure = 1;
    assert(download_core_fetch(vault, &alice, opened.token, 0, VAULT_BLOCK, &data) ==
               DOWNLOAD_STORAGE &&
           zero(&data, sizeof(data)));
    read_failure = 0;
    assert(download_core_fetch(vault, &alice, opened.token, 0, VAULT_CHUNK, &data) == DOWNLOAD_OK &&
           data.size == 3 && !memcmp(data.bytes, "ABC", 3));
    assert(download_core_fetch(vault, &alice, opened.token, 0, VAULT_BLOCK, &data) == DOWNLOAD_OK);
    digest.valid = 0;
    assert(download_core_finish(vault, &alice, opened.token, &digest, &done) == DOWNLOAD_INVALID);
    digest.valid = 1;
    guard_ok = 0;
    assert(download_core_finish(vault, &alice, opened.token, &digest, &done) == DOWNLOAD_DENIED &&
           !commits);
    guard_ok = 1;
    write_ok = 0;
    memset(&done, 0xff, sizeof(done));
    assert(download_core_finish(vault, &alice, opened.token, &digest, &done) == DOWNLOAD_STORAGE &&
           zero(&done, sizeof(done)));
    write_ok = 1;
    assert(download_core_finish(vault, &alice, opened.token, &digest, &done) == DOWNLOAD_OK &&
           done.file == 1 && downloads_count(1) == 1);
    assert(download_core_finish(vault, &alice, opened.token, &digest, &done) == DOWNLOAD_OK &&
           downloads_count(1) == 1);
    assert(download_core_finish(vault, &bob, opened.token, &digest, &done) == DOWNLOAD_TICKET);
    deny = 1;
    assert(download_core_finish(vault, &alice, opened.token, &digest, &done) == DOWNLOAD_TICKET);
    deny = 0;
    assert(!strcmp(receipts[0].protocol, "ZMODEM"));
    puts(
        "PASS: resolved identity/ACL, partial/replayed reads, current metadata, guard and commit failure, duplicate receipt");
}

static void test_lifetime_and_quota(void) {
    reset();
    DownloadBlock data;
    DownloadCompleted done;
    DownloadOpened opened = open_file(&alice);
    assert(download_core_abort(&bob, opened.token) == DOWNLOAD_OK);
    assert(download_core_fetch(vault, &alice, opened.token, 0, VAULT_CHUNK, &data) == DOWNLOAD_OK);
    assert(download_core_abort(&alice, opened.token) == DOWNLOAD_OK);
    assert(download_core_abort(&alice, opened.token) == DOWNLOAD_OK);
    assert(download_core_fetch(vault, &alice, opened.token, 0, VAULT_CHUNK, &data) ==
           DOWNLOAD_TICKET);
    for (int i = 0; i < 16; i++) {
        opened = open_file(&alice);
    }
    assert(download_core_open(vault, &alice, 1, DOWNLOAD_LINE, &opened) == DOWNLOAD_BUSY);
    (void)open_file(&bob);
    now = 4600;
    assert(download_core_open(vault, &alice, 1, DOWNLOAD_LINE, &opened) == DOWNLOAD_BUSY);
    now = 4601;
    opened = open_file(&alice);
    DownloadDigest digest = digest_of(&opened);
    assert(download_core_fetch(vault, &alice, opened.token, 0, VAULT_CHUNK, &data) == DOWNLOAD_OK);
    downloads_close();
    assert(downloads_open("ignored"));
    assert(download_core_finish(vault, &alice, opened.token, &digest, &done) == DOWNLOAD_TICKET);
    reset();
    size = 0;
    opened = open_file(&alice);
    digest = digest_of(&opened);
    assert(download_core_finish(vault, &alice, opened.token, &digest, &done) == DOWNLOAD_OK);
    reset();
    for (int u = 0; u < 64; u++) {
        Principal user = alice;
        snprintf(user.subject, sizeof(user.subject), "user:%d", u);
        for (int i = 0; i < 16; i++) {
            (void)open_file(&user);
        }
    }
    assert(download_core_open(vault, &alice, 1, DOWNLOAD_LINE, &opened) == DOWNLOAD_BUSY);
    puts(
        "PASS: subject-scoped idempotent abort, per-subject/global quotas, exact expiry, restart tickets and empty file");
}

static void test_block_boundary(void) {
    reset();
    size = VAULT_BLOCK + 1;
    DownloadCompleted done;
    DownloadBlock data;
    DownloadOpened opened = open_file(&alice);
    DownloadDigest digest = digest_of(&opened);
    assert(download_core_fetch(vault, &alice, opened.token, 0, VAULT_BLOCK, &data) == DOWNLOAD_OK &&
           data.size == VAULT_BLOCK);
    assert(download_core_finish(vault, &alice, opened.token, &digest, &done) == DOWNLOAD_INVALID);
    assert(download_core_fetch(vault, &alice, opened.token, VAULT_BLOCK, VAULT_BLOCK, &data) ==
               DOWNLOAD_OK &&
           data.size == 1);
    assert(download_core_finish(vault, &alice, opened.token, &digest, &done) == DOWNLOAD_OK);
    puts("PASS: full 64KiB block and final partial block completion boundary");
}

static void rejected_reports(const Principal *principal, uint32_t file, DownloadOutcome wanted) {
    DownloadHistory history;
    DownloadStats stats;
    memset(&history, 1, sizeof(history));
    memset(&stats, 1, sizeof(stats));
    assert(download_core_history(principal, file, UINT32_MAX, &history) == wanted);
    assert(download_core_stats(vault, principal, file, UINT32_MAX, &stats) == wanted);
    assert(zero(&history, sizeof(history)) && zero(&stats, sizeof(stats)));
}

static void test_report_access(void) {
    reset();
    ready = 0;
    assert(download_core_history(NULL, UINT32_MAX, 0, NULL) == DOWNLOAD_INVALID);
    assert(download_core_stats(vault, NULL, UINT32_MAX, 0, NULL) == DOWNLOAD_INVALID);
    rejected_reports(NULL, UINT32_MAX, DOWNLOAD_STORAGE);
    ready = 1;
    rejected_reports(NULL, UINT32_MAX, DOWNLOAD_INVALID);
    rejected_reports(NULL, 0, DOWNLOAD_DENIED);
    Principal invalid = admin;
    memset(invalid.subject, 'a', sizeof(invalid.subject));
    rejected_reports(&invalid, 1, DOWNLOAD_DENIED);

    DownloadHistory history;
    DownloadStats stats;
    assert(download_core_history(&alice, 1, UINT32_MAX, &history) == DOWNLOAD_DENIED);
    assert(download_core_stats(vault, &alice, 1, UINT32_MAX, &stats) == DOWNLOAD_OK);
    assert(stats.count == 1 && stats.rows[0].file == 1 && !stats.rows[0].count);
    assert(download_core_stats(vault, &admin, 2, 0, &stats) == DOWNLOAD_OK && !stats.count);
    puts("PASS: report failure order, private history and separate file count visibility");
}

/* Exercise the RAW report interface on the same filtered pages as the Core. */
static void check_report_text(int history, const Principal *who, uint32_t file, uint32_t expected,
                              const char *text) {
    char out[1024];
    size_t size = strlen(text) + 1;
    assert(size < sizeof(out));
    memset(out, '!', sizeof(out));
    uint32_t next = UINT32_MAX;
    assert(downloads_report_page(vault, who, history, file, 0, out, size, &next));
    assert(next == expected && !memcmp(out, text, size) && out[size] == '!');
    for (size_t capacity = 0; capacity < size; capacity++) {
        memset(out, '!', sizeof(out));
        next = UINT32_MAX;
        assert(!downloads_report_page(vault, who, history, file, 0, out, capacity, &next));
        assert(!next && (!capacity || !out[0]));
        for (size_t i = capacity; i < sizeof(out); i++) {
            assert(out[i] == '!');
        }
    }
}

static void check_report_pages(void) {
    check_report_text(1, &admin, 1, 5, "FILEHISTORY\r\nEND NEXT 5\r\n");
    check_report_text(1, &admin, 0, 253,
                      "FILEHISTORY\r\n"
                      "DOWNLOADROW 260 2 member:1 359 3 LINE\r\n"
                      "DOWNLOADROW 259 2 member:1 358 3 LINE\r\n"
                      "DOWNLOADROW 258 2 member:1 357 3 LINE\r\n"
                      "DOWNLOADROW 257 2 member:1 356 3 LINE\r\n"
                      "DOWNLOADROW 256 2 member:1 355 3 LINE\r\n"
                      "DOWNLOADROW 255 2 member:1 354 3 LINE\r\n"
                      "DOWNLOADROW 254 2 member:1 353 3 LINE\r\n"
                      "DOWNLOADROW 253 2 member:1 352 3 LINE\r\nEND NEXT 253\r\n");
    check_report_text(0, &alice, 0, 10,
                      "FILESTATS\r\nDOWNLOADCOUNT 1 4\r\nDOWNLOADCOUNT 3 0\r\n"
                      "DOWNLOADCOUNT 4 0\r\nDOWNLOADCOUNT 5 0\r\nDOWNLOADCOUNT 6 0\r\n"
                      "DOWNLOADCOUNT 7 0\r\nDOWNLOADCOUNT 8 0\r\nDOWNLOADCOUNT 9 0\r\n"
                      "END NEXT 10\r\n");
    check_report_text(0, &admin, 2, 0, "FILESTATS\r\nDOWNLOADCOUNT 2 256\r\nEND NEXT 0\r\n");
    char out[1024];
    uint32_t next = UINT32_MAX;
    assert(!downloads_report_page(vault, &alice, 1, 0, 0, out, sizeof(out), &next));
    assert(!next && !strcmp(out, "ERR vault denied\r\n"));
    next = UINT32_MAX;
    error_file = 10;
    assert(!downloads_report_page(vault, &alice, 0, 0, 0, out, sizeof(out), &next));
    assert(!next && !strcmp(out, "ERR vault storage\r\n"));
    error_file = 0;
}

static void test_history_and_stats(void) {
    reset();
    DownloadHistory history;
    DownloadStats stats;
    receipt_count = 260;
    for (size_t i = 0; i < receipt_count; i++) {
        DownloadReceipt *r = &receipts[i];
        memset(r, 0, sizeof(*r));
        r->file = i < 4 ? 1 : 2;
        r->size = 3;
        r->at = 100 + i;
        strcpy(r->subject, "member:1");
        strcpy(r->protocol, "LINE");
    }
    assert(download_core_history(&alice, 0, 0, &history) == DOWNLOAD_DENIED &&
           zero(&history, sizeof(history)));
    assert(download_core_history(&admin, 1, 0, &history) == DOWNLOAD_OK && !history.count &&
           history.next == 5);
    assert(download_core_history(&admin, 1, 5, &history) == DOWNLOAD_OK && history.count == 4 &&
           !history.next && history.rows[0].sequence == 4);
    assert(download_core_history(&admin, 0, 0, &history) == DOWNLOAD_OK && history.count == 8 &&
           history.next == 253);
    assert(!strcmp(history.rows[0].protocol, "LINE") && history.rows[0].sequence == 260);
    assert(download_core_history(&admin, 0, 262, &history) == DOWNLOAD_INVALID &&
           zero(&history, sizeof(history)));
    bad_index = 258;
    assert(download_core_history(&admin, 0, 0, &history) == DOWNLOAD_STORAGE &&
           zero(&history, sizeof(history)));
    bad_index = SIZE_MAX;
    assert(download_core_stats(vault, &alice, 0, 0, &stats) == DOWNLOAD_OK && stats.count == 8 &&
           stats.next == 10 && stats.rows[1].file == 3);
    assert(download_core_stats(vault, &admin, 0, 0, &stats) == DOWNLOAD_OK && stats.count == 8 &&
           stats.next == 9 && stats.rows[1].file == 2 && stats.rows[1].count == 256);
    assert(download_core_stats(vault, &admin, 2, 99, &stats) == DOWNLOAD_OK && stats.count == 1 &&
           !stats.next);
    error_file = 3;
    assert(download_core_stats(vault, &alice, 0, 0, &stats) == DOWNLOAD_STORAGE &&
           zero(&stats, sizeof(stats)));
    error_file = 0;
    check_report_pages();
    puts(
        "PASS: private history, filtered scan continuation, stable order, visible counts and no partial results on failure");
}

static void test_protocol_receipts(void) {
    static const char *const names[] = {"LINE",  "ZMODEM", "XMODEM",     "YMODEM",   "YMODEM-G",
                                        "MLINK", "TEXT",   "XMODEM-SUM", "XMODEM-1K"};
    static const char *const invalid[] = {"", "UNKNOWN", "line", "M-LINK", "TEXT ", "COPY"};
    char output[256];
    reset();
    size = 0;
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        assert(downloads_command(vault, &alice, "FILEOPEN 1", invalid[i], output, sizeof(output)));
        assert(!strcmp(output, "ERR vault syntax\r\n"));
    }
    assert(!receipt_count);
    assert(!download_protocol_name(9) && !download_protocol_name(UINT32_MAX));
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        assert(!strcmp(download_protocol_name((unsigned)i), names[i]));
        assert((size_t)download_protocol_parse(names[i]) == i);
        char token[33], hash[65], command[128];
        unsigned length;
        assert(downloads_command(vault, &alice, "FILEOPEN 1", names[i], output, sizeof(output)));
        assert(sscanf(output, "DOWNLOAD %32s %u %64s", token, &length, hash) == 3 && !length);
        snprintf(command, sizeof(command), "FILEDONE %s %s", token, hash);
        assert(downloads_command(vault, &alice, command, "LINE", output, sizeof(output)));
        assert(!strcmp(output, "DOWNLOADED 1\r\n"));
        assert(receipt_count == i + 1 && !strcmp(receipts[i].protocol, names[i]));
    }
}

/* The transfer router also admits bare verbs. The ticket worker takes
 * ownership only after a space, then checks access before parsing arguments. */
static void test_download_dispatch(void) {
    reset();
    Principal nobody = {0};
    static const char *verbs[] = {"FILEOPEN", "FILEFETCH", "FILEFETCHBLOCK", "FILEDONE",
                                  "FILEABORT"};
    for (size_t i = 0; i < sizeof(verbs) / sizeof(verbs[0]); i++) {
        char command[64];
        char output[64] = "untouched";
        const char *suffix[] = {"", "X arg", "\targ"};
        for (size_t j = 0; j < sizeof(suffix) / sizeof(suffix[0]); j++) {
            snprintf(command, sizeof(command), "%s%s", verbs[i], suffix[j]);
            int failed = 1;
            uint32_t file = 9;
            assert(!downloads_command_result(vault, &nobody, command, "LINE", output,
                                             sizeof(output), &failed, &file));
            assert(!failed && !file && !strcmp(output, "untouched"));
        }
        snprintf(command, sizeof(command), "%s ", verbs[i]);
        ready = 0;
        assert(downloads_command(vault, &nobody, command, "LINE", output, sizeof(output)));
        assert(!strcmp(output, "ERR vault storage\r\n"));
        ready = 1;
        assert(downloads_command(vault, &nobody, command, "LINE", output, sizeof(output)));
        assert(!strcmp(output, "ERR vault denied\r\n"));
        assert(downloads_command(vault, &alice, command, "LINE", output, sizeof(output)));
        assert(!strcmp(output, "ERR vault syntax\r\n"));
    }
    char output[128];
    assert(!downloads_command(vault, &alice, "FILEGET 1 0", "LINE", output, sizeof(output)));
    assert(!downloads_command(vault, &alice, "fileopen 1", "LINE", output, sizeof(output)));
    assert(downloads_command(vault, &alice, "FILEOPEN  1", "LINE", output, sizeof(output)));
    char token[33];
    char command[64];
    assert(sscanf(output, "DOWNLOAD %32s", token) == 1);
    snprintf(command, sizeof(command), "FILEABORT %s", token);
    assert(downloads_command(vault, &alice, command, "LINE", output, sizeof(output)));
    assert(!strcmp(output, "DOWNLOAD ABORTED\r\n"));
}

static void test_fetch_replies(void) {
    reset();
    size = VAULT_BLOCK + 2;
    DownloadOpened opened = open_file(&alice);
    char command[96];
    static char line[90001];
    int failed;
    uint32_t notified;
    snprintf(command, sizeof(command), "FILEFETCHBLOCK %s 0", opened.token);
    assert(downloads_command_result(vault, &alice, command, "LINE", line, sizeof(line), &failed,
                                    &notified));
    const char header[] = "DOWNLOADDATA 0 65536 ";
    assert(!failed && !notified && !strncmp(line, header, sizeof(header) - 1));
    assert(strlen(line) == sizeof(header) - 1 + 87384 + 2);
    /* The test source repeats A through Z. Its final block byte is P. */
    assert(!strcmp(line + strlen(line) - 6, "UA==\r\n"));
    snprintf(command, sizeof(command), "FILEFETCH %s 65536", opened.token);
    const char expected[] = "DOWNLOADDATA 65536 2 UVI=\r\n";
    for (size_t capacity = 0; capacity <= sizeof(expected); capacity++) {
        memset(line, '!', sizeof(expected) + 1);
        assert(downloads_command_result(vault, &alice, command, "LINE", line, capacity, &failed,
                                        &notified));
        assert(!failed && !notified && line[capacity] == '!');
        if (capacity) {
            assert(!memcmp(line, expected, capacity - 1) && !line[capacity - 1]);
        }
    }
    read_failure = 1;
    assert(downloads_command_result(vault, &alice, command, "LINE", line, sizeof(line), &failed,
                                    &notified));
    assert(failed && !notified && !strcmp(line, "ERR vault storage\r\n"));
}

/* A receipt may already exist when retention fails. No completion event
 * may escape until the live ticket passes both the guard and retention. */
static void test_retention_notification(void) {
    reset();
    size = 0;
    DownloadOpened opened = open_file(&alice);
    char hash[65], command[160], reply[64];
    vault_hex(opened.sha256, hash);
    snprintf(command, sizeof(command), "FILEDONE %s %s", opened.token, hash);

    for (unsigned attempt = 0; attempt < 4; attempt++) {
        prune_ok = attempt != 0;
        guard_ok = attempt != 1;
        int failed = -1;
        uint32_t file = 99;
        assert(downloads_command_result(vault, &alice, command, "LINE", reply, sizeof(reply),
                                        &failed, &file));
        assert(commits == 1 && receipt_count == 1);
        if (attempt < 2) {
            assert(failed && !file && prune_calls == 1);
            assert(!strcmp(reply, attempt ? "ERR vault denied\r\n" : "ERR vault storage\r\n"));
        } else {
            assert(!failed && file == 1 && prune_calls == 2);
            assert(!strcmp(reply, "DOWNLOADED 1\r\n"));
        }
    }
}

static void test_ticket_notification(void) {
    reset();
    size = 0;
    DownloadOpened opened = open_file(&alice);
    char hash[65], command[160], reply[64];
    vault_hex(opened.sha256, hash);
    int failed = 0;
    uint32_t file = 99;

    /* Neither a trailing field nor a failed receipt write consumes the ticket. */
    snprintf(command, sizeof(command), "FILEABORT %s extra", opened.token);
    assert(downloads_command_result(vault, &alice, command, "LINE", reply, sizeof(reply), &failed,
                                    &file));
    assert(failed && !file && !strcmp(reply, "ERR vault syntax\r\n"));
    snprintf(command, sizeof(command), "FILEDONE %s %s", opened.token, hash);
    write_ok = 0;
    assert(downloads_command_result(vault, &alice, command, "LINE", reply, sizeof(reply), &failed,
                                    &file));
    assert(failed && !file && !receipt_count && !strcmp(reply, "ERR vault storage\r\n"));

    /* Completion and replay notify the worker even if the reply was truncated. */
    write_ok = 1;
    for (size_t capacity = 0; capacity <= sizeof("DOWNLOADED 1\r\n"); capacity++) {
        memset(reply, '!', sizeof(reply));
        file = 99;
        failed = 1;
        assert(downloads_command_result(vault, &alice, command, "LINE", reply, capacity, &failed,
                                        &file));
        assert(!failed && file == 1 && receipt_count == 1 && reply[capacity] == '!');
        if (capacity) {
            assert(!memcmp(reply, "DOWNLOADED 1\r\n", capacity - 1) && !reply[capacity - 1]);
        }
    }
    assert(commits == 2 && prune_calls == 1);
}

/* A short buffer still receives the same terminated prefix. No failure
 * announces a completed download, including a missing ticket. */
static void check_download_error(const char *line, const char *expected) {
    char output[80];
    size_t length = strlen(expected);
    assert(length + 2 < sizeof(output));
    for (size_t capacity = 0; capacity <= length + 2; capacity++) {
        int failed = 0;
        uint32_t notified = UINT32_MAX;
        memset(output, '!', sizeof(output));
        assert(downloads_command_result(vault, &alice, line, "LINE", output, capacity, &failed,
                                        &notified));
        assert(failed && !notified && output[capacity] == '!');
        if (capacity) {
            size_t used = length < capacity ? length : capacity - 1;
            assert(!memcmp(output, expected, used) && !output[used]);
        }
    }
}

static void test_download_error_lines(void) {
    reset();
    check_download_error("FILEOPEN x", "ERR vault syntax\r\n");
    check_download_error("FILEOPEN 2", "ERR vault denied\r\n");
    check_download_error("FILEOPEN 13", "ERR no file\r\n");
    check_download_error("FILEFETCH 00000000000000000000000000000000 0", "ERR download ticket\r\n");
    error_file = 1;
    check_download_error("FILEOPEN 1", "ERR vault storage\r\n");
    error_file = 0;
    for (int i = 0; i < 16; i++) {
        open_file(&alice);
    }
    check_download_error("FILEOPEN 1", "ERR vault busy\r\n");
}

static void test_command_responses(void) {
    reset();
    hash_byte = 0xaf;
    Principal nobody = {0};
    char output[100000];
    char command[160];
    char hash[65];
    assert(!downloads_command(vault, &alice, "UNRELATED", "LINE", output, sizeof(output)));
    assert(
        downloads_command(vault, &alice, "FILEOPEN 1 trailing", "LINE", output, sizeof(output)) &&
        !strcmp(output, "ERR vault syntax\r\n"));
    uint32_t notified = 99;
    int failed;
    assert(downloads_command_result(vault, &alice, "FILEOPEN 1", "LINE", output, sizeof(output),
                                    &failed, &notified));
    assert(!failed && !notified);
    char token[33];
    unsigned length;
    assert(sscanf(output, "DOWNLOAD %32s %u %64s", token, &length, hash) == 3 && length == 3);
    snprintf(command, sizeof(command), "FILEFETCHBLOCK %s 0", token);
    downloads_command(vault, &alice, command, "LINE", output, sizeof(output));
    assert(!strcmp(output, "DOWNLOADDATA 0 3 QUJD\r\n"));
    snprintf(command, sizeof(command), "FILEFETCH %s 3", token);
    downloads_command(vault, &alice, command, "LINE", output, sizeof(output));
    assert(!strcmp(output, "DOWNLOADDATA 3 0 -\r\n"));
    assert(!strncmp(hash, "af", 2));
    snprintf(command, sizeof(command), "FILEDONE %s AF%s", token, hash + 2);
    assert(downloads_command_result(vault, &alice, command, "LINE", output, sizeof(output), &failed,
                                    &notified));
    assert(failed && !notified && !receipt_count && !strcmp(output, "ERR vault syntax\r\n"));
    snprintf(command, sizeof(command), "FILEDONE %s %s", token, hash);
    assert(downloads_command_result(vault, &alice, command, "LINE", output, sizeof(output), &failed,
                                    &notified));
    assert(!failed && notified == 1 && !strcmp(output, "DOWNLOADED 1\r\n"));
    downloads_command(vault, &alice, command, "LINE", output, sizeof(output));
    assert(!strcmp(output, "DOWNLOADED 1\r\n") && downloads_count(1) == 1);
    downloads_report(vault, &admin, 1, 1, 0, output, sizeof(output));
    assert(strstr(output, "FILEHISTORY\r\nDOWNLOADROW 1 1 member:1 ") &&
           strstr(output, " 3 LINE\r\nEND NEXT 0\r\n"));
    downloads_report(vault, &alice, 0, 1, 0, output, sizeof(output));
    assert(!strcmp(output, "FILESTATS\r\nDOWNLOADCOUNT 1 1\r\nEND NEXT 0\r\n"));
    ready = 0;
    downloads_command(vault, &nobody, "FILEOPEN bad", "LINE", output, sizeof(output));
    assert(!strcmp(output, "ERR vault storage\r\n"));
    ready = 1;
    downloads_command(vault, &nobody, "FILEOPEN bad", "LINE", output, sizeof(output));
    assert(!strcmp(output, "ERR vault denied\r\n"));
    puts(
        "PASS: actual legacy parser/formatter, base64 block/EOF, report markers and error precedence");
}

static void issued_token_format(void) {
    reset();
    /* The test RNG emits the counter low byte first, then pads with zeros. */
    random_counter = 0xefcdab00u - 1;
    DownloadOpened opened = open_file(&alice);
    assert(!strcmp(opened.token, "00abcdef000000000000000000000000"));
    assert(download_token_valid(opened.token));
}

static void receipt_token_format(void) {
    char token[34] = "0123456789abcdef0123456789abcdef";
    assert(!download_token_valid(NULL));
    assert(download_token_valid(token));
    token[32] = '0';
    assert(!download_token_valid(token));
    token[32] = 0;
    token[31] = 'A';
    assert(!download_token_valid(token));
    token[31] = 0;
    assert(!download_token_valid(token));
}

int main(void) {
    receipt_token_format();
    issued_token_format();
    test_live_retry_after_rotation();
    test_receipt_replay();
    puts("PASS: live retry after rotation, guard and file recheck, newest-first receipt replay");
    test_access_and_completion();
    test_lifetime_and_quota();
    test_block_boundary();
    test_report_access();
    test_history_and_stats();
    test_download_dispatch();
    test_fetch_replies();
    test_ticket_notification();
    test_retention_notification();
    test_download_error_lines();
    test_command_responses();
    test_protocol_receipts();
    return 0;
}
