#include "userlog.h"
#include "runtime_userlog.h"
#include "app_limits.h"
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static void check_stats(uint32_t user, int all, uint64_t now, uint64_t logins, uint64_t seconds) {
    UserlogReport report;
    assert(!userlog_snapshot(user, 0, all, 1, now, &report));
    assert(!report.count && !report.next && report.user == (all ? 0 : user));
    assert(report.logins == logins && report.seconds == seconds);
    uint64_t last = userlog_last_login(user);
    if (all) {
        last = userlog_last_login(3);
        if (last < userlog_last_login(MEMBER_MAX)) {
            last = userlog_last_login(MEMBER_MAX);
        }
    }
    assert(report.last == last);
    char expected[256];
    int n = snprintf(expected, sizeof(expected),
                     "USERSTATS %u LOGINS %" PRIu64 " SECONDS %" PRIu64 " LAST %" PRIu64
                     "\r\nEND USERSTATS\r\n",
                     report.user, logins, seconds, last);
    assert(n > 0 && (size_t)n < sizeof(expected));
    char text[256];
    userlog_report(user, 0, all, 1, now, text, sizeof(text));
    assert(!strcmp(text, expected));
}

/* Count each checkpoint once and round only after adding all active sessions. */
static void check_live_stats(const char *base) {
    char path[4096];
    int n = snprintf(path, sizeof(path), "%s.stats", base);
    assert(n > 0 && (size_t)n < sizeof(path));
    assert(userlog_open(path));
    assert(userlog_connect(2, "RAW", 1000));
    assert(userlog_update(2, 3, 1000));
    assert(userlog_connect(7, "TELNET", 1750));
    assert(userlog_update(7, 3, 1750));
    assert(userlog_connect(0, "RAW", 2110));
    assert(userlog_update(0, MEMBER_MAX, 2110));
    assert(userlog_connect(1, "TELNET", 3000));
    assert(userlog_update(2, 3, 61250));
    assert(userlog_update(7, 3, 62350));
    check_stats(3, 0, 900, 2, 120);
    check_stats(3, 0, 61999, 2, 121);
    check_stats(3, 0, 62960, 2, 123);
    check_stats(MEMBER_MAX, 0, 62960, 1, 60);
    check_stats(0, 0, 62960, 0, 0);
    check_stats(3, 1, 62960, 3, 184);

    assert(userlog_update(2, MEMBER_MAX, 63500));
    check_stats(3, 0, 64000, 2, 124);
    check_stats(MEMBER_MAX, 0, 64000, 2, 62);
    check_stats(0, 1, 64000, 4, 187);
    assert(userlog_disconnect(0, 64000));
    assert(userlog_disconnect(1, 64000));
    assert(userlog_disconnect(2, 64000));
    assert(userlog_disconnect(7, 64000));
    userlog_close();
    assert(userlog_open(path));
    check_stats(3, 0, 90000, 2, 124);
    check_stats(MEMBER_MAX, 0, 90000, 2, 62);
    check_stats(0, 1, 90000, 4, 187);
    userlog_close();
}

/* Newer logins by other members must not shift a member's page ordinals. */
static void check_mixed_ordinals(const char *base) {
    char path[4096];
    int n = snprintf(path, sizeof(path), "%s.mixed", base);
    assert(n > 0 && (size_t)n < sizeof(path));
    assert(userlog_open(path));
    for (unsigned i = 0; i < 10; i++) {
        uint64_t now = 1000 + i * 5000;
        assert(userlog_connect(3, "RAW", now));
        assert(userlog_update(3, MEMBER_MAX, now));
        assert(userlog_update(3, 1, now + 1000));
        assert(userlog_disconnect(3, now + 3000));
    }
    userlog_close();
    assert(userlog_open(path));
    UserlogSessionPage page;
    assert(!userlog_session_page(MEMBER_MAX, 0, 0, 60000, &page));
    assert(page.count == 8 && page.next);
    for (unsigned i = 0; i < page.count; i++) {
        assert(page.rows[i].user == MEMBER_MAX && page.rows[i].ordinal == 10 - i);
        assert(page.rows[i].seconds == 1);
    }
    assert(!userlog_session_page(MEMBER_MAX, page.next, 0, 60000, &page));
    assert(page.count == 2 && !page.next);
    assert(page.rows[0].ordinal == 2 && page.rows[1].ordinal == 1);
    assert(!userlog_session_page(0, 0, 0, 60000, &page));
    assert(!page.count && !page.next);
    assert(!userlog_session_page(1, 0, 1, 60000, &page));
    assert(page.count == 8 && page.next);
    assert(!userlog_session_page(1, page.next, 1, 60000, &page));
    assert(page.count == 8 && page.next);
    for (unsigned i = 0; i < page.count; i++) {
        assert(page.rows[i].user == (i % 2 ? MEMBER_MAX : 1));
        assert(page.rows[i].ordinal == 6 - i / 2);
    }
    userlog_close();
}

static void render_page(int table, uint64_t now, char *out, size_t size) {
    if (table) {
        userlog_table(2, 0, 0, now, out, size);
    } else {
        userlog_report(2, 0, 0, 0, now, out, size);
    }
}

/* A complete RAW page fits in exactly its byte count plus the terminator. */
static void check_page_capacity(int table, uint64_t now, const char *expected) {
    char buffer[8192];
    const size_t required = strlen(expected) + 1;
    assert(required < sizeof(buffer));
    const char *header =
        table ? "USERTABLE LOGIN LOGOUT SECONDS COUNT TRANSPORT\r\n" : "USERLOG\r\n";
    const char *row = table ? "SESSIONROW " : "USERROW ";
    assert(!strncmp(expected, header, strlen(header)));
    const char *line = expected + strlen(header);
    for (unsigned i = 0; i < 8; i++) {
        assert(!strncmp(line, row, strlen(row)));
        const char *end = strstr(line, "\r\n");
        assert(end);
        line = end + 2;
    }
    assert(!strncmp(line, "END NEXT ", 9));
    memset(buffer, '!', sizeof(buffer));
    render_page(table, now, buffer, required);
    assert(!memcmp(buffer, expected, required) && buffer[required] == '!');
    for (size_t size = 0; size < required; size++) {
        memset(buffer, '!', required);
        render_page(table, now, buffer, size);
        assert(!size || !buffer[0]);
        for (size_t i = size; i < required; i++) {
            assert(buffer[i] == '!');
        }
    }
}

/** Compare the structured and RAW cursors, including errors after a successful page. */
static void check_reports(uint64_t now) {
    UserlogReport history;
    UserlogSessionPage sessions;
    char text[8192];
    char marker[64];
    assert(!userlog_snapshot(2, 0, 0, 0, now, &history));
    assert(history.count == 8 && history.next);
    userlog_report(2, 0, 0, 0, now, text, sizeof(text));
    check_page_capacity(0, now, text);
    snprintf(marker, sizeof(marker), "END NEXT %u\r\n", history.next);
    assert(strstr(text, marker));
    assert(!userlog_session_page(2, 0, 0, now, &sessions));
    assert(sessions.next && sessions.next != history.next);
    userlog_table(2, 0, 0, now, text, sizeof(text));
    check_page_capacity(1, now, text);
    snprintf(marker, sizeof(marker), "END NEXT %u\r\n", sessions.next);
    assert(strstr(text, marker));

    const char *error = userlog_snapshot(2, UINT32_MAX, 0, 0, now, &history);
    assert(error && !history.next && !history.count);
    userlog_report(2, UINT32_MAX, 0, 0, now, text, sizeof(text));
    assert(!strcmp(text, error));
    error = userlog_session_page(2, UINT32_MAX, 0, now, &sessions);
    assert(error && !sessions.next && !sessions.count);
    userlog_table(2, UINT32_MAX, 0, now, text, sizeof(text));
    assert(!strcmp(text, error));

    assert(!userlog_snapshot(2, 0, 0, 1, now, &history));
    assert(!history.count && !history.next && history.logins == 12);
    userlog_report(2, 0, 0, 1, now, text, sizeof(text));
    assert(strstr(text, "END USERSTATS\r\n") && !strstr(text, "END NEXT"));
}

/* After reusing a slot, all three reports must still use the requested scope. */
static void check_report_scope(uint64_t now) {
    UserlogReport report;
    UserlogSessionPage sessions;
    assert(!userlog_snapshot(5, 0, 0, 1, now, &report));
    assert(report.user == 5 && report.logins == 1 && report.seconds == 11);
    assert(!userlog_snapshot(5, 0, 1, 1, now, &report));
    assert(!report.user && report.logins == 15 && report.seconds == 115);
    assert(!userlog_snapshot(5, 0, 0, 0, now, &report));
    assert(report.count && !report.next);
    for (unsigned i = 0; i < report.count; i++) {
        assert(report.rows[i].user == 5);
    }
    assert(!userlog_session_page(5, 0, 1, now, &sessions));
    assert(sessions.count == 8 && sessions.next);
    assert(sessions.rows[0].user == 6 && sessions.rows[1].user == 6);
    assert(sessions.rows[2].user == 5 && sessions.rows[3].user == 2);
    assert(!userlog_session_page(5, sessions.next, 0, now, &sessions));
    assert(!sessions.count && !sessions.next);
}

/* A RAW response writes text only, even at the last page or on failure. */
static void check_raw_pages(BoardResult *result, uint64_t now) {
    static char expected[sizeof(result->text)];
    const ActivityLogKind views[] = {ACTIVITY_TABLE, ACTIVITY_HISTORY};
    const uint32_t cursors[] = {0, 1, UINT32_MAX};
    for (size_t i = 0; i < sizeof(views) / sizeof(views[0]); ++i) {
        for (size_t j = 0; j < sizeof(cursors) / sizeof(cursors[0]); ++j) {
            memset(result, 0, sizeof(*result));
            result->feedback.page_next = 17;
            result->service_number = 6;
            strcpy(result->service_text, "ALL");
            result->userlog_request =
                (ActivityLogRequest){.kind = views[i], .target = 5, .cursor = cursors[j]};
            if (views[i] == ACTIVITY_TABLE) {
                userlog_table(5, cursors[j], 0, now, expected, sizeof(expected));
            } else {
                userlog_report(5, cursors[j], 0, 0, now, expected, sizeof(expected));
            }
            runtime_userlog_result(result, now);
            assert(*expected && !strcmp(result->text, expected));
            assert(!result->feedback.failed && !result->feedback.page_found);
            assert(result->feedback.page_next == 17 && !result->page.kind);
        }
    }
}

/* An unrelated service label or cursor cannot broaden the authorized scope. */
static void check_runtime_reports(uint64_t now) {
    static BoardResult result;
    result.structured = 1;
    result.service_number = 6;
    result.service_next = UINT32_MAX;
    strcpy(result.service_text, "ALL");
    result.userlog_request = (ActivityLogRequest){.kind = ACTIVITY_TABLE, .target = 5};
    runtime_userlog_result(&result, now);
    assert(!result.feedback.failed && result.page.kind == OPERATION_PAGE_USERTABLE);
    assert(result.feedback.page_found && !result.feedback.page_next);
    assert(result.page.data.usertable.count == 1 && result.page.data.usertable.rows[0].user == 5);
    result.userlog_request.cursor = UINT32_MAX;
    runtime_userlog_result(&result, now);
    assert(result.feedback.failed && !strcmp(result.text, "ERR command\r\n"));
    assert(result.feedback.page_found && !result.feedback.page_next);
    assert(result.page.kind == OPERATION_PAGE_USERTABLE && result.page.data.usertable.count == 1);
    assert(result.page.data.usertable.rows[0].user == 5);

    memset(&result, 0, sizeof(result));
    result.structured = 1;
    result.userlog_request = (ActivityLogRequest){.kind = ACTIVITY_STATS, .target = 6};
    runtime_userlog_result(&result, now);
    assert(result.page.kind == OPERATION_PAGE_USERSTATS && !result.feedback.page_found);
    assert(result.page.data.userlog.user == 6 && result.page.data.userlog.logins == 2);

    memset(&result, 0, sizeof(result));
    result.structured = 1;
    result.userlog_request = (ActivityLogRequest){.kind = ACTIVITY_HISTORY, .all = 1};
    runtime_userlog_result(&result, now);
    assert(result.page.kind == OPERATION_PAGE_USERLOG && result.feedback.page_found);
    assert(result.feedback.page_next && result.feedback.page_next == result.page.data.userlog.next);

    result.userlog_request.cursor = UINT32_MAX;
    uint32_t previous = result.feedback.page_next;
    runtime_userlog_result(&result, now);
    assert(result.feedback.failed && !strcmp(result.text, "ERR command\r\n"));
    assert(result.page.kind == OPERATION_PAGE_USERLOG && result.feedback.page_next == previous);

    memset(&result, 0, sizeof(result));
    result.userlog_request = (ActivityLogRequest){.kind = ACTIVITY_STATS, .target = 5};
    runtime_userlog_result(&result, now);
    assert(!result.page.kind && !result.feedback.page_found && !result.feedback.failed);
    assert(strstr(result.text, "USERSTATS 5 LOGINS 1 SECONDS 11 "));
    result.userlog_request.cursor = UINT32_MAX;
    runtime_userlog_result(&result, now);
    assert(!result.feedback.failed && !strcmp(result.text, "ERR command\r\n"));
    check_raw_pages(&result, now);
}

/* Checkpoints consume the scan budget even though neither view displays them. */
static void check_scan_limit(void) {
    uint64_t now = 5000000;
    assert(userlog_connect(3, "RAW", now));
    assert(userlog_update(3, 7, now));
    UserlogReport history;
    UserlogSessionPage table;
    assert(!userlog_snapshot(7, 0, 0, 0, now, &history));
    assert(history.count == 1 && history.rows[0].kind == 'L');
    uint32_t login = history.rows[0].id;

    for (unsigned i = 0; i < 255; i++) {
        now += 60000;
        assert(userlog_update(3, 7, now));
    }
    assert(!userlog_snapshot(7, 0, 0, 0, now, &history));
    assert(!userlog_session_page(7, 0, 0, now, &table));
    assert(history.count == 1 && table.count == 1);
    assert(history.next == login && table.next == login);

    now += 60000;
    assert(userlog_update(3, 7, now));
    assert(!userlog_snapshot(7, 0, 0, 0, now, &history));
    assert(!userlog_session_page(7, 0, 0, now, &table));
    assert(!history.count && !table.count);
    assert(history.next == login + 1 && table.next == login + 1);
    assert(!userlog_snapshot(7, history.next, 0, 0, now, &history));
    assert(!userlog_session_page(7, table.next, 0, now, &table));
    assert(history.count == 1 && history.rows[0].id == login && !history.next);
    assert(table.count == 1 && table.rows[0].ordinal == 1 && !table.next);
    assert(table.rows[0].seconds == 256 * 60 && !table.rows[0].logout_at);
    assert(userlog_disconnect(3, now));
}

/* A final account update can coincide with transport shutdown. */
static void check_slot_reuse(const char *path) {
    assert(userlog_connect(3, "RAW", 4000000));
    assert(userlog_update(3, 5, 4001000));
    assert(userlog_update(3, 6, 4012000));
    assert(userlog_disconnect(3, 4012000));
    assert(userlog_disconnect(3, 4013000));
    assert(userlog_connect(3, "TELNET", 4014000));
    assert(userlog_update(3, 6, 4015000));
    assert(userlog_disconnect(3, 4022000));
    userlog_close();
    assert(userlog_open(path));

    UserlogSessionPage page;
    assert(!userlog_session_page(5, 0, 0, 4030000, &page));
    assert(page.count == 1 && page.rows[0].seconds == 11 && page.rows[0].logout_at);
    uint32_t first = page.rows[0].connection;
    assert(!userlog_session_page(6, 0, 0, 4030000, &page));
    assert(page.count == 2 && !page.next);
    assert(page.rows[1].connection == first && page.rows[1].seconds == 0);
    assert(page.rows[0].connection != first && page.rows[0].seconds == 7);
    assert(page.rows[0].logout_at && page.rows[1].logout_at);
    assert(!strcmp(page.rows[0].transport, "TELNET") && !strcmp(page.rows[1].transport, "RAW"));
}

/* Runtime uses the actual slot, while replay reconstructs the same history
 * in journal order. Keep one login open across reuse of the lowest slot. */
static void check_interleaved_slots(const char *base) {
    char path[4096];
    int n = snprintf(path, sizeof(path), "%s.slots", base);
    assert(n > 0 && (size_t)n < sizeof(path));
    int high = CONNECTION_MAX - 1;
    assert(userlog_open(path));
    assert(userlog_connect(high, "TELNET", 1000));
    assert(userlog_update(high, 3, 1000));
    assert(!userlog_connect(high, "RAW", 1500));
    assert(userlog_connect(0, "RAW", 2000));
    assert(userlog_update(0, 3, 2000));
    assert(userlog_disconnect(0, 7000));
    assert(userlog_connect(0, "RAW", 8000));
    assert(userlog_update(0, 4, 9000));
    assert(userlog_update(high, 3, 61000));
    assert(userlog_disconnect(0, 63000));
    check_stats(3, 0, 64000, 2, 68);
    check_stats(4, 0, 64000, 1, 54);
    userlog_close();

    assert(userlog_open(path));
    check_stats(3, 0, 90000, 2, 65);
    UserlogSessionPage page;
    assert(!userlog_session_page(3, 0, 0, 90000, &page));
    assert(page.count == 2 && !page.next);
    assert(page.rows[0].connection == 3 && page.rows[0].seconds == 5);
    assert(page.rows[1].connection == 1 && page.rows[1].seconds == 60);
    assert(!strcmp(page.rows[0].transport, "RAW") && !strcmp(page.rows[1].transport, "TELNET"));
    assert(!userlog_session_page(4, 0, 0, 90000, &page));
    assert(page.count == 1 && page.rows[0].connection == 6 && page.rows[0].seconds == 54);
    userlog_close();
}

/* A busy second connection can fill the entire window of a personal
 * request. Its events consume the budget but cannot fill the first page. */
static void check_personal_window(const char *base) {
    char path[4096];
    int bytes = snprintf(path, sizeof(path), "%s.window", base);
    assert(bytes > 0 && (size_t)bytes < sizeof(path));
    assert(userlog_open(path));
    assert(userlog_connect(1, "TELNET", 1000));
    assert(userlog_update(1, 41, 1000));
    assert(userlog_connect(2, "RAW", 2000));
    for (unsigned i = 0; i < 128; i++) {
        assert(userlog_update(2, 42 + i % 2, 2000 + i * 1000));
    }

    UserlogReport history;
    UserlogSessionPage table;
    assert(!userlog_snapshot(41, 0, 0, 0, 130000, &history));
    assert(!userlog_session_page(41, 0, 0, 130000, &table));
    assert(!history.count && history.next == 3);
    assert(!table.count && table.next == 3);
    assert(!userlog_snapshot(41, history.next, 0, 0, 130000, &history));
    assert(!userlog_session_page(41, table.next, 0, 130000, &table));
    assert(history.count == 1 && !history.next && history.rows[0].user == 41);
    assert(table.count == 1 && !table.next && table.rows[0].seconds == 129);

    assert(!userlog_snapshot(0, 0, 0, 0, 130000, &history));
    assert(history.count == 1 && history.rows[0].kind == 'C' && history.next == 3);
    assert(!userlog_session_page(0, 0, 0, 130000, &table));
    assert(!table.count && table.next == 3);
    assert(!userlog_session_page(41, 0, 1, 130000, &table));
    assert(table.count == 8 && table.next == 244);
    assert(table.rows[0].user == 43 && table.rows[7].user == 42);
    assert(!userlog_session_page(41, table.next, 1, 130000, &table));
    assert(table.count == 8 && table.rows[0].ordinal == 60);
    assert(userlog_disconnect(2, 130000));
    assert(userlog_disconnect(1, 130000));
    userlog_close();
}

int main(int argc, char **argv) {
    assert(argc == 2);
    check_live_stats(argv[1]);
    check_interleaved_slots(argv[1]);
    check_mixed_ordinals(argv[1]);
    check_personal_window(argv[1]);
    char text[8192];
    assert(userlog_open(argv[1]));
    assert(userlog_connect(7, "TELNET", 1000));
    assert(userlog_update(7, 2, 2000));
    assert(userlog_update(7, 2, 67000));
    userlog_report(2, 0, 0, 1, 69000, text, sizeof(text));
    assert(strstr(text, "LOGINS 1 SECONDS 67"));
    userlog_close(); /* Simulate process death after its 65-second checkpoint. */
    assert(userlog_open(argv[1]));
    userlog_report(2, 0, 0, 1, 900000, text, sizeof(text));
    assert(strstr(text, "LOGINS 1 SECONDS 65"));
    userlog_report(2, 0, 0, 0, 900000, text, sizeof(text));
    assert(strstr(text, " X "));
    assert(userlog_connect(3, "RAW", 1000000));
    assert(userlog_update(3, 2, 1000000));
    assert(userlog_connect(12, "TELNET", 1001000));
    assert(userlog_update(12, 2, 1001000));
    assert(userlog_update(3, 0, 1010000));
    assert(userlog_disconnect(3, 1012000));
    assert(userlog_disconnect(12, 1014000));
    userlog_report(2, 0, 0, 1, 2000000, text, sizeof(text));
    assert(strstr(text, "LOGINS 3 SECONDS 88"));
    userlog_close();
    assert(userlog_open(argv[1]));
    userlog_report(2, 0, 0, 1, 3000000, text, sizeof(text));
    assert(strstr(text, "LOGINS 3 SECONDS 88"));
    /* Ordinals on the next page include earlier logins, even after a restart. */
    for (int i = 0; i < 9; i++) {
        assert(userlog_connect(3, "RAW", 3000000));
        assert(userlog_update(3, 2, 3000000));
        assert(userlog_disconnect(3, 3001000));
    }
    check_reports(3002000);
    UserlogSessionPage page;
    assert(!userlog_session_page(2, 0, 0, 3002000, &page));
    assert(page.count == 8 && page.next);
    assert(page.rows[0].ordinal == 12 && page.rows[7].ordinal == 5);
    assert(!userlog_session_page(2, page.next, 0, 3002000, &page));
    assert(page.count == 4 && !page.next);
    assert(page.rows[0].ordinal == 4 && page.rows[3].ordinal == 1);
    assert(page.rows[3].seconds == 65 && !strcmp(page.rows[3].transport, "TELNET"));
    assert(userlog_session_page(2, UINT32_MAX, 0, 3002000, &page));
    assert(!page.count && !page.next);
    check_slot_reuse(argv[1]);
    check_report_scope(4030000);
    check_runtime_reports(4030000);
    check_scan_limit();
    userlog_close();
    puts(
        "PASS: monotonic duration, checkpointed crash recovery, concurrent sessions and logout exclusion");
    return 0;
}
