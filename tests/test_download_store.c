#define _POSIX_C_SOURCE 200809L
#include "download.h"
#include "download_core.h"
#include "download_repository.h"
#include "durable.h"
#include "journal_retention.h"
#include "store_limits.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static unsigned keep_limit;
static int policy_ok = 1;
static unsigned policy_calls, fail_policy_call;
int vault_log_policy(Vault *v, uint32_t id, unsigned *board, unsigned *limit) {
    (void)v;
    *board = id == 1 ? 0 : 1;
    *limit = keep_limit;
    policy_calls++;
    return policy_ok && policy_calls != fail_policy_call;
}
/* Real Core and journal. Only the public vault metadata and retention policy
 * are fixtures. A zero-length file needs no fetch before completion. */
static int readable = 1;
uint32_t vault_last_id(Vault *v) {
    (void)v;
    return 2;
}
VaultResult vault_info(Vault *v, const Principal *p, uint32_t id, VaultEntry *e) {
    (void)v;
    (void)p;
    assert(id == 2);
    if (!readable) {
        return VAULT_DENIED;
    }
    memset(e, 0, sizeof(*e));
    e->id = id;
    e->sha256[0] = 7;
    return VAULT_OK;
}
VaultResult vault_read_block(Vault *v, const Principal *p, uint32_t id, uint32_t offset,
                             unsigned char *data, size_t capacity, size_t *got) {
    (void)v;
    (void)p;
    (void)id;
    (void)offset;
    (void)data;
    (void)capacity;
    (void)got;
    return VAULT_INVALID;
}
static void retry_completion(const char *directory, int restart_before_retry) {
    Principal owner = {.subject = "member:1", .capabilities = CAP_VAULT_READ};
    Principal other = {.subject = "member:2", .capabilities = CAP_VAULT_READ};
    DownloadOpened ticket;
    DownloadCompleted done;
    DownloadDigest digest = {.valid = 1};
    assert(downloads_open(directory));
    uint64_t before = downloads_count(2);
    assert(download_core_open(NULL, &owner, 2, DOWNLOAD_LINE, &ticket) == DOWNLOAD_OK);
    memcpy(digest.bytes, ticket.sha256, sizeof(digest.bytes));
    policy_ok = 0;
    assert(download_core_finish(NULL, &owner, ticket.token, &digest, &done) == DOWNLOAD_STORAGE &&
           !done.file);
    assert(downloads_count(2) == before + 1);
    assert(download_core_finish(NULL, &other, ticket.token, &digest, &done) == DOWNLOAD_TICKET);
    readable = 0;
    assert(download_core_finish(NULL, &owner, ticket.token, &digest, &done) == DOWNLOAD_DENIED);
    readable = 1;
    digest.bytes[0]++;
    assert(download_core_finish(NULL, &owner, ticket.token, &digest, &done) == DOWNLOAD_INVALID);
    digest.bytes[0]--;
    assert(download_core_finish(NULL, &owner, ticket.token, &digest, &done) == DOWNLOAD_STORAGE &&
           !done.file);
    assert(downloads_count(2) == before + 1);
    policy_ok = 1;
    if (restart_before_retry) {
        downloads_close();
        assert(downloads_open(directory));
    }
    assert(download_core_finish(NULL, &owner, ticket.token, &digest, &done) == DOWNLOAD_OK &&
           done.file == 2);
    assert(download_core_finish(NULL, &owner, ticket.token, &digest, &done) == DOWNLOAD_OK &&
           done.file == 2);
    assert(downloads_count(2) == before + 1);
    downloads_close();
    assert(downloads_open(directory));
    assert(download_core_finish(NULL, &owner, ticket.token, &digest, &done) == DOWNLOAD_OK &&
           done.file == 2);
    unsigned matches = 0;
    for (size_t i = 0; i < download_repository_count(); i++) {
        DownloadReceipt row;
        assert(download_repository_get(i, &row));
        if (!strcmp(row.token, ticket.token)) {
            matches++;
        }
    }
    assert(matches == 1 && downloads_count(2) == before + 1);
    downloads_close();
}

static DownloadReceipt receipt(unsigned number, uint32_t file, const char *protocol) {
    DownloadReceipt r = {0};
    r.file = file;
    r.size = 123;
    strcpy(r.subject, "member:1");
    snprintf(r.token, sizeof(r.token), "%032x", number);
    strcpy(r.protocol, protocol);
    return r;
}
/* Force publication to fail after syncing a complete candidate. The original
 * three receipts must still be usable when the application reopens the log. */
static void blocked_replacement(const char *directory) {
    char path[4096];
    int n = snprintf(path, sizeof(path), "%s/downloads.dat", directory);
    assert(n > 0 && (size_t)n < sizeof(path));
    assert(download_repository_open(directory));
    for (unsigned i = 1; i <= 3; i++) {
        DownloadReceipt row = receipt(i, 1, "LINE");
        assert(download_repository_append(&row));
    }
#ifdef _WIN32
    /* A second CRT descriptor denies delete sharing across MoveFileEx. */
    int held = _open(path, _O_RDONLY | _O_BINARY);
    assert(held >= 0);
#else
    /* Keep the live descriptor open, but put a directory at the target. */
    char saved[4096];
    n = snprintf(saved, sizeof(saved), "%s/old.dat", directory);
    assert(n > 0 && (size_t)n < sizeof(saved));
    assert(!rename(path, saved));
    assert(!mkdir(path, 0700));
#endif
    keep_limit = 1;
    assert(!downloads_prune(NULL));
    assert(!download_repository_ready());
    DownloadReceipt extra = receipt(4, 1, "LINE");
    assert(!download_repository_append(&extra));
    /* A broken journal must not start a second replacement. */
    unsigned calls = policy_calls;
    assert(!downloads_prune(NULL) && policy_calls == calls);
    download_repository_close();
#ifdef _WIN32
    assert(!_close(held));
#else
    assert(!rmdir(path));
    assert(!rename(saved, path));
#endif
    assert(download_repository_open(directory));
    assert(download_repository_count() == 3 && downloads_count(1) == 3);
    for (unsigned i = 0; i < 3; i++) {
        DownloadReceipt actual;
        DownloadReceipt expected = receipt(i + 1, 1, "LINE");
        assert(download_repository_get(i, &actual) && !strcmp(actual.token, expected.token));
    }
    download_repository_close();
    puts("PASS: failed replacement blocks appends and preserves the original receipts");
}

/* Reject impossible sizes before realloc, leaving the allocation and capacity intact. */
static void check_append_limits(void) {
    size_t capacity = 0;
    assert(!store_reserve_append(NULL, 0, &capacity, SIZE_MAX, 2));
    assert(capacity == 0);
    unsigned char *bytes = store_reserve_append(NULL, 0, &capacity, 2, sizeof(*bytes));
    assert(bytes && capacity == 2);
    bytes[0] = 17;
    assert(store_reserve_append(bytes, 1, &capacity, 2, sizeof(*bytes)) == bytes);
    assert(!store_reserve_append(bytes, 2, &capacity, 2, SIZE_MAX));
    assert(capacity == 2 && bytes[0] == 17);
    free(bytes);

    capacity = SIZE_MAX / 2 + 1;
    assert(!store_reserve_append(NULL, capacity, &capacity, 2, 1));
    assert(capacity == SIZE_MAX / 2 + 1);
}

/* Cross the first receipt allocation during both live append and replay. */
static void check_receipt_growth(const char *directory) {
    assert(download_repository_open(directory));
    size_t start = download_repository_count();
    uint64_t total = downloads_count(1);
    for (unsigned i = 0; i < 129; i++) {
        DownloadReceipt item = receipt(1000 + i, 1, "TEXT");
        assert(download_repository_append(&item));
    }
    for (unsigned pass = 0; pass < 2; pass++) {
        if (pass) {
            download_repository_close();
            assert(download_repository_open(directory));
        }
        assert(downloads_count(1) == total + 129);
        assert(download_repository_count() == start + 129);
        for (unsigned i = 0; i < 129; i++) {
            DownloadReceipt item;
            DownloadReceipt expected = receipt(1000 + i, 1, "TEXT");
            assert(download_repository_get(start + i, &item));
            assert(item.file == expected.file && item.size == expected.size);
            assert(!strcmp(item.token, expected.token) &&
                   !strcmp(item.protocol, expected.protocol));
        }
    }
    download_repository_close();
    puts("PASS: receipt order and totals across growth and reopen");
}

/* Independent byte oracle for the small sequence numbers, file IDs and texts
 * in this fixture. The time field must retain all eight original bytes. */
static void check_record(int fd, char kind, unsigned sequence, unsigned file, uint64_t at,
                         const char *text) {
    unsigned char actual[DJ_ROW];
    assert(dj_io(fd, actual, sizeof(actual), 0) == DJ_ROW);
    unsigned char expected[DJ_ROW] = {0};
    assert(sequence <= 255 && file <= 255 && strlen(text) <= 255);
    expected[0] = (unsigned char)kind;
    expected[4] = (unsigned char)sequence;
    expected[12] = (unsigned char)file;
    for (unsigned i = 0; i < 8; i++) {
        expected[16 + i] = (unsigned char)(at >> (8 * i));
    }
    expected[24] = (unsigned char)strlen(text);
    memcpy(expected + 28, text, strlen(text));
    uint32_t sum = 2166136261u;
    for (size_t i = 0; i < DJ_ROW - 4; i++) {
        sum = (sum ^ expected[i]) * 16777619u;
    }
    for (unsigned i = 0; i < 4; i++) {
        expected[DJ_ROW - 4 + i] = (unsigned char)(sum >> (8 * i));
    }
    assert(!memcmp(actual, expected, sizeof(actual)));
}

static void check_legacy_record(const char *path, const DurableRow *item) {
    int fd = DJ_OPEN(path);
    assert(fd >= 0 && DJ_SEEK(fd, 8, SEEK_SET) == 8);
    check_record(fd, 'D', 1, 1, item->time, item->text);
    assert(!DJ_CLOSE(fd));
}

static void check_retained_records(const char *path, const DownloadReceipt kept[3]) {
    int fd = DJ_OPEN(path);
    assert(fd >= 0 && DJ_SEEK(fd, 8, SEEK_SET) == 8);
    check_record(fd, 'S', 1, 1, 0, "8");
    for (unsigned i = 0; i < 3; i++) {
        char text[128];
        int n = snprintf(text, sizeof(text), "member:1 %s 123 %s", kept[i].token, kept[i].protocol);
        assert(n > 0 && (size_t)n < sizeof(text));
        check_record(fd, 'd', i + 2, kept[i].file, kept[i].at, text);
    }
    unsigned char extra;
    assert(dj_io(fd, &extra, 1, 0) == 0);
    assert(!DJ_CLOSE(fd));
}

static void interrupted_selection(const char *directory) {
    DownloadReceipt before[11], row;
    for (size_t i = 0; i < 11; i++) {
        assert(download_repository_get(i, &before[i]));
    }
    policy_calls = 0;
    fail_policy_call = 6;
    assert(!downloads_prune(NULL));
    assert(policy_calls == 6 && download_repository_ready());
    fail_policy_call = 0;
    for (int pass = 0; pass < 2; pass++) {
        if (pass) {
            download_repository_close();
            assert(download_repository_open(directory));
        }
        assert(download_repository_count() == 11 && downloads_count(1) == 10);
        for (size_t i = 0; i < 11; i++) {
            assert(download_repository_get(i, &row));
            assert(row.at == before[i].at && row.file == before[i].file);
            assert(!strcmp(row.token, before[i].token));
        }
    }
}

static void check_snapshot_creation(const char *path) {
    char temporary[4096];
    size_t length = strlen(path) + strlen(".retaining-") + 16;
    assert(length < sizeof(temporary));
    assert(!journal_retention_path(path, temporary, length));
    int fd = journal_retention_open(path, temporary, length + 1);
    assert(fd >= 0 && strlen(temporary) == length);
    assert(!strncmp(temporary, path, strlen(path)));
    assert(!strncmp(temporary + strlen(path), ".retaining-", strlen(".retaining-")));
    assert(strspn(temporary + length - 16, "0123456789abcdef") == 16);
    assert(journal_write_exact(fd, "old", 3));
    assert(DJ_CLOSE(fd) == 0);
    assert(journal_snapshot_create(temporary) < 0);
    FILE *input = fopen(temporary, "rb");
    char data[3];
    assert(input && fread(data, 1, sizeof(data), input) == sizeof(data));
    assert(!memcmp(data, "old", 3));
    assert(!fclose(input) && !remove(temporary));
}

/* Probe the common snapshot writer without publishing an artificial journal. */
static void check_snapshot_limits(const char *path) {
    Durable next = {.fd = DJ_OPEN(path), .sequence = UINT32_MAX - 1};
    assert(next.fd >= 0);
    char text[DJ_TEXT + 2];
    memset(text, 'a', sizeof(text) - 1);
    text[DJ_TEXT + 1] = 0;
    assert(!dj_snapshot(&next, 'S', 1, 2, UINT64_MAX, text));
    assert(next.sequence == UINT32_MAX - 1 && DJ_SEEK(next.fd, 0, SEEK_CUR) == 0);
    text[DJ_TEXT] = 0;
    assert(dj_snapshot(&next, 'S', 1, 2, UINT64_MAX, text));
    assert(next.sequence == UINT32_MAX);
    assert(!dj_snapshot(&next, 'L', 3, 4, 0, ""));
    assert(next.sequence == UINT32_MAX && DJ_SEEK(next.fd, 0, SEEK_END) == DJ_ROW);

    unsigned char actual[DJ_ROW];
    assert(DJ_SEEK(next.fd, 0, SEEK_SET) == 0);
    assert(dj_io(next.fd, actual, sizeof(actual), 0) == DJ_ROW);
    assert(record_get32(actual + 4) == UINT32_MAX && record_get64(actual + 16) == UINT64_MAX);
    assert(record_get32(actual + 24) == DJ_TEXT && !memcmp(actual + 28, text, DJ_TEXT));
    dj_close(&next);
}

/** Preparation leaves the descriptor with the caller, including on sync failure. */
static void check_journal_prepare(const char *path) {
    int fd = DJ_OPEN(path);
    assert(fd >= 0);
#ifndef _WIN32
    char invalid[4097];
    int n = snprintf(invalid, sizeof(invalid), "%s/missing/row", path);
    assert(n > 0 && (size_t)n < sizeof(invalid));
    assert(!dj_prepare(fd, invalid, "LNDOWN01"));
    assert(DJ_SEEK(fd, 0, SEEK_END) == 0);
    memset(invalid, 'x', sizeof(invalid) - 1);
    invalid[sizeof(invalid) - 1] = 0;
    assert(!dj_prepare(fd, invalid, "LNDOWN01"));
    assert(DJ_SEEK(fd, 0, SEEK_END) == 0);
#endif
    assert(dj_prepare(fd, path, "LNDOWN01"));
    assert(DJ_SEEK(fd, 0, SEEK_CUR) == 8);
    assert(!DJ_CLOSE(fd));
    fd = DJ_OPEN(path);
    assert(fd >= 0 && !dj_prepare(fd, path, "BADMAGIC"));
    assert(DJ_SEEK(fd, 0, SEEK_END) == 8);
    assert(!DJ_CLOSE(fd));
}

static void check_saturated_replay(const char *directory, const char *path, const char *legacy) {
    Durable log;
    assert(dj_open(&log, path, "LNDOWN01", NULL, NULL));
    assert(dj_snapshot(&log, 'S', 0, 65, 0, "18446744073709551614"));
    assert(dj_snapshot(&log, 'D', 0, 65, 42, legacy));
    assert(dj_snapshot(&log, 'd', 0, 1, 43, "member:2 0123456789abcdef0123456789abcdef 0 UNKNOWN"));
    dj_close(&log);
    assert(download_repository_open(directory));
    assert(downloads_count(65) == UINT64_MAX && !downloads_count(64) && downloads_count(1) == 1);
    DownloadReceipt item = receipt(9, 65, "LINE");
    assert(!download_repository_append(&item) && download_repository_ready());
    assert(download_repository_count() == 2 && download_repository_get(0, &item));
    assert(item.at == 42 && item.size == 123 && !strcmp(item.protocol, "UNKNOWN"));
    assert(download_repository_get(1, &item) && item.at == 43 && !item.size);
    assert(!strcmp(item.subject, "member:2") && !strcmp(item.protocol, "UNKNOWN"));
    download_repository_close();
    puts("PASS: receipt replay validation, sparse totals and saturation");
}

/* Failed replay must discard both partial summaries and receipt rows
 * before the caller can inspect or rotate them. */
static void check_discarded_replay(void) {
    assert(!download_repository_ready());
    assert(!download_repository_count());
    assert(!downloads_count(1) && !downloads_count(2) && !downloads_count(65));
    unsigned calls = policy_calls;
    assert(!downloads_prune(NULL) && policy_calls == calls);
}

/* All rows have a correct envelope and checksum. Refusal must come from the
 * receipt store rather than from the generic journal reader. */
static void check_replay(const char *directory) {
    static const char legacy[] = "member:1 0123456789abcdef0123456789abcdef 123";
    static const char current[] = "member:1 0123456789abcdef0123456789abcdef 123 LINE";
    static const struct {
        char kind;
        uint32_t actor;
        uint32_t file;
        const char *text;
    } invalid[] = {
        {'S', 0, 0, "1"},
        {'S', 0, VAULT_ID_MAX + 1, "1"},
        {'S', 1, 2, "1"},
        {'S', 0, 1, "2"},
        {'S', 0, 2, "0"},
        {'S', 0, 2, "03"},
        {'S', 0, 2, "+3"},
        {'S', 0, 2, "3 "},
        {'S', 0, 2, ""},
        {'S', 0, 2, " 3"},
        {'S', 0, 2, "3 0"},
        {'S', 0, 2, "3x"},
        {'S', 0, 2, "018446744073709551615"},
        {'D', 0, 2, current},
        {'d', 0, 2, legacy},
        {'d', 1, 2, current},
        {'d', 0, 0, current},
        {'d', 0, VAULT_ID_MAX + 1, current},
        {'d', 0, 65, current},
        {'d', 0, 2, "member:1 0123456789abcdef0123456789abcdeF 123 LINE"},
        {'d', 0, 2, "member:1 0123456789abcdef0123456789abcdef 1073741825 LINE"},
        {'d', 0, 2, "member:1 0123456789abcdef0123456789abcdef 123 line"},
        {'d', 0, 2, "member:1 0123456789abcdef0123456789abcdef 123 LINE extra"},
        {'X', 0, 2, current},
    };
    char path[4096];
    int n = snprintf(path, sizeof(path), "%s/downloads.dat", directory);
    assert(n > 0 && (size_t)n < sizeof(path));
    Durable log;
    assert(dj_open(&log, path, "LNDOWN01", NULL, NULL));
    assert(dj_snapshot(&log, 'S', 0, 1, 0, "3"));
    assert(dj_snapshot(&log, 'S', 0, 65, 0, "18446744073709551615"));
    dj_close(&log);
    assert(download_repository_open(directory) && !download_repository_count());
    assert(downloads_count(1) == 3 && downloads_count(65) == UINT64_MAX);
    download_repository_close();
    assert(!remove(path));
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        assert(dj_open(&log, path, "LNDOWN01", NULL, NULL));
        assert(dj_snapshot(&log, 'S', 0, 1, 0, "3"));
        assert(dj_snapshot(&log, 'S', 0, 65, 0, "18446744073709551615"));
        assert(dj_snapshot(&log, invalid[i].kind, invalid[i].actor, invalid[i].file, 0,
                           invalid[i].text));
        dj_close(&log);
        assert(!download_repository_open(directory));
        assert(!download_repository_ready());
        check_discarded_replay();
        download_repository_close();
        assert(!remove(path));
    }
    assert(dj_open(&log, path, "LNDOWN01", NULL, NULL));
    assert(dj_snapshot(&log, 'D', 0, 1, 42, legacy));
    assert(dj_snapshot(&log, 'S', 0, 2, 0, "1"));
    dj_close(&log);
    assert(!download_repository_open(directory));
    check_discarded_replay();
    download_repository_close();
    assert(!remove(path));

    check_saturated_replay(directory, path, legacy);
}

/* Change limits without an append. Two files share a board, while file
 * one has an independent limit. Always consult policy, even for a no-op. */
static void check_policy_change(const char *directory) {
    const unsigned files[] = {1, 65, 2, 1, 65, 1, 2};
    assert(download_repository_open(directory));
    for (unsigned i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        DownloadReceipt r = receipt(i + 1, files[i], "LINE");
        assert(download_repository_append(&r));
    }
    const unsigned limits[] = {0, 4};
    for (unsigned i = 0; i < sizeof(limits) / sizeof(limits[0]); i++) {
        keep_limit = limits[i];
        policy_calls = 0;
        assert(downloads_prune(NULL));
        assert(policy_calls == 7 && download_repository_count() == 7);
    }
    keep_limit = 2;
    policy_calls = 0;
    assert(downloads_prune(NULL));
    assert(policy_calls == 7);
    for (int pass = 0; pass < 2; pass++) {
        policy_calls = 0;
        assert(downloads_prune(NULL));
        assert(policy_calls == 4 && download_repository_count() == 4);
        for (unsigned i = 0; i < 4; i++) {
            DownloadReceipt expected = receipt(i + 4, files[i + 3], "LINE"), r;
            assert(download_repository_get(i, &r));
            assert(r.file == expected.file && !strcmp(r.token, expected.token));
        }
        assert(downloads_count(1) == 3 && downloads_count(65) == 2 && downloads_count(2) == 2);
        download_repository_close();
        if (!pass) {
            assert(download_repository_open(directory));
        }
    }
    keep_limit = 0;
    puts("PASS: unchanged, tightened and reapplied limits across file boards");
}

/* Leave the reopened repository ready for the retention checks. */
static void check_protocol_history(const char *directory, const char *path) {
    /* Real legacy D row, before transfer protocol was recorded. */
    Durable old = {-1, 0, 0};
    assert(dj_open(&old, path, "LNDOWN01", NULL, NULL));
    DurableRow legacy = {0};
    legacy.kind = 'D';
    legacy.target = 1;
    strcpy(legacy.text, "member:1 00000000000000000000000000000001 123");
    assert(dj_append(&old, &legacy));
    dj_close(&old);
    check_legacy_record(path, &legacy);
    assert(download_repository_open(directory) && download_repository_ready());
    DownloadReceipt row;
    assert(download_repository_get(0, &row));
    assert(!strcmp(row.protocol, "UNKNOWN") && row.file == 1 && downloads_count(1) == 1);
    row = receipt(2, 1, "M-LINK");
    assert(!download_repository_append(&row));
    row = receipt(2, 1, "zmodem");
    assert(!download_repository_append(&row));
    assert(download_repository_count() == 1 && downloads_count(1) == 1);
    const char *protocols[] = {"LINE",  "ZMODEM", "XMODEM",     "YMODEM",   "YMODEM-G",
                               "MLINK", "TEXT",   "XMODEM-SUM", "XMODEM-1K"};
    for (unsigned i = 0; i < 9; i++) {
        row = receipt(i + 2, 1, protocols[i]);
        assert(download_repository_append(&row) && downloads_prune(NULL));
    }
    row = receipt(11, 2, "LINE");
    assert(download_repository_append(&row) && downloads_prune(NULL));
    assert(download_repository_count() == 11 && downloads_count(1) == 10 &&
           downloads_count(2) == 1);
    download_repository_close();
    assert(!download_repository_ready());
    assert(download_repository_open(directory));
    for (unsigned i = 0; i < 9; i++) {
        assert(download_repository_get(i + 1, &row));
        assert(!strcmp(row.protocol, protocols[i]));
    }
    assert(downloads_count(1) == 10 && downloads_count(2) == 1);
    puts("PASS: legacy D/new d journal replay, all protocols, cumulative totals and restart");
}

/* A failed lookup must not leave a previous ticket or its owner in the output. */
static void check_refused_receipt(size_t index) {
    DownloadReceipt row;
    memset(&row, 0x5a, sizeof(row));
    assert(!download_repository_get(index, &row));
    const DownloadReceipt empty = {0};
    assert(!memcmp(row.token, empty.token, sizeof(row.token)));
    assert(!memcmp(row.subject, empty.subject, sizeof(row.subject)));
    assert(!memcmp(row.protocol, empty.protocol, sizeof(row.protocol)));
    assert(!row.file && !row.size && !row.at);
}

/* Close the repository before checking the retained records on disk. */
static void check_retained_window(const char *directory, const char *path) {
    DownloadReceipt row;
    keep_limit = 2;
    interrupted_selection(directory);
    DownloadReceipt kept[3];
    for (unsigned i = 0; i < 3; i++) {
        assert(download_repository_get(i + 8, &kept[i]));
    }
    puts("PASS: legacy journal bytes and interrupted retention selection before replacement");
    assert(downloads_prune(NULL));
    assert(download_repository_count() == 3 && downloads_count(1) == 10 && downloads_count(2) == 1);
    assert(download_repository_get(0, &row) && !strcmp(row.protocol, "XMODEM-SUM"));
    assert(download_repository_get(1, &row) && !strcmp(row.protocol, "XMODEM-1K"));
    assert(download_repository_get(2, &row) && row.file == 2);
    assert(!download_repository_get(0, NULL));
    check_refused_receipt(download_repository_count());
    assert(download_repository_get(0, &row) && !strcmp(row.protocol, "XMODEM-SUM"));
    download_repository_close();
    check_retained_records(path, kept);
}

static void check_prune_retry(const char *directory) {
    /* Preserve the existing partial-commit boundary. A failed prune can follow
     * a durable receipt. It is not a rollback and must not be reported as one. */
    policy_ok = 0;
    DownloadReceipt row = receipt(12, 2, "TEXT");
    assert(download_repository_append(&row));
    assert(!downloads_prune(NULL));
    assert(downloads_count(2) == 2);
    download_repository_close();
    policy_ok = 1;
    assert(download_repository_open(directory));
    assert(downloads_count(2) == 2);
    download_repository_close();
    retry_completion(directory, 0);
    retry_completion(directory, 1);
    check_receipt_growth(directory);
    puts("PASS: failed retention, live retry, restart and replay count the same receipt once");
}

static void check_damaged_tail(const char *directory, const char *path) {
    int fd = DJ_OPEN(path);
    assert(fd >= 0);
    long long before = (long long)DJ_SEEK(fd, 0, SEEK_END);
    assert(before > 8);
    assert(DJ_WRITE(fd, "bad", 3) == 3);
    assert(!DJ_SYNC(fd));
    assert(!DJ_CLOSE(fd));
    assert(!download_repository_open(directory));
    /* Rows preceding the damaged tail must remain inaccessible. */
    assert(!download_repository_ready());
    check_refused_receipt(0);
    check_discarded_replay();
    download_repository_close();
    fd = DJ_OPEN(path);
    assert(fd >= 0 && (long long)DJ_SEEK(fd, 0, SEEK_END) == before + 3);
    assert(!DJ_CLOSE(fd));
}

int main(int argc, char **argv) {
    assert(argc == 2 || argc == 3);
    if (argc == 3 && !strcmp(argv[2], "--replay")) {
        check_replay(argv[1]);
        return 0;
    }
    if (argc == 3 && !strcmp(argv[2], "--blocked-replacement")) {
        blocked_replacement(argv[1]);
        return 0;
    }
    if (argc == 3 && !strcmp(argv[2], "--policy-change")) {
        check_policy_change(argv[1]);
        return 0;
    }
    check_append_limits();
#ifndef _WIN32
    if (argc == 3) {
        assert(storage_init(argv[2]));
    }
#endif
    char path[4096];
    assert(snprintf(path, sizeof(path), "%s/downloads.dat", argv[1]) > 0);
    if (argc == 2) {
        char probe[4096];
        int n = snprintf(probe, sizeof(probe), "%s/prepare.dat", argv[1]);
        assert(n > 0 && (size_t)n < sizeof(probe));
        check_snapshot_creation(probe);
        check_snapshot_limits(probe);
        assert(!remove(probe));
        check_journal_prepare(probe);
        assert(!remove(probe));
    }
    check_protocol_history(argv[1], path);
    check_retained_window(argv[1], path);
#ifndef _WIN32
    if (argc == 3) {
        storage_shutdown();
        assert(storage_init(argv[2]));
    }
#endif
    assert(download_repository_open(argv[1]));
    assert(download_repository_count() == 3 && downloads_count(1) == 10 && downloads_count(2) == 1);
    assert(downloads_prune(NULL));
    assert(download_repository_count() == 3);
    puts(
        "PASS: actual retention replacement, S summaries, per-board windows, cumulative totals after reopen");

    check_prune_retry(argv[1]);
    check_damaged_tail(argv[1], path);
#ifndef _WIN32
    storage_shutdown();
#endif
    puts(
        "PASS: failed prune after committed receipt, restart consistency and damaged-tail refusal without truncation");
    return 0;
}
