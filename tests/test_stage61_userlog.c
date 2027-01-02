#define _POSIX_C_SOURCE 200809L
#include "app_limits.h"
#include "durable.h"
#include "userlog.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif
static void check_member_switch(uint64_t now, uint64_t seconds, int closed) {
    UserlogSessionPage page;
    assert(!userlog_session_page(3, 0, 0, now, &page));
    assert(page.count == 1 && !page.next);
    const UserlogSessionRow first = page.rows[0];
    assert(first.user == 3 && first.seconds == 63 && first.ordinal == 1 && first.logout_at);
    assert(!strcmp(first.transport, "TELNET"));
    assert(!userlog_session_page(4, 0, 0, now, &page));
    assert(page.count == 1 && !page.next);
    assert(page.rows[0].user == 4 && page.rows[0].ordinal == 1);
    assert(page.rows[0].connection == first.connection && page.rows[0].seconds == seconds);
    assert(!!page.rows[0].logout_at == closed);
}

static void check_retained_pair(uint64_t now, int closed) {
    UserlogSessionPage page;
    assert(!userlog_session_page(5, 0, 0, now, &page));
    assert(page.count == 1 && !page.next);
    const UserlogSessionRow first = page.rows[0];
    assert(!strcmp(first.transport, "TELNET") && first.seconds == (closed ? 71 : 65));
    assert(!!first.logout_at == closed);
    assert(!userlog_session_page(6, 0, 0, now, &page));
    assert(page.count == 1 && !page.next);
    const UserlogSessionRow second = page.rows[0];
    assert(!strcmp(second.transport, "RAW") && second.seconds == (closed ? 75 : 63));
    assert(!!second.logout_at == closed);
    assert(first.connection && second.connection && first.connection != second.connection);
}

/* The replay allocator fills the lowest slot first. Both live slots must
 * survive repeated renumbering in their original, noncontiguous positions. */
static void retain_sparse_slots(const char *path) {
    assert(userlog_connect(7, "TELNET", 200000));
    assert(userlog_update(7, 5, 200000));
    assert(userlog_connect(2, "RAW", 202000));
    assert(userlog_update(2, 6, 202000));
    assert(userlog_update(2, 6, 262000));
    for (unsigned i = 0; i < 5; i++) {
        uint64_t now = 263000 + 100 * i;
        assert(userlog_connect(0, "RAW", now));
        assert(userlog_disconnect(0, now + 50));
    }
    check_retained_pair(265000, 0);
    assert(userlog_disconnect(7, 271000));
    assert(userlog_disconnect(2, 277000));
    check_retained_pair(280000, 1);
    userlog_close();
    assert(userlog_open(path));
    check_retained_pair(280000, 1);
}

/* A valid first event must still be refused in a header-only lock file. */
static void check_lock_contents(const char *base) {
    char path[4096];
    int n = snprintf(path, sizeof(path), "%s.userlog", base);
    assert(n > 0 && (size_t)n < sizeof(path));
    unsigned char event[4096];
    FILE *journal = fopen(path, "rb");
    assert(journal && !fseek(journal, 8, SEEK_SET));
    assert(fread(event, 1, sizeof(event), journal) == sizeof(event));
    assert(!fclose(journal));

    n = snprintf(path, sizeof(path), "%s.userlog.lock", base);
    assert(n > 0 && (size_t)n < sizeof(path));
    FILE *lock = fopen(path, "ab");
    assert(lock && fwrite(event, 1, sizeof(event), lock) == sizeof(event));
    assert(!fclose(lock));
    assert(!userlog_open(base));
    userlog_close();
    lock = fopen(path, "rb");
    assert(lock && !fseek(lock, 0, SEEK_END) && ftell(lock) == 8 + (long)sizeof(event));
    assert(!fclose(lock));
    assert(!remove(path));
    assert(userlog_open(base));
    userlog_close();
}

/* All rows have valid sequence numbers and checksums. Leave an invalid
 * baseline intact and require a clean restart before accepting another one. */
static void check_summary_fields(const char *base) {
    static const char *const invalid[] = {
        "",       "0 0 0",  "01 0 0", "1 00 0", "1 0 00", "1 0 253402300800",
        " 1 0 0", "1  0 0", "1 0  0", "1 0 0 ", "1 0",    "1 0 0 1",
        "+1 0 0", "1 +1 0", "1 0 +1", "1 0 0x", "1\t0 0", "1 0\t0",
    };
    char path[4096];
    int bytes = snprintf(path, sizeof(path), "%s.summary", base);
    assert(bytes > 0 && (size_t)bytes < sizeof(path));
    Durable log;
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        assert(dj_open(&log, path, "LNUSER01", NULL, NULL));
        assert(dj_snapshot(&log, 'S', 1, 0, 0, "1 0 0"));
        assert(dj_snapshot(&log, 'S', 2, 0, 0, invalid[i]));
        dj_close(&log);
        assert(!userlog_open_file(path));
        userlog_close();
        FILE *input = fopen(path, "rb");
        assert(input && !fseek(input, 0, SEEK_END) && ftell(input) == 8 + 2 * DJ_ROW);
        assert(!fclose(input));
        assert(!remove(path));
    }
    assert(dj_open(&log, path, "LNUSER01", NULL, NULL));
    assert(dj_snapshot(&log, 'S', 1, 0, 0, "1 0 0"));
    assert(
        dj_snapshot(&log, 'S', 2, 0, 0, "18446744073709551615 18446744073709551615 253402300799"));
    dj_close(&log);
    assert(userlog_open_file(path));
    UserlogReport report;
    assert(!userlog_snapshot(1, 0, 0, 1, 0, &report));
    assert(report.logins == 1 && !report.seconds && !report.last);
    assert(!userlog_snapshot(2, 0, 0, 1, 0, &report));
    assert(report.logins == UINT64_MAX && report.seconds == UINT64_MAX / 1000);
    assert(report.last == UINT64_C(253402300799));
    userlog_close();
    puts("PASS: canonical connection totals and timestamp boundaries");
}

/* Test the existing physical lock file without recreating it. POSIX locks
 * belong to a process, so opening and closing it in the owner would release
 * the very lock being checked. Windows locks distinguish separate handles. */
static void check_ledger_lock(const char *path, int available) {
    char name[4120];
    int n = snprintf(name, sizeof(name), "%s.lock", path);
    assert(n > 0 && (size_t)n < sizeof(name));
#ifdef _WIN32
    int fd = _open(name, _O_RDWR | _O_BINARY);
    assert(fd >= 0 && journal_try_lock(fd) == available);
    assert(!_close(fd));
#else
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        int fd = open(name, O_RDWR);
        _exit(fd >= 0 && journal_try_lock(fd) == available ? 0 : 1);
    }
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
#endif
}

/* A valid login record can still exceed the accumulated login count.
 * It remains on disk. Do not accept a later row or expose partial statistics. */
static void check_apply_failure(const char *base) {
    char path[4096];
    int bytes = snprintf(path, sizeof(path), "%s.overflow", base);
    assert(bytes > 0 && (size_t)bytes < sizeof(path));
    Durable log;
    assert(dj_open(&log, path, "LNUSER01", NULL, NULL));
    assert(dj_snapshot(&log, 'S', 1, 0, 0, "18446744073709551615 0 0"));
    dj_close(&log);

    assert(userlog_open_file(path));
    assert(userlog_connect(0, "RAW", 1000));
    assert(!userlog_update(0, 1, 1100));
    assert(!userlog_connect(1, "TELNET", 1200));
    assert(!userlog_disconnect(0, 1300));
    assert(!userlog_maintain());
    UserlogReport report;
    const char *error = userlog_snapshot(1, 0, 0, 1, 1400, &report);
    assert(error && !strcmp(error, "ERR userlog storage\r\n"));
    check_ledger_lock(path, 0);
    userlog_close();

    assert(!userlog_open_file(path));
    check_ledger_lock(path, 1);
    userlog_close();
    FILE *input = fopen(path, "rb");
    assert(input && !fseek(input, 8 + 2 * DJ_ROW, SEEK_SET));
    unsigned char bytes_on_disk[DJ_ROW];
    assert(fread(bytes_on_disk, 1, DJ_ROW, input) == DJ_ROW);
    DurableRow last;
    assert(dj_decode(bytes_on_disk, 2, &last));
    assert(last.kind == 'L' && last.actor == 1 && last.target == 2);
    assert(fgetc(input) == EOF && feof(input));
    assert(!fclose(input));
    puts("PASS: login overflow stops appends and preserves the rejected row");
}

typedef struct {
    Durable *log;
    unsigned calls;
} Observer;

/* Inspect the new row through the same descriptor. Reject the second row
 * after checking both the sequence and the exact on-disk contents. */
static int observe_append(void *context, const DurableRow *item) {
    Observer *observer = context;
    Durable *log = observer->log;
    observer->calls++;
    assert(!log->broken && log->sequence == observer->calls);
    assert(item->sequence == log->sequence);
    unsigned char bytes[DJ_ROW];
    assert(DJ_SEEK(log->fd, -DJ_ROW, SEEK_END) == 8 + (long)(log->sequence - 1) * DJ_ROW);
    assert(journal_read_bytes(log->fd, bytes, DJ_ROW) == DJ_ROW);
    DurableRow saved;
    assert(dj_decode(bytes, log->sequence - 1, &saved));
    assert(saved.time == item->time && saved.kind == item->kind);
    assert(saved.actor == item->actor && saved.target == item->target);
    assert(!strcmp(saved.text, item->text));
    return observer->calls == 1;
}

static void check_append_order(const char *base) {
    char path[4096];
    int bytes = snprintf(path, sizeof(path), "%s.order", base);
    assert(bytes > 0 && (size_t)bytes < sizeof(path));
    Durable log;
    DurableRow row = {.kind = 'C', .text = "RAW"};
    Observer observer = {&log, 0};
    assert(dj_open(&log, path, "LNUSER01", NULL, NULL));
    assert(!dj_append_apply(&log, &row, NULL, NULL));
    assert(log.broken && !log.sequence && DJ_SEEK(log.fd, 0, SEEK_END) == 8);
    dj_close(&log);

    assert(dj_open(&log, path, "LNUSER01", NULL, NULL));
    log.sequence = UINT32_MAX;
    assert(!dj_append_apply(&log, &row, observe_append, &observer));
    assert(log.broken && !observer.calls && log.sequence == UINT32_MAX);
    dj_close(&log);

    assert(dj_open(&log, path, "LNUSER01", NULL, NULL));
    assert(dj_append_apply(&log, &row, observe_append, &observer));
    row = (DurableRow){.kind = 'L', .actor = 1, .target = 1};
    assert(!dj_append_apply(&log, &row, observe_append, &observer));
    assert(!dj_append_apply(&log, &row, observe_append, &observer));
    assert(log.broken && observer.calls == 2 && log.sequence == 2);
    assert(DJ_SEEK(log.fd, 0, SEEK_END) == 8 + 2 * DJ_ROW);
    dj_close(&log);
    puts("PASS: apply only after append, no callback or retry on failure");
}

/* Two summary rows precede the event array. The connection start lies
 * outside the login page and gets a different ID during retention. */
static void check_late_login_page(uint32_t connection) {
    UserlogSessionPage page;
    assert(!userlog_session_page(0, 0, 1, 500000, &page));
    assert(page.count == 2);
    assert(page.rows[0].user == 2 && page.rows[0].ordinal == 8 && page.rows[0].seconds == 9);
    assert(page.rows[1].user == 1 && page.rows[1].ordinal == 6 && page.rows[1].seconds == 3);
    for (unsigned i = 0; i < page.count; i++) {
        assert(page.rows[i].connection == connection);
        assert(!strcmp(page.rows[i].transport, "TELNET"));
    }
}

static void check_late_login(const char *base) {
    char path[4096];
    int bytes = snprintf(path, sizeof(path), "%s.late", base);
    assert(bytes > 0 && (size_t)bytes < sizeof(path));
    Durable log;
    assert(dj_open(&log, path, "LNUSER01", NULL, NULL));
    assert(dj_snapshot(&log, 'S', 1, 0, 0, "5 0 10"));
    assert(dj_snapshot(&log, 'S', 2, 0, 0, "7 0 10"));
    assert(dj_snapshot(&log, 'C', 0, 0, 11, "RAW"));
    assert(dj_snapshot(&log, 'E', 0, 3, 12, "0"));
    assert(dj_snapshot(&log, 'C', 0, 0, 13, "TELNET"));
    for (unsigned i = 0; i < 130; i++) {
        assert(dj_snapshot(&log, 'C', 0, 0, 14, "RAW"));
        assert(dj_snapshot(&log, 'E', 0, log.sequence, 15, "0"));
    }
    assert(dj_snapshot(&log, 'L', 1, 5, 16, ""));
    assert(dj_snapshot(&log, 'O', 1, 5, 19, "3000"));
    assert(dj_snapshot(&log, 'L', 2, 5, 20, ""));
    assert(dj_snapshot(&log, 'E', 2, 5, 29, "9000"));
    dj_close(&log);

    unsigned keep = userlog_keep;
    userlog_keep = 0;
    assert(userlog_open_file(path));
    check_late_login_page(5);
    userlog_keep = 1;
    assert(userlog_maintain());
    check_late_login_page(3);
    userlog_close();
    assert(userlog_open_file(path));
    check_late_login_page(3);
    userlog_close();
    userlog_keep = keep;
}

/* A recovered connection consumes one retention slot, just like a normal
 * disconnect. An open connection consumes none, even at the exact limit. */
static void check_closed_pair(char older, char newer) {
    UserlogReport page;
    assert(!userlog_snapshot(0, 0, 1, 0, 90000, &page));
    assert(page.count == 4 && !page.next);
    assert(page.rows[0].kind == newer && page.rows[0].connection == 3);
    assert(page.rows[1].kind == 'C' && page.rows[1].id == 3);
    assert(page.rows[2].kind == older && page.rows[2].connection == 1);
    assert(page.rows[3].kind == 'C' && page.rows[3].id == 1);
}

static void check_retention_limit(const char *base) {
    char path[4096];
    int bytes = snprintf(path, sizeof(path), "%s.limit", base);
    assert(bytes > 0 && (size_t)bytes < sizeof(path));
    unsigned keep = userlog_keep;
    userlog_keep = 2;
    assert(userlog_open_file(path));
    assert(userlog_connect(1, "TELNET", 1000));
    assert(userlog_disconnect(1, 2000));
    assert(userlog_connect(7, "RAW", 3000));
    userlog_close();
    assert(userlog_open_file(path));
    check_closed_pair('E', 'X');

    assert(userlog_connect(2, "RAW", 4000));
    assert(userlog_maintain());
    UserlogReport page;
    assert(!userlog_snapshot(0, 0, 1, 0, 5000, &page));
    assert(page.count == 5 && page.rows[0].kind == 'C' && page.rows[0].id == 5);
    assert(userlog_disconnect(2, 6000));
    check_closed_pair('X', 'E');
    assert(userlog_connect(1, "TELNET", 7000));
    assert(userlog_disconnect(1, 8000));
    check_closed_pair('E', 'E');
    assert(userlog_maintain());
    userlog_close();
    assert(userlog_open_file(path));
    check_closed_pair('E', 'E');
    userlog_close();
    userlog_keep = keep;
    puts("PASS: recovered and normal connections share the retention limit");
}

/* The highest account has only a summary. A lower account can be added after
 * it, and a later replacement must preserve both summaries. */
static void check_sparse_totals(const char *base) {
    unsigned keep = userlog_keep;
    userlog_keep = 1;
    char path[4096];
    int bytes = snprintf(path, sizeof(path), "%s.sparse", base);
    assert(bytes > 0 && (size_t)bytes < sizeof(path));
    Durable log;
    assert(dj_open(&log, path, "LNUSER01", NULL, NULL));
    assert(dj_snapshot(&log, 'S', MEMBER_MAX, 0, 0, "8 2500 253402300799"));
    dj_close(&log);

    UserlogReport report;
    assert(userlog_open_file(path));
    assert(!userlog_snapshot(0, 0, 1, 1, 1000, &report));
    assert(report.logins == 8 && report.seconds == 2 && report.last == UINT64_C(253402300799));
    assert(userlog_connect(1, "RAW", 1000));
    assert(userlog_update(1, 3, 1000));
    assert(userlog_disconnect(1, 2500));
    assert(userlog_connect(1, "TELNET", 3000));
    assert(userlog_update(1, 45, 3000));
    assert(userlog_disconnect(1, 5000));
    userlog_close();

    assert(userlog_open_file(path));
    assert(!userlog_snapshot(0, 0, 1, 1, 6000, &report));
    assert(report.logins == 10 && report.seconds == 6 && report.last == UINT64_C(253402300799));
    assert(!userlog_snapshot(MEMBER_MAX, 0, 0, 1, 6000, &report));
    assert(report.logins == 8 && report.seconds == 2);
    UserlogSessionPage page;
    assert(!userlog_session_page(0, 0, 1, 6000, &page));
    assert(page.count == 1 && page.rows[0].user == 45 && page.rows[0].connection == 3);
    userlog_close();

    bytes = snprintf(path, sizeof(path), "%s.empty", base);
    assert(bytes > 0 && (size_t)bytes < sizeof(path));
    assert(userlog_open_file(path));
    assert(!userlog_snapshot(MEMBER_MAX, 0, 0, 1, 7000, &report));
    assert(!report.logins && !report.seconds && !report.last);
    assert(!userlog_session_page(0, 0, 1, 7000, &page) && !page.count);
    userlog_close();
    userlog_keep = keep;
    puts("PASS: sparse login totals across retention, reopen and ledger switch");
}

/* Keep the same connection across several checkpoints and a member change.
 * Earlier, discarded logins for each user must remain in the summary. */
static void check_timed_retention(const char *base) {
    unsigned keep = userlog_keep;
    userlog_keep = 1;
    char path[4096];
    int bytes = snprintf(path, sizeof(path), "%s.timed", base);
    assert(bytes > 0 && (size_t)bytes < sizeof(path));
    assert(userlog_open_file(path));
    assert(userlog_connect(0, "RAW", 0));
    assert(userlog_update(0, 1, 1000));
    assert(userlog_update(0, 2, 3500));
    assert(userlog_disconnect(0, 7000));
    assert(userlog_connect(3, "TELNET", 8000));
    assert(userlog_update(3, 1, 8000));
    assert(userlog_update(3, 1, 68000));
    assert(userlog_update(3, 1, 128000));
    assert(userlog_update(3, 2, 133500));
    assert(userlog_update(3, 2, 193500));
    assert(userlog_update(3, 2, 253500));
    assert(userlog_connect(0, "RAW", 254000));
    assert(userlog_disconnect(0, 255000));

    UserlogReport report;
    assert(!userlog_snapshot(1, 0, 0, 1, 256000, &report));
    assert(report.logins == 2 && report.seconds == 128);
    assert(!userlog_snapshot(2, 0, 0, 1, 256000, &report));
    assert(report.logins == 2 && report.seconds == 126);
    assert(userlog_disconnect(3, 260000));
    userlog_close();

    assert(userlog_open_file(path));
    assert(!userlog_snapshot(1, 0, 0, 1, 261000, &report));
    assert(report.logins == 2 && report.seconds == 128);
    assert(!userlog_snapshot(2, 0, 0, 1, 261000, &report));
    assert(report.logins == 2 && report.seconds == 130);
    UserlogSessionPage page;
    assert(!userlog_session_page(0, 0, 1, 261000, &page));
    assert(page.count == 2 && !page.next);
    assert(page.rows[0].user == 2 && page.rows[0].seconds == 126);
    assert(page.rows[1].user == 1 && page.rows[1].seconds == 125);
    assert(page.rows[0].connection == 3 && page.rows[1].connection == 3);
    userlog_close();
    userlog_keep = keep;
    puts("PASS: checkpoint deltas across logins, retention and restart");
}

/* A long session can outlive a newer login by the same member. Retention
 * selects by disconnect order, then numbers the survivors after the summary. */
static void check_login_ordinals(const char *base) {
    unsigned keep = userlog_keep;
    userlog_keep = 0;
    char path[4096];
    int bytes = snprintf(path, sizeof(path), "%s.ordinals", base);
    assert(bytes > 0 && (size_t)bytes < sizeof(path));
    Durable log;
    assert(dj_open(&log, path, "LNUSER01", NULL, NULL));
    assert(dj_snapshot(&log, 'S', MEMBER_MAX, 0, 0, "18446744073709551612 0 1"));
    dj_close(&log);
    assert(userlog_open_file(path));
    assert(userlog_connect(1, "TELNET", 1000));
    assert(userlog_update(1, MEMBER_MAX, 1000));
    UserlogSessionPage page;
    assert(!userlog_session_page(MEMBER_MAX, 3, 0, 2000, &page));
    assert(page.count == 1 && page.rows[0].ordinal == UINT64_MAX - 2);

    assert(userlog_connect(2, "RAW", 3000));
    assert(userlog_update(2, MEMBER_MAX, 3000));
    assert(userlog_disconnect(2, 4000));
    assert(userlog_disconnect(1, 5000));
    assert(userlog_connect(2, "RAW", 6000));
    assert(userlog_update(2, MEMBER_MAX, 6000));
    assert(userlog_disconnect(2, 7000));
    assert(!userlog_session_page(0, 3, 1, 8000, &page));
    assert(page.count == 1 && page.rows[0].ordinal == UINT64_MAX - 2);
    assert(page.rows[0].seconds == 4 && !strcmp(page.rows[0].transport, "TELNET"));
    userlog_close();

    assert(userlog_open_file(path));
    assert(!userlog_session_page(0, 0, 1, 9000, &page));
    assert(page.count == 3 && !page.next);
    for (unsigned i = 0; i < page.count; i++) {
        assert(page.rows[i].ordinal == UINT64_MAX - i);
    }
    userlog_keep = 2;
    assert(userlog_maintain());
    assert(!userlog_session_page(MEMBER_MAX, 0, 0, 9000, &page));
    assert(page.count == 2 && page.rows[0].ordinal == UINT64_MAX);
    assert(page.rows[1].ordinal == UINT64_MAX - 1 && page.rows[1].seconds == 4);
    assert(!strcmp(page.rows[1].transport, "TELNET"));
    userlog_close();
    userlog_keep = keep;
    puts("PASS: lifetime ordinals at an old cursor, restart and out-of-order disconnects");
}

/* Read from a cursor that predates every checkpoint and the second login.
 * A later login on the same connection must not extend the first session. */
static void check_session_ends(const char *base) {
    unsigned keep = userlog_keep;
    userlog_keep = 0;
    char path[4096];
    int bytes = snprintf(path, sizeof(path), "%s.ends", base);
    assert(bytes > 0 && (size_t)bytes < sizeof(path));
    Durable log;
    assert(dj_open(&log, path, "LNUSER01", NULL, NULL));
    assert(dj_snapshot(&log, 'S', 2, 0, 0, "1 0 1"));
    assert(dj_snapshot(&log, 'C', 0, 0, 1, "RAW"));
    assert(dj_snapshot(&log, 'L', 2, 2, 2, ""));
    assert(dj_snapshot(&log, 'C', 0, 0, 3, "TELNET"));
    assert(dj_snapshot(&log, 'L', 2, 4, 4, ""));
    assert(dj_snapshot(&log, 'T', 2, 4, 64, "60000"));
    for (unsigned i = 0; i < 1000; i++) {
        char elapsed[32];
        bytes = snprintf(elapsed, sizeof(elapsed), "%u", (63 + i) * 1000);
        assert(bytes > 0 && (size_t)bytes < sizeof(elapsed));
        assert(dj_snapshot(&log, 'T', 2, 2, 65 + i, elapsed));
    }
    assert(dj_snapshot(&log, 'O', 2, 2, 1065, "1063000"));
    assert(dj_snapshot(&log, 'L', 2, 2, 1066, ""));
    assert(dj_snapshot(&log, 'T', 2, 4, 1067, "1062000"));
    assert(dj_snapshot(&log, 'E', 2, 2, 1073, "7000"));
    dj_close(&log);

    for (unsigned pass = 0; pass < 2; pass++) {
        assert(userlog_open_file(path));
        UserlogReport report;
        assert(!userlog_snapshot(0, 5, 1, 0, 0, &report));
        assert(report.count == 4 && !report.next);
        for (unsigned i = 0; i < report.count; i++) {
            assert(report.rows[i].kind == (i % 2 ? 'C' : 'L'));
            assert(report.rows[i].seconds == 0);
        }
        UserlogSessionPage page;
        assert(!userlog_session_page(2, 5, 0, 0, &page));
        assert(page.count == 2 && !page.next);
        assert(page.rows[0].connection == 4 && page.rows[0].seconds == 1062);
        assert(page.rows[0].logout_at && !strcmp(page.rows[0].transport, "TELNET"));
        assert(page.rows[1].connection == 2 && page.rows[1].seconds == 1063);
        assert(page.rows[1].logout_at == 1065 && !strcmp(page.rows[1].transport, "RAW"));
        assert(!userlog_session_page(2, 0, 0, 0, &page));
        assert(page.count == 1 && page.next && page.rows[0].seconds == 7);
        assert(page.rows[0].logout_at == 1073 && page.rows[0].ordinal == 4);
        userlog_close();
    }
    userlog_keep = keep;
    puts("PASS: session endpoints beyond the page, repeated login and recovered checkpoint");
}

static void check_all_usage(uint64_t now, uint64_t logins, uint64_t seconds) {
    UserlogReport all, first, last;
    assert(!userlog_snapshot(0, 0, 1, 1, now, &all));
    assert(!userlog_snapshot(1, 0, 0, 1, now, &first));
    assert(!userlog_snapshot(MEMBER_MAX, 0, 0, 1, now, &last));
    assert(all.logins == logins && all.logins == first.logins + last.logins);
    assert(all.last == (first.last > last.last ? first.last : last.last));
    assert(all.seconds == seconds);
}

/* Count fractional seconds across members before rounding, but never add
 * the uncheckpointed part of a live session to the saved totals. */
static void check_combined_usage(const char *base) {
    char path[4096];
    int bytes = snprintf(path, sizeof(path), "%s.combined", base);
    assert(bytes > 0 && (size_t)bytes < sizeof(path));
    Durable log;
    assert(dj_open(&log, path, "LNUSER01", NULL, NULL));
    assert(dj_snapshot(&log, 'S', MEMBER_MAX, 0, 0, "3 750 1234"));
    assert(dj_snapshot(&log, 'S', 1, 0, 0, "2 750 2314"));
    dj_close(&log);

    unsigned keep = userlog_keep;
    userlog_keep = 1;
    assert(userlog_open_file(path));
    check_all_usage(0, 5, 1);
    assert(userlog_connect(7, "RAW", 1000));
    assert(userlog_update(7, 1, 1000));
    assert(userlog_connect(2, "TELNET", 1500));
    assert(userlog_update(2, MEMBER_MAX, 1500));
    check_all_usage(2000, 7, 3);
    assert(userlog_update(7, 1, 61000));
    check_all_usage(62000, 7, 123);
    check_all_usage(500, 7, 61);
    assert(userlog_disconnect(2, 62500));
    assert(userlog_update(7, MEMBER_MAX, 63500));
    check_all_usage(64500, 8, 126);
    assert(userlog_disconnect(7, 65500));
    check_all_usage(66000, 8, 127);
    userlog_close();

    assert(userlog_open_file(path));
    check_all_usage(67000, 8, 127);
    userlog_close();
    userlog_keep = keep;
    puts("PASS: combined fractional usage, live sessions, retention and restart");
}

int main(int argc, char **argv) {
    assert(argc == 2);
    char before[8192], after[8192], table[8192];
    userlog_keep = 3;
    assert(userlog_open(argv[1]));
    assert(userlog_connect(7, "TELNET", 1000));
    assert(userlog_update(7, 1, 1000));
    for (unsigned n = 0; n < 30; n++) {
        unsigned slot = n % 3;
        uint64_t now = 2000 + n * 2000;
        assert(userlog_connect((int)slot, "RAW", now));
        assert(userlog_update((int)slot, 2, now));
        assert(userlog_disconnect((int)slot, now + 1000));
        userlog_report(2, 0, 0, 1, now + 1000, before, sizeof(before));
        assert(userlog_maintain());
        userlog_report(2, 0, 0, 1, now + 1000, after, sizeof(after));
        assert(!strcmp(before, after));
        assert(userlog_update(7, 1, now + 1000));
    }
    assert(strstr(after, "LOGINS 30 SECONDS 30"));
    assert(userlog_disconnect(7, 70000));
    assert(userlog_maintain());
    userlog_table(2, 0, 0, 70000, table, sizeof(table));
    assert(strstr(table, " 30 RAW\r\n"));
    userlog_report(1, 0, 0, 1, 70000, before, sizeof(before));
    assert(strstr(before, "LOGINS 1 SECONDS 69"));
    /* Keep a connection that spans two members and a checkpoint while compacting. */
    assert(userlog_connect(5, "TELNET", 80000));
    assert(userlog_update(5, 3, 80000));
    assert(userlog_update(5, 3, 141000));
    assert(userlog_update(5, 0, 143000));
    assert(userlog_update(5, 4, 147000));
    assert(userlog_connect(6, "RAW", 148000));
    assert(userlog_disconnect(6, 149000));
    assert(userlog_maintain());
    assert(userlog_maintain());
    check_member_switch(151000, 4, 0);
    assert(userlog_disconnect(5, 159000));
    assert(userlog_maintain());
    userlog_close();
    assert(userlog_open(argv[1]));
    userlog_report(1, 0, 0, 1, 70000, after, sizeof(after));
    assert(!strcmp(before, after));
    userlog_report(2, 0, 0, 1, 70000, after, sizeof(after));
    assert(strstr(after, "LOGINS 30 SECONDS 30"));
    check_member_switch(160000, 12, 1);
    userlog_report(3, 0, 0, 1, 160000, after, sizeof(after));
    assert(strstr(after, "LOGINS 1 SECONDS 63 "));
    userlog_report(4, 0, 0, 1, 160000, after, sizeof(after));
    assert(strstr(after, "LOGINS 1 SECONDS 12 "));
    retain_sparse_slots(argv[1]);
    userlog_close();
    check_lock_contents(argv[1]);
    check_summary_fields(argv[1]);
    check_apply_failure(argv[1]);
    check_append_order(argv[1]);
    check_late_login(argv[1]);
    check_retention_limit(argv[1]);
    check_sparse_totals(argv[1]);
    check_timed_retention(argv[1]);
    check_login_ordinals(argv[1]);
    check_session_ends(argv[1]);
    check_combined_usage(argv[1]);
    puts("PASS retained complete connections, concurrent slots, lifetime totals and restart");
    return 0;
}
