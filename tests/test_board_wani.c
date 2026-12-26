/* Query the real WANI worker with changing board access and fixed page contents. */
#include "board_request.h"
#include "board_subscriptions.h"
#include "board_traversal.h"
#include "catalog.h"
#include "catalog_core.h"
#include "members.h"
#include "moderation.h"
#include "wani_core.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static BoardRequest request;
static BoardResult result;
static ArticleOutcome error;
static unsigned entered;
static uint32_t last_board = 7, failing_board;

static void check_actor(const ArticleActor *actor) {
    assert(actor->user == 1 && actor->epoch == 7 && actor->board_grants == request.board_grants);
}

void board_post_result(ArticleOutcome outcome, BoardResult *r) {
    assert(outcome != ARTICLE_OK && error == ARTICLE_OK);
    error = outcome;
    r->feedback.failed = 1;
}

int catalog_exists(uint32_t id) {
    return id && id != 2 && id <= last_board;
}

uint32_t catalog_parent(uint32_t id) {
    return id == 3 ? 5 : 0;
}

ArticleOutcome article_enter_board(const ArticleActor *actor, uint32_t id, ArticleBoardEntry *out) {
    check_actor(actor);
    assert(catalog_exists(id));
    entered++;
    if (id == 1) {
        return ARTICLE_BOARD_DENIED;
    }
    if (id == failing_board) {
        return ARTICLE_REVOKED;
    }
    *out = (ArticleBoardEntry){.id = id, .menu = id == 5, .password_board = id == 6 ? 6 : 0};
    const char *names[] = {"", "", "", "Alpha", "Alpine", "Menu", "Password", "Al"};
    strcpy(out->title, id < 8 ? names[id] : "More");
    return ARTICLE_OK;
}

ArticleOutcome article_browse_board(const ArticleActor *actor, uint32_t board, uint32_t start,
                                    int descending, ArticlePage *out) {
    check_actor(actor);
    assert(board == 3 && start == 12 && descending);
    *out = (ArticlePage){.next = 13};
    return ARTICLE_OK;
}

ArticleOutcome article_news_filtered(const ArticleActor *actor, uint32_t board, ArticleScope scope,
                                     uint32_t start, uint64_t since, uint64_t until, int unread,
                                     ArticlePage *out) {
    check_actor(actor);
    assert(board == 3 && start == 12 && scope == ARTICLE_HERE && since == 50 && until == 70 &&
           unread);
    *out = (ArticlePage){.next = 14};
    return ARTICLE_OK;
}

ArticleOutcome article_browse_notes(const ArticleActor *actor, uint32_t board, uint32_t root,
                                    uint32_t start, int descending, int unread, const char *query,
                                    ArticlePage *out) {
    check_actor(actor);
    assert(board == 3 && start == 12 && descending);
    if (root) {
        assert(root == 9 && unread && query && !strcmp(query, "Key"));
    } else {
        assert(!unread && !query);
    }
    *out = (ArticlePage){.next = root ? 16 : 15};
    return ARTICLE_OK;
}

ArticleOutcome article_notes_window(const ArticleActor *actor, uint32_t board, uint32_t start,
                                    uint64_t since, uint64_t until, ArticleNotesPage *out) {
    check_actor(actor);
    assert(board == 3 && start == 12 && since == 50 && until == 70);
    *out = (ArticleNotesPage){.count = 2,
                              .next = 17,
                              .rows = {{.summary.id = 12, .created = 51, .author = "First"},
                                       {.summary.id = 16, .created = 65, .author = "Second"}}};
    return failing_board ? ARTICLE_STORAGE : ARTICLE_OK;
}

static void run(int action, const char *title, ArticleOutcome expected) {
    memset(&result, 0, sizeof(result));
    result.structured = 1;
    request.action = action;
    strcpy(request.title, title);
    entered = 0;
    error = ARTICLE_OK;
    board_wani_execute(&request, &result);
    assert(error == expected && result.feedback.failed == (expected != ARTICLE_OK));
    if (expected != ARTICLE_OK) {
        assert(!result.service_number && !result.page.kind);
    }
}

static void resolve_boards(void) {
    run(WANI_RESOLVE, "Al", ARTICLE_LOGIN_REQUIRED);
    assert(!entered);
    request.user = 1;
    request.user_epoch = 7;
    run(WANI_RESOLVE, "aL", ARTICLE_OK);
    assert(result.service_number == 7);
    run(WANI_RESOLVE, "Alp", ARTICLE_OK);
    assert(result.service_number == 3);
    run(WANI_RESOLVE, "A", ARTICLE_BOARD_DENIED);
    request.number = 5;
    run(WANI_RESOLVE, "Al", ARTICLE_OK);
    assert(result.service_number == 3);
    request.number = 0;
    failing_board = 4;
    run(WANI_RESOLVE, "Alpha", ARTICLE_OK);
    assert(result.service_number == 3 && entered == 2);
    run(WANI_RESOLVE, "Al", ARTICLE_REVOKED);
    assert(entered == 3);
    puts("PASS: WANI login, parent scope, exact match, first prefix and revocation order");
}

static void scan_boards(void) {
    run(WANI_SCAN_TARGETS, "", ARTICLE_REVOKED);
    failing_board = 0;
    run(WANI_SCAN_TARGETS, "aL?h*, #5 #6 #7", ARTICLE_OK);
    assert(result.page.kind == OPERATION_PAGE_MMM_SCANLIST);
    const MmmScanList *list = &result.page.data.mmm_scanlist;
    assert(list->count == 2 && list->rows[0].board == 3 && list->rows[1].board == 7);
    assert(!strcmp(list->rows[0].title, "Alpha"));
    last_board = MMM_SCAN_MAX + 4;
    run(WANI_SCAN_TARGETS, "", ARTICLE_OK);
    assert(list->count == MMM_SCAN_MAX && list->rows[2].board == 7);
    last_board++;
    run(WANI_SCAN_TARGETS, "", ARTICLE_INVALID_QUERY);
    puts("PASS: WANI scan exclusions, pattern and numeric targets, capacity and no partial list");
}

static void browse_pages(void) {
    request.board = 3;
    request.number = 9;
    request.cursor = 12;
    request.descending = 1;
    request.since = 50;
    request.until = 70;
    const ArticlePage *page = &result.page.data.articles;
    run(WANI_BROWSE, "", ARTICLE_OK);
    assert(result.page.kind == OPERATION_PAGE_ARTICLES && page->next == 13);
    request.scope = 1;
    run(WANI_BROWSE, "", ARTICLE_OK);
    assert(page->next == 15);
    request.notes_unread = 1;
    run(WANI_BROWSE, "", ARTICLE_OK);
    assert(page->next == 17 && page->count == 2);
    assert(page->rows[0].id == 12 && page->rows[0].created == 51 &&
           !strcmp(page->rows[0].author, "First"));
    assert(page->rows[1].id == 16 && page->rows[1].created == 65 &&
           !strcmp(page->rows[1].author, "Second"));
    failing_board = 3;
    run(WANI_BROWSE, "", ARTICLE_STORAGE);
    failing_board = 0;
    request.scope = 2;
    run(WANI_BROWSE, "Key", ARTICLE_OK);
    assert(page->next == 16);
    request.scope = 3;
    run(WANI_BROWSE, "", ARTICLE_OK);
    assert(page->next == 14 && !entered);
    puts("PASS: WANI board, news, notes, unread window metadata and failed page suppression");
}

int main(void) {
    resolve_boards();
    scan_boards();
    browse_pages();
    return 0;
}

/* Queries must never call subscription, account or mutation operations. */
int board_wani_view_get(uint32_t board, uint32_t *mode) {
    (void)board;
    (void)mode;
    abort();
}

int board_wani_view_save(uint32_t board, int mode) {
    (void)board;
    (void)mode;
    abort();
}

int board_subscription_save(BoardSubscriptionProfile profile, uint32_t user, uint32_t board,
                            int subscribe) {
    (void)profile;
    (void)user;
    (void)board;
    (void)subscribe;
    abort();
}

int board_subscription_list(BoardSubscriptionProfile profile, const ArticleActor *actor,
                            BoardResult *result) {
    (void)profile;
    (void)actor;
    (void)result;
    abort();
}

MemberOutcome member_core_check_begin(const MemberActor *actor, MemberCheckKind kind,
                                      const char *scope, MemberCheckWindow *out) {
    (void)actor;
    (void)kind;
    (void)scope;
    (void)out;
    abort();
}

MemberOutcome member_core_check_commit(const MemberActor *actor, MemberCheckKind kind,
                                       const char *scope, uint64_t until) {
    (void)actor;
    (void)kind;
    (void)scope;
    (void)until;
    abort();
}

MemberOutcome member_core_sequencer_set(const MemberActor *actor, MemberCheckKind kind,
                                        uint64_t stamp) {
    (void)actor;
    (void)kind;
    (void)stamp;
    abort();
}

CatalogOutcome catalog_core_admin(const CatalogActor *actor) {
    (void)actor;
    abort();
}

CatalogOutcome catalog_core_manage(const CatalogActor *actor, uint32_t board) {
    (void)actor;
    (void)board;
    abort();
}

int members_pending(uint32_t user) {
    (void)user;
    abort();
}

int moderation_suspended(uint32_t user) {
    (void)user;
    abort();
}

uint32_t moderation_epoch(uint32_t user) {
    (void)user;
    abort();
}

ArticleOutcome article_wani_change(const ArticleActor *actor, uint32_t board, uint32_t id,
                                   int confirmed, const char *title) {
    (void)actor;
    (void)board;
    (void)id;
    (void)confirmed;
    (void)title;
    abort();
}

int board_member_failed(MemberOutcome outcome, BoardResult *result) {
    (void)outcome;
    (void)result;
    abort();
}
