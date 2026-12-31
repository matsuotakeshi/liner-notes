#include "traversal_core.h"
#include "mmm_scan_cursor.h"
#include "traversal_protocol.h"
#include "store_limits.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void navigation(void) {
    const uint32_t ids[] = {0, 1, 2, 50, 10000, CONTENT_ID_MAX - 1, CONTENT_ID_MAX};
    const uint32_t steps[] = {1, 2, 49, 10000, CONTENT_ID_MAX, CONTENT_ID_MAX + 1};
    for (unsigned i = 0; i < sizeof(ids) / sizeof(*ids); i++) {
        for (int dir = 0; dir < 2; dir++) {
            uint32_t id = ids[i];
            ReaderPosition p = reader_move(READER_REPEAT, id, dir, 1);
            assert(p.cursor == id && p.descending == dir);
            p = reader_move(READER_PREVIOUS, id, dir, 1);
            assert(p.descending == !dir);
            assert(p.cursor == (dir ? (id < CONTENT_ID_MAX ? id + 1 : 0) : (id > 1 ? id - 1 : 0)));
            for (unsigned j = 0; j < sizeof(steps) / sizeof(*steps); j++) {
                uint32_t step = steps[j];
                p = reader_move(READER_FORWARD, id, dir, step);
                uint64_t sum = (uint64_t)id + step;
                assert(!p.descending && p.cursor == (sum <= CONTENT_ID_MAX ? (uint32_t)sum : 0));
                p = reader_move(READER_BACKWARD, id, dir, step);
                assert(p.descending && p.cursor == (id > step ? id - step : 0));
            }
        }
    }
    ReaderState a = {1, 1, 0}, b = a;
    reader_stop(&a, 1);
    assert(!a.active && !a.automatic && a.cancel_pending);
    assert(reader_cancel_completion(&a, 1));
    assert(!a.cancel_pending);
    assert(!reader_cancel_completion(&a, 1));
    assert(b.active && b.automatic);
    reader_stop(&a, 1);
    assert(!reader_cancel_completion(&a, 0) && !a.cancel_pending);
    reader_complete(&a, 1, 123, 0);
    assert(a.active);
    reader_complete(&a, 0, 0, 0);
    assert(a.active);
    reader_complete(&a, 0, 0, 1);
    assert(!a.active);
    reader_complete(&a, 1, 0, 0);
    assert(!a.active);
}

typedef struct {
    const char *selector;
    unsigned kind;
    int scope;
    const char *key;
} CheckCase;

static void checkpoint_window(const CheckCase *test, uint64_t since, uint64_t until) {
    CheckTraversal c = {0};
    CheckCommit commit;
    unsigned kind = check_traversal_select(&c, test->selector, 42);
    assert(kind == test->kind && c.board == 42 && !strcmp(c.key, test->key));
    assert(c.scope == test->scope);
    check_traversal_begin(&c, kind, since, until);
    assert(c.cursor == (kind == 0 ? 1u : 0u) && c.since == since && c.until == until);
    memset(&commit, 0xff, sizeof(commit));
    assert(!check_traversal_commit(&c, &commit));
    assert(!commit.kind && !commit.until && !commit.key[0]);
    c.pending = 1;
    check_traversal_response(&c, "item\r\nEND NEXT 17\r\n");
    assert(!c.pending && c.cursor == 17 && !c.finished);
    check_traversal_response(&c, "ERR storage\r\n");
    assert(!c.finished);
    check_traversal_response(&c, "END NEXT 0\r\n");
    assert(c.finished);
    assert(check_traversal_commit(&c, &commit));
    assert(commit.kind == kind && commit.until == until && !strcmp(commit.key, test->key));
    for (unsigned mask = 0; mask < 64; mask++) {
        c.automatic = !!(mask & 1);
        c.finished = !!(mask & 2);
        assert(check_traversal_auto_ready(&c, mask & 4, mask & 8, mask & 16, mask & 32) ==
               (mask == 35));
    }
    c.finished = 1;
    c.automatic = 1;
    c.committing = 1;
    check_traversal_committed(&c, 0);
    assert(c.active && c.finished && !c.automatic && !c.committing);
    assert(c.since == since && c.until == until);
    assert(!check_traversal_auto_ready(&c, 0, 0, 0, 1));
    CheckCommit retry;
    assert(check_traversal_commit(&c, &retry));
    assert(retry.kind == kind && retry.until == until && !strcmp(retry.key, test->key));
    c.committing = 1;
    check_traversal_committed(&c, 1);
    assert(!c.active && !c.committing && !check_traversal_commit(&c, &commit));
    c.automatic = 1;
    check_traversal_begin(&c, kind, 300, 400);
    c.pending = 1;
    check_traversal_reset(&c);
    assert(!c.active && !c.pending && !c.finished && !c.since && !c.until && !c.cursor &&
           c.automatic);
}

static void checkpoint_commit_and_retry(void) {
    const CheckCase cases[] = {
        {"ARTICLES", 0, 1, ""},
        {"ARTICLES ALL", 0, 1, ""},
        {"ARTICLES HERE", 0, 0, "42:0"},
        {"ARTICLES SUBTREE", 0, 2, "42:2"},
        {"MAIL", 1, 1, ""},
        {"FILES", 2, 1, ""},
        {"FILES tools/日本語", 2, 1, "tools/日本語"},
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        checkpoint_window(&cases[i], 100, 200);
        checkpoint_window(&cases[i], UINT64_C(4294967297), UINT64_C(4294967496));
    }
}

static void checkpoint_isolation_and_parsing(void) {
    CheckTraversal a = {0}, b = {0};
    assert(check_traversal_select(&a, "ARTICLES HERE", 1) == 0);
    assert(check_traversal_select(&b, "ARTICLES SUBTREE", 2) == 0);
    check_traversal_begin(&a, 0, 10, 20);
    check_traversal_begin(&b, 0, 30, 40);
    check_traversal_page(&a, 1, 0);
    assert(!b.finished && b.until == 40 && !strcmp(b.key, "2:2"));
    const char *bad[] = {"articles", "ARTICLES OTHER", "FILES a|b", "FILES a\nb", "FILES a\177b"};
    for (unsigned i = 0; i < sizeof(bad) / sizeof(*bad); i++) {
        assert(check_traversal_select(&a, bad[i], 1) == 3);
    }
    char path[56] = "FILES ";
    memset(path + 6, 'x', 48);
    path[54] = 0;
    assert(check_traversal_select(&a, path, 1) == 2 && strlen(a.key) == 48);
    assert(check_traversal_select(&a, "FILES ", 1) == 2 && !*a.key);
    for (unsigned byte = 1; byte <= 255; byte++) {
        path[53] = (char)byte;
        unsigned expected = byte < 32 || byte == 127 || byte == '|' ? 3 : 2;
        assert(check_traversal_select(&a, path, 1) == expected);
        assert(expected == 3 ? !*a.key : !strcmp(a.key, path + 6));
    }
    path[53] = 'x';
    path[54] = 'x';
    path[55] = 0;
    assert(check_traversal_select(&a, path, 1) == 3);
    /* Trusted response decoder preserves the existing marker grammar. */
    check_traversal_response(&a, "prefix END NEXT 7 extra");
    assert(a.cursor == 7 && !a.finished);
    check_traversal_response(&a, "END NEXT invalid");
    assert(a.finished && !a.cursor);
    check_traversal_response(&a, "END NEXT 2147483647");
    assert(a.cursor == 2147483647u && !a.finished);
}

static void checkpoints(void) {
    checkpoint_commit_and_retry();
    checkpoint_isolation_and_parsing();
}
static void ordered_scans(void) {
    MmmScanCursor scan;
    mmm_scan_begin(&scan, NULL);
    assert(!scan.custom && !mmm_scan_current(&scan));
    assert(mmm_scan_select(&scan, 0).target == MMM_TARGET_DEFAULT);
    assert(mmm_scan_select(&scan, 1).target == MMM_TARGET_DEFAULT);
    assert(!mmm_scan_advance(&scan) && !mmm_scan_retry(&scan, 0, 0));
    assert(mmm_scan_continuation(&scan, 28) == 28 && !scan.at);
    MmmScanList list = {.custom = 1};
    mmm_scan_begin(&scan, &list);
    assert(scan.custom && !mmm_scan_current(&scan));
    assert(mmm_scan_select(&scan, 0).target == MMM_TARGET_EMPTY);
    assert(!mmm_scan_continuation(&scan, 0) && !scan.at);
    list.count = MMM_SCAN_MAX + 1;
    mmm_scan_begin(&scan, &list);
    assert(scan.custom && !mmm_scan_current(&scan) && !mmm_scan_has_next(&scan));
    assert(mmm_scan_select(&scan, 1).target == MMM_TARGET_EMPTY);

    list.custom = 0;
    mmm_scan_begin(&scan, &list);
    assert(mmm_scan_select(&scan, 0).target == MMM_TARGET_EMPTY);
    list.custom = 1;
    list.count = MMM_SCAN_MAX;
    for (unsigned i = 0; i < list.count; i++) {
        list.rows[i].board = MMM_SCAN_MAX - i;
        list.rows[i].mode = (MmmScanMode)(i % 3);
    }
    mmm_scan_begin(&scan, &list);
    memset(&list, 0, sizeof(list));
    for (unsigned i = 0; i < MMM_SCAN_MAX; i++) {
        const MmmScanEntry *entry = mmm_scan_current(&scan);
        assert(entry && entry->board == MMM_SCAN_MAX - i && entry->mode == (MmmScanMode)(i % 3));
        assert(!scan.had_match && !scan.fallback);
        MmmScanSelection page = mmm_scan_select(&scan, 0);
        assert(page.board == entry->board && scan.at == i);
        assert(page.target == (entry->mode == MMM_SCAN_INDEX ? MMM_TARGET_INDEX : MMM_TARGET_NEWS));
        assert(mmm_scan_select(&scan, 1).target == MMM_TARGET_NEWS);
        assert(mmm_scan_retry(&scan, 0, CONTENT_ID_MAX) && !scan.fallback && scan.at == i);
        if (entry->mode == MMM_SCAN_FALLBACK) {
            assert(mmm_scan_retry(&scan, 0, 0) && scan.fallback && scan.at == i);
            assert(mmm_scan_select(&scan, 0).target == MMM_TARGET_INDEX);
            assert(mmm_scan_select(&scan, 1).target == MMM_TARGET_NEWS);
        }
        assert(!mmm_scan_retry(&scan, 1, 22) && scan.had_match);
        assert(mmm_scan_continuation(&scan, 22) == 22 && scan.at == i);
        int more = i + 1 < MMM_SCAN_MAX;
        assert(mmm_scan_has_next(&scan) == more);
        assert(mmm_scan_continuation(&scan, 0) == (uint32_t)more);
    }
    assert(!mmm_scan_current(&scan) && !mmm_scan_advance(&scan));
    assert(mmm_scan_select(&scan, 0).target == MMM_TARGET_EMPTY);
    assert(mmm_scan_select(&scan, 1).target == MMM_TARGET_EMPTY);
    assert(!mmm_scan_continuation(&scan, 0) && scan.at == MMM_SCAN_MAX);
}

static void empty_scan_pages(void) {
    MmmScanCursor scan;
    MmmScanList list = {.custom = 1,
                        .count = 3,
                        .rows = {{.board = 9, .mode = MMM_SCAN_FALLBACK},
                                 {.board = 4, .mode = MMM_SCAN_FALLBACK},
                                 {.board = 7, .mode = MMM_SCAN_NEW}}};
    mmm_scan_begin(&scan, &list);

    /* A prior match suppresses the index even if the last page is empty. */
    assert(!mmm_scan_retry(&scan, 1, 82));
    assert(mmm_scan_continuation(&scan, 82) == 82 && scan.had_match);
    assert(mmm_scan_retry(&scan, 0, 0));
    assert(scan.at == 1 && !scan.had_match && !scan.fallback);

    /* An empty index is tried once. Its continuation stays on that index. */
    assert(mmm_scan_retry(&scan, 0, 0));
    assert(scan.at == 1 && scan.fallback);
    assert(mmm_scan_retry(&scan, 0, 17));
    assert(mmm_scan_select(&scan, 0).target == MMM_TARGET_INDEX);
    assert(mmm_scan_retry(&scan, 0, 0));
    assert(scan.at == 2 && !scan.fallback && !scan.had_match);
    assert(!mmm_scan_retry(&scan, 0, 0));
    assert(!mmm_scan_advance(&scan));
    assert(mmm_scan_select(&scan, 0).board == 7);
    assert(!mmm_scan_continuation(&scan, 0) && !mmm_scan_current(&scan));

    /* A displayed index page keeps its mode until the final page. */
    mmm_scan_begin(&scan, &list);
    assert(mmm_scan_retry(&scan, 0, 0));
    assert(!mmm_scan_retry(&scan, 1, 5));
    assert(mmm_scan_continuation(&scan, 5) == 5 && scan.fallback);
    assert(mmm_scan_select(&scan, 0).target == MMM_TARGET_INDEX);
}

static void copy_board_ids(void) {
    MmmScanList list = {.count = 2};
    list.rows[0].board = 19;
    list.rows[1].board = 3;
    uint32_t boards[MMM_SCAN_MAX] = {42};
    unsigned count = 1;
    assert(mmm_scan_copy_ids(boards, count, &list, &count));
    assert(count == 3 && boards[0] == 42 && boards[1] == 19 && boards[2] == 3);
    assert(!mmm_scan_copy_ids(boards, MMM_SCAN_MAX - 1, &list, &count));
    assert(count == 3 && !boards[MMM_SCAN_MAX - 1]);
    list.count = MMM_SCAN_MAX + 1;
    assert(!mmm_scan_copy_ids(boards, 0, &list, &count));
    assert(count == 3 && boards[0] == 42);
    list.count = 0;
    assert(!mmm_scan_copy_ids(boards, MMM_SCAN_MAX + 1, &list, &count));
    assert(count == 3);
    assert(mmm_scan_copy_ids(boards, MMM_SCAN_MAX, &list, &count) && count == MMM_SCAN_MAX);
    assert(mmm_scan_copy_ids(boards, 0, &list, &count) && !count);
}

int main(void) {
    copy_board_ids();
    ordered_scans();
    empty_scan_pages();
    navigation();
    checkpoints();
    puts(
        "PASS: reader ID bounds/direction/cancel, checkpoint scopes/windows/retry, auto barriers, independent sessions and legacy markers");
    return 0;
}
