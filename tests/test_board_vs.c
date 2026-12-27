/* Exercise the worker with a fixed clock, mutable access and real SQLite settings. */
#include "board_request.h"
#include "board_traversal.h"
#include "catalog.h"
#include "member_settings_repository.h"
#include "vs_core.h"
#include "board_feature_fixture.inc"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static BoardRequest request;
static BoardResult result;
static unsigned enters;
static int revoked;
static int deny_reset;
static uint32_t unavailable;
static uint32_t fail_settings_at;

MemberOutcome member_core_check_begin(const MemberActor *actor, MemberCheckKind kind,
                                      const char *scope, MemberCheckWindow *out) {
    assert(actor->user == 1 && actor->epoch == 7 && kind == MEMBER_CHECK_VS && !*scope);
    if (revoked) {
        return MEMBER_CORE_REVOKED;
    }
    out->until = 200;
    return member_settings_repository_check_get(actor->user, kind, scope, &out->since)
               ? MEMBER_CORE_OK
               : MEMBER_CORE_SETTINGS_STORAGE;
}

MemberOutcome member_core_sequencer_set(const MemberActor *actor, MemberCheckKind kind,
                                        uint64_t stamp) {
    assert(actor->user == 1 && actor->epoch == 7 && kind == MEMBER_CHECK_VS);
    if (deny_reset) {
        return MEMBER_CORE_REVOKED;
    }
    return member_settings_repository_sequencer_set(actor->user, kind, stamp)
               ? MEMBER_CORE_OK
               : MEMBER_CORE_SETTINGS_STORAGE;
}

int board_member_failed(MemberOutcome outcome, BoardResult *r) {
    if (outcome == MEMBER_CORE_OK) {
        return 0;
    }
    assert(outcome == MEMBER_CORE_REVOKED);
    r->revoked = 1;
    r->feedback.failed = 1;
    return 1;
}

void board_post_result(ArticleOutcome outcome, BoardResult *r) {
    assert(outcome == (unavailable ? ARTICLE_STORAGE : ARTICLE_BOARD_DENIED));
    r->feedback.failed = 1;
}

int catalog_exists(uint32_t id) {
    return id >= 1 && id <= 70;
}

int catalog_under(uint32_t id, uint32_t parent) {
    return parent == 3 && id <= 6;
}

ArticleOutcome article_enter_board(const ArticleActor *actor, uint32_t board,
                                   ArticleBoardEntry *out) {
    assert(actor->user == 1 && actor->epoch == 7 && actor->board_grants == request.board_grants);
    enters++;
    if (board == fail_settings_at) {
        feature_fail();
    }
    if (board == unavailable) {
        return ARTICLE_STORAGE;
    }
    if (board == 2) {
        return ARTICLE_BOARD_DENIED;
    }
    *out =
        (ArticleBoardEntry){.id = board, .menu = board == 5, .password_board = board == 4 ? 4 : 0};
    snprintf(out->title, sizeof(out->title), "Board %u", board);
    return ARTICLE_OK;
}

/* Page selection is independent of member checkpoints. */
ArticleOutcome article_browse_board(const ArticleActor *actor, uint32_t board, uint32_t start,
                                    int descending, ArticlePage *out) {
    assert(actor->user == 1 && board == 3 && !start && !descending);
    *out = (ArticlePage){.next = 11};
    return ARTICLE_OK;
}
ArticleOutcome article_news_filtered(const ArticleActor *actor, uint32_t board, ArticleScope scope,
                                     uint32_t start, uint64_t since, uint64_t until, int unread,
                                     ArticlePage *out) {
    assert(scope == ARTICLE_HERE && !since && until == 99 && !unread);
    ArticleOutcome status = article_browse_board(actor, board, start, 0, out);
    out->next = 12;
    return status;
}
ArticleOutcome article_vs_thread(const ArticleActor *actor, uint32_t board, uint32_t root,
                                 uint32_t cursor, int descending, uint64_t since, uint64_t until,
                                 ArticlePage *out) {
    assert(root == 8 && !since && until == 99);
    ArticleOutcome status = article_browse_board(actor, board, cursor, descending, out);
    out->next = 13;
    return status;
}
ArticleOutcome article_browse_notes(const ArticleActor *actor, uint32_t board, uint32_t root,
                                    uint32_t start, int descending, int unread, const char *query,
                                    ArticlePage *out) {
    assert(!root && !unread && !query);
    ArticleOutcome status = article_browse_board(actor, board, start, descending, out);
    out->next = 14;
    return status;
}

static int run(VsCoreAction action, uint32_t number, int scope, uint64_t stamp) {
    memset(&result, 0, sizeof(result));
    result.structured = 1;
    enters = 0;
    request.action = action;
    request.number = number;
    request.scope = scope;
    request.until = stamp;
    board_vs_execute(&request, &result);
    assert(result.service_action == (int)action);
    assert(!sqlite3_next_stmt(features_db, NULL));
    return !result.feedback.failed;
}

static void expect_position(uint32_t board, uint64_t since) {
    assert(run(VS_WINDOW, board, 0, 0));
    assert(result.since == since && result.until == 200);
}

static void page_and_target_checks(void) {
    request.board = 3;
    assert(run(VS_PAGE, 0, 0, 0) && result.page.data.articles.next == 11);
    assert(run(VS_PAGE, 0, 0, 99) && result.page.data.articles.next == 12);
    assert(run(VS_PAGE, 8, 0, 99) && result.page.data.articles.next == 13);
    assert(run(VS_PAGE, 8, 1, 99) && result.page.data.articles.next == 14);
    assert(run(VS_MASK_SET, 6, 1, 0));
    assert(run(VS_TARGETS, 0, 0, 0));
    const MmmScanList *list = &result.page.data.mmm_scanlist;
    assert(list->count == 64 && result.service_next == 69);
    assert(list->rows[0].board == 1 && list->rows[1].board == 3 && list->rows[2].board == 7);
    request.cursor = result.service_next;
    assert(run(VS_TARGETS, 0, 0, 0) && list->count == 2 && list->rows[0].board == 69);
    request.cursor = 0;
    assert(run(VS_TARGETS, 3, 1, 0) && list->count == 3 && list->rows[2].board == 6);
    puts("PASS: VS page priority, target visibility, mask and first unreturned cursor");
}

static void pointer_checks(void) {
    assert(run(VS_MODE_SET, 1, 0, 0));
    assert(run(VS_POINTER, 0, 0, 100));
    expect_position(3, 100);
    assert(run(VS_COMMIT, 3, 0, 80));
    expect_position(3, 100);
    assert(run(VS_POINTER, 3, 0, 0));
    expect_position(3, 0);
    assert(run(VS_COMMIT, 3, 0, 175));
    assert(run(VS_COMMIT, 3, 0, 160));
    assert(!run(VS_COMMIT, 3, 0, 201));
    assert(!run(VS_COMMIT, 0, 0, 90));
    assert(!run(VS_POINTER, 2, 0, 100));
    assert(!run(VS_POINTER, 4, 0, 100));
    revoked = 1;
    assert(!run(VS_POINTER, 3, 1, 95) && result.revoked && !enters);
    revoked = 0;
    expect_position(3, 175);
    puts("PASS: VS explicit zero, monotonic completion, future stamp and stale actor rejection");
}

static void rollback_checks(void) {
    assert(feature_exec("CREATE TEMP TRIGGER reject_marker BEFORE INSERT ON news_scoped "
                        "WHEN NEW.scope='position:6' BEGIN SELECT RAISE(ABORT,'marker'); END"));
    assert(feature_exec("BEGIN"));
    assert(member_settings_repository_check_save(1, MEMBER_CHECK_ARTICLES, "3:0", 50));
    assert(!run(VS_POINTER, 3, 1, 70) && !sqlite3_get_autocommit(features_db));
    expect_position(1, 100);
    expect_position(3, 175);
    expect_position(6, 100);
    uint64_t stamp;
    assert(member_settings_repository_check_get(1, MEMBER_CHECK_VS, "6:0", &stamp) && !stamp);
    assert(feature_exec("COMMIT;DROP TRIGGER reject_marker"));
    assert(run(VS_POINTER, 3, 1, 70));
    expect_position(1, 70);
    expect_position(3, 70);
    expect_position(6, 70);
    expect_position(7, 100);
    assert(member_settings_repository_check_get(1, MEMBER_CHECK_VS, "2:0", &stamp) && !stamp);
    assert(member_settings_repository_check_get(1, MEMBER_CHECK_VS, "4:0", &stamp) && !stamp);
    assert(member_settings_repository_check_save(2, MEMBER_CHECK_VS, "3:0", 55));
    deny_reset = 1;
    assert(!run(VS_POINTER, 0, 0, 5));
    expect_position(6, 70);
    deny_reset = 0;
    assert(run(VS_POINTER, 0, 0, 5));
    expect_position(6, 5);
    assert(run(VS_MODE_GET, 0, 0, 0) && result.service_number == 1);
    assert(member_settings_repository_check_get(2, MEMBER_CHECK_VS, "3:0", &stamp) && stamp == 55);
    assert(member_settings_repository_check_get(1, MEMBER_CHECK_VS, "mask:6", &stamp) &&
           stamp == 1);
    assert(member_settings_repository_check_get(1, MEMBER_CHECK_ARTICLES, "3:0", &stamp) &&
           stamp == 50);
    assert(sqlite3_get_autocommit(features_db));
    puts(
        "PASS: VS subtree marker failure and refused global reset roll back without changing other settings");
}

static void subtree_recheck(void) {
    assert(run(VS_POINTER, 3, 1, 110));
    assert(run(VS_POINTER, 5, 0, 130));
    assert(feature_exec("BEGIN"));
    assert(run(VS_POINTER, 7, 0, 90));
    /* The last child fails after earlier rows have already been written. */
    unavailable = 6;
    assert(!run(VS_POINTER, 3, 1, 0));
    unavailable = 0;
    assert(!sqlite3_get_autocommit(features_db));
    expect_position(1, 110);
    expect_position(3, 110);
    expect_position(5, 130);
    expect_position(6, 110);
    expect_position(7, 90);
    assert(run(VS_POINTER, 3, 1, 0));
    assert(feature_exec("COMMIT"));
    expect_position(1, 0);
    expect_position(3, 0);
    expect_position(5, 0);
    expect_position(6, 0);
    expect_position(7, 90);
    puts("PASS: VS late subtree access failure, outer transaction and explicit zero retry");
}

static void reader_checks(void) {
    /* Board 69 is the first eligible board beyond a full page. */
    assert(run(VS_MASK_SET, 69, 1, 0));
    assert(run(VS_TARGETS, 0, 0, 0) && result.service_next == 70);
    assert(feature_exec("UPDATE news_scoped SET stamp=-1 WHERE scope='mask:69'"));
    assert(!run(VS_TARGETS, 0, 0, 0) && enters == 69);
    assert(!result.page.kind && !result.service_next);
    assert(run(VS_MASK_SET, 69, 0, 0));
    assert(run(VS_TARGETS, 0, 0, 0) && result.service_next == 69);

    unavailable = 7;
    assert(!run(VS_TARGETS, 0, 0, 0) && enters == 7 && !result.page.kind);
    unavailable = 0;
    assert(run(VS_POINTER, 3, 0, 79));
    assert(feature_exec("UPDATE news_scoped SET stamp='bad' WHERE scope='position:3'"));
    assert(!run(VS_WINDOW, 3, 0, 0) && !result.since && !result.until);
    assert(!run(VS_COMMIT, 3, 0, 100));
    assert(feature_exec("UPDATE news_scoped SET stamp=1 WHERE scope='position:3'"));
    expect_position(3, 79);

    /* A connection failure during authorization must stop subsequent lookups. */
    fail_settings_at = 6;
    assert(!run(VS_TARGETS, 0, 1, 0) && enters == 6 && !result.page.kind);
    assert(!feature_ready());
    puts("PASS: VS page boundary, invalid position marker and mid-scan storage failure");
}

int main(void) {
    assert(sqlite3_open(":memory:", &features_db) == SQLITE_OK);
    assert(feature_exec(
        "CREATE TABLE news(user INTEGER,kind INTEGER,stamp INTEGER NOT NULL,PRIMARY KEY(user,kind));"
        "CREATE TABLE news_scoped(user INTEGER,kind INTEGER,scope TEXT,stamp INTEGER NOT NULL,PRIMARY KEY(user,kind,scope));"));
    request.op = BOARD_VS;
    request.user = 1;
    request.user_epoch = 7;
    page_and_target_checks();
    pointer_checks();
    rollback_checks();
    subtree_recheck();
    reader_checks();
    assert(sqlite3_close(features_db) == SQLITE_OK);
    return 0;
}
