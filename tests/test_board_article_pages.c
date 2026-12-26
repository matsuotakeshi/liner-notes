/* Authorized pages are inputs. Formatting must not fetch membership or body data. */
#include "board_article_pages.h"
#include "mmm_notes.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static BoardRequest request;
static BoardResult result;

/* board_request.c also supports posting. Listings never consult a signature. */
ArticleOutcome mmm_signature_get(const ArticleActor *actor, MmmSignature *out) {
    (void)actor;
    (void)out;
    abort();
}

static void reset_result(int structured) {
    memset(&result, 0, sizeof(result));
    result.structured = structured;
}

static void check_cursor(uint32_t next) {
    assert(result.feedback.page_found && result.feedback.page_next == next);
    assert(!result.feedback.failed && !result.feedback.seen && !result.feedback.article_access);
}

static void check_article_view(void) {
    ArticleView view = {.id = 12,
                        .parent = 9,
                        .root = 7,
                        .board = 3,
                        .created = 400,
                        .body_size = 6,
                        .state = ARTICLE_VISIBLE,
                        .title = "sample"};
    reset_result(0);
    board_reply_article_header(&result.content, &view);
    assert(result.content.kind == 1 && result.content.id == 12 && result.content.parent == 9);
    assert(result.content.root == 7 && result.content.board == 3 && result.content.at == 400);
    assert(result.content.size == 6 && !strcmp(result.content.title, "sample"));
    assert(!result.content.author[0] && !result.text[0] && !result.draft_body[0]);

    reset_result(0);
    strcpy(result.draft_body, "text\r\n");
    board_reply_article_body(&result, &view);
    assert(
        !result.content.kind &&
        !strcmp(result.text,
                "ARTICLE 12 PARENT 9 AUTHOR guest\r\nTITLE sample\r\nBODY 6\r\ntext\r\nEND\r\n"));

    reset_result(1);
    view.inspected_hidden = 1;
    strcpy(view.author, "writer");
    strcpy(result.draft_body, "text\r\n");
    board_reply_article_body(&result, &view);
    assert(result.content.id == 12 && !strcmp(result.content.author, "writer"));
    assert(!strcmp(
        result.text,
        "ARTICLE 12 PARENT 9 AUTHOR writer HIDDEN 1\r\nTITLE sample\r\nBODY 6\r\ntext\r\nEND\r\n"));

    reset_result(1);
    view = (ArticleView){.id = 12, .parent = 9, .board = 3, .state = ARTICLE_CONCEALED};
    board_reply_article_body(&result, &view);
    assert(result.content.state == ARTICLE_CONCEALED && !result.content.size);
    assert(!strcmp(result.text, "HIDDEN 12 PARENT 9\r\n"));
    reset_result(1);
    view.state = ARTICLE_WITHDRAWN;
    board_reply_article_body(&result, &view);
    assert(result.content.state == ARTICLE_WITHDRAWN && !result.content.title[0]);
    assert(!strcmp(result.text, "WITHDRAWN 12 PARENT 9\r\n"));
}

static void check_search(void) {
    ArticlePage page = {.next = 257};
    strcpy(request.title, "sample");
    reset_result(0);
    board_reply_articles(&result, &page, &request, BOARD_PAGE_SEARCH);
    assert(result.page.kind == OPERATION_PAGE_NONE);
    assert(!strcmp(result.text, "SEARCH sample\r\nEND NEXT 257\r\n"));
    check_cursor(257);

    page.count = 1;
    page.rows[0] = (ArticleSummary){.id = 31, .parent = 4, .board = 7, .title = "100% match"};
    request.scope = ARTICLE_SUBTREE;
    strcpy(request.username, "*");
    reset_result(1);
    board_reply_articles(&result, &page, &request, BOARD_PAGE_FIND);
    assert(result.page.kind == OPERATION_PAGE_ARTICLES);
    assert(!strcmp(result.text, "FIND SUBTREE * sample\r\n31 7 4 100% match\r\nEND NEXT 257\r\n"));
    page.rows[0].id = 0;
    assert(result.page.data.articles.rows[0].id == 31);
    assert(result.page.data.articles.next == 257);
    check_cursor(257);
}

static void check_board_depth(void) {
    ArticleBoardsPage boards = {.count = 2, .next = 12};
    boards.rows[0] = (ArticleBoardRow){.id = 9, .parent = 8, .depth = 13, .title = "locked"};
    boards.rows[1] = (ArticleBoardRow){.id = 11, .writable = 1, .unread_known = 1, .title = "free"};
    reset_result(1);
    board_reply_boards(&result, &boards, 0);
    assert(!strcmp(result.text,
                   "BOARDS\r\n"
                   "                        #9 parent=8 depth=13 write=no unread=- locked\r\n"
                   "#11 parent=0 depth=0 write=yes unread=0 free\r\nEND NEXT 12\r\n"));
    assert(result.page.kind == OPERATION_PAGE_BOARDS);
    assert(result.page.data.boards.rows[0].depth == 13);
    assert(!result.page.data.boards.rows[0].unread_known);
    assert(result.page.data.boards.rows[1].unread_known);
    check_cursor(12);

    for (int structured = 0; structured <= 1; structured++) {
        reset_result(structured);
        board_reply_boards(&result, &boards, 1);
        assert(!strcmp(result.text,
                       "BOARDS\r\n"
                       "#9 parent=0 depth=0 write=no unread=- locked\r\n"
                       "#11 parent=0 depth=0 write=yes unread=0 free\r\nEND NEXT 12\r\n"));
        assert(boards.rows[0].parent == 8 && boards.rows[0].depth == 13);
        if (structured) {
            const ArticleBoardsPage *flat = &result.page.data.boards;
            assert(result.page.kind == OPERATION_PAGE_BOARDS && flat->count == 2);
            assert(flat->rows[0].id == 9 && !flat->rows[0].parent && !flat->rows[0].depth);
            assert(!flat->rows[0].unread_known && flat->rows[1].writable && flat->next == 12);
        } else {
            assert(result.page.kind == OPERATION_PAGE_NONE);
        }
        check_cursor(12);
    }
}

static void check_thread(void) {
    ArticleSummary summary = {.id = 44, .parent = 33, .title = "reply"};
    ArticleTreePage tree = {.root = 1, .count = 1, .next = 45};
    tree.rows[0] = (ArticleTreeRow){.summary = summary, .depth = 22};
    reset_result(1);
    board_reply_tree(&result, &tree);
    assert(!strcmp(
        result.text,
        "TREE 1\r\n                        #44 parent=33 depth=22 reply\r\nEND NEXT 45\r\n"));
    assert(result.page.kind == OPERATION_PAGE_TREE);
    assert(result.page.data.tree.rows[0].depth == 22);
    check_cursor(45);

    ArticleUnreadPage unread = {.count = 1, .first = 44, .total = 1};
    unread.rows[0] = (ArticleUnreadRow){.summary = summary, .root = 1};
    reset_result(1);
    board_reply_unread(&result, &unread);
    assert(!strcmp(result.text, "UNREAD 1\r\n#44 root=1 reply\r\nEND NEXT 0\r\n"));
    assert(result.page.kind == OPERATION_PAGE_UNREAD && result.page.data.unread.first == 44);
    check_cursor(0);
}

static void check_notes(void) {
    ArticleNotesPage notes = {.count = 1, .total = 1};
    notes.rows[0].summary.id = 9;
    strcpy(notes.rows[0].summary.title, "topic");
    notes.rows[0].latest = 9;
    reset_result(0);
    board_reply_notes(&result, &notes, 0);
    assert(!strcmp(
        result.text,
        "NOTES 1\r\n#9 replies=0 latest=9 updated=unknown unread=- topic\r\nEND NEXT 0\r\n"));
    check_cursor(0);
    notes.unread_known = 1;
    notes.rows[0].unread = 1;
    reset_result(1);
    board_reply_notes(&result, &notes, 1);
    assert(result.page.kind == OPERATION_PAGE_NOTES && result.page.data.notes.unread_known);
    assert(!strcmp(
        result.text,
        "NOTES UNREAD 1\r\n#9 replies=0 latest=9 updated=unknown unread=1 topic\r\nEND NEXT 0\r\n"));
    check_cursor(0);
}

static void check_audit(void) {
    ArticleAuditPage audit = {.count = 1, .start = 5, .article = 44, .actor = 12, .next = 7};
    audit.rows[0] = (ArticleAuditRow){.sequence = 6,
                                      .actor = 12,
                                      .target = 44,
                                      .board = 5,
                                      .action = ARTICLE_AUDIT_RESTORE,
                                      .actor_name = "moderator"};
    reset_result(1);
    board_reply_article_audit(&result, &audit);
    assert(result.page.kind == OPERATION_PAGE_ARTICLE_AUDIT);
    assert(!strcmp(result.text, "AUDIT 5 ARTICLE 44 ACTORID 12\r\n"
                                "EVENT 6 unknown 12 moderator RESTORE 44 5\r\nEND NEXT 7\r\n"));
    check_cursor(7);
}

int main(void) {
    check_article_view();
    check_search();
    check_board_depth();
    check_thread();
    check_notes();
    check_audit();
    puts("PASS: article page replies preserve cursors, depth, unread availability and audit scope");
    return 0;
}
