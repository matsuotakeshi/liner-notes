#define _POSIX_C_SOURCE 200809L
#include "board_article.h"
#include "board_request.h"
#include "article_core.h"
#include "article_repository.h"
#include "board_policy.h"
#include "catalog.h"
#include "content_limits.h"
#include "date_filter.h"
#include "runtime_limits.h"
#include <openssl/crypto.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

/* The grants belong to this job. Core rechecks the actor and the target board. */
static ArticleActor article_actor(const BoardRequest *q) {
    return (ArticleActor){.user = q->user, .epoch = q->user_epoch, .board_grants = q->board_grants};
}

/* Membership alone never authorizes a read. The worker owns the snapshot. */
static int article_on_board(uint32_t id, uint32_t board) {
    ArticleMetadata item;
    return article_repository_find(id, &item) && item.board == board;
}

static void display_article_page(const BoardRequest *q, BoardResult *r, int search) {
    ArticleActor actor = article_actor(q);
    ArticlePage page;
    ArticleOutcome result = search ? article_search(&actor, q->board, q->cursor, q->title, &page)
                                   : article_list(&actor, q->board, q->number, &page);
    if (result != ARTICLE_OK) {
        switch (result) {
        case ARTICLE_INVALID_QUERY:
            board_fail(r, "ERR search query\r\n");
            break;
        case ARTICLE_INVALID_CURSOR:
            board_fail(r, "ERR search cursor\r\n");
            break;
        case ARTICLE_REVOKED:
        case ARTICLE_BOARD_DENIED:
        case ARTICLE_MEMBER_STORAGE:
        case ARTICLE_MODERATION_STORAGE:
        case ARTICLE_POLICY_STORAGE:
        case ARTICLE_EXTRAS_STORAGE:
            board_post_result(result, r);
            break;
        default:
            board_fail(r, "ERR article storage\r\n");
            break;
        }
        return;
    }
    OPERATION_PAGE(r, ARTICLES, articles, page);
    size_t pos = search ? (size_t)snprintf(r->text, sizeof(r->text), "SEARCH %s\r\n", q->title)
                        : (size_t)snprintf(r->text, sizeof(r->text), "LIST %u\r\n", page.total);
    for (unsigned i = 0; i < page.count; i++) {
        const ArticleSummary *row = &page.rows[i];
        pos += (size_t)snprintf(r->text + pos, sizeof(r->text) - pos, "%u %u %s\r\n", row->id,
                                row->parent, row->title);
    }
    board_end_listing(r, pos, page.next);
}

static void display_article_tree(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = article_actor(q);
    ArticleTreePage page;
    ArticleOutcome result = article_tree(&actor, q->board, q->number, q->cursor, &page);
    if (result != ARTICLE_OK) {
        switch (result) {
        case ARTICLE_NOT_FOUND:
            board_fail(r, "ERR no article\r\n");
            break;
        case ARTICLE_INVALID_CURSOR:
            board_fail(r, "ERR tree cursor\r\n");
            break;
        case ARTICLE_REVOKED:
        case ARTICLE_BOARD_DENIED:
        case ARTICLE_MEMBER_STORAGE:
        case ARTICLE_MODERATION_STORAGE:
        case ARTICLE_POLICY_STORAGE:
        case ARTICLE_EXTRAS_STORAGE:
            board_post_result(result, r);
            break;
        default:
            board_fail(r, "ERR article storage\r\n");
            break;
        }
        return;
    }
    OPERATION_PAGE(r, TREE, tree, page);
    size_t pos = (size_t)snprintf(r->text, sizeof(r->text), "TREE %u\r\n", page.root);
    for (unsigned i = 0; i < page.count; i++) {
        const ArticleTreeRow *row = &page.rows[i];
        unsigned indent = row->depth > 12 ? 24 : row->depth * 2;
        pos += (size_t)snprintf(
            r->text + pos, sizeof(r->text) - pos, "%*s#%u parent=%u depth=%u %.80s\r\n",
            (int)indent, "", row->summary.id, row->summary.parent, row->depth, row->summary.title);
    }
    board_end_listing(r, pos, page.next);
}

static void display_article_notes(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = article_actor(q);
    ArticleNotesPage page;
    ArticleOutcome result = article_notes(&actor, q->board, q->number, q->notes_unread, &page);
    if (result != ARTICLE_OK) {
        switch (result) {
        case ARTICLE_READ_STATE_STORAGE:
            board_fail(r, "ERR read-state storage\r\n");
            break;
        case ARTICLE_LOGIN_REQUIRED:
        case ARTICLE_REVOKED:
        case ARTICLE_BOARD_DENIED:
        case ARTICLE_MEMBER_STORAGE:
        case ARTICLE_MODERATION_STORAGE:
        case ARTICLE_POLICY_STORAGE:
        case ARTICLE_EXTRAS_STORAGE:
            board_post_result(result, r);
            break;
        default:
            board_fail(r, "ERR storage unavailable\r\n");
            break;
        }
        return;
    }
    OPERATION_PAGE(r, NOTES, notes, page);
    size_t pos =
        (size_t)snprintf(r->text, sizeof(r->text),
                         q->notes_unread ? "NOTES UNREAD %u\r\n" : "NOTES %u\r\n", page.total);
    for (unsigned i = 0; i < page.count; i++) {
        const ArticleNoteRow *row = &page.rows[i];
        char date[32] = "unknown", unread_text[16];
        time_t t = (time_t)row->updated;
        struct tm *tm = row->updated ? localtime(&t) : NULL;
        if (tm) {
            strftime(date, sizeof(date), date_pattern(), tm);
        }
        if (page.unread_known) {
            snprintf(unread_text, sizeof(unread_text), "%u", row->unread);
        } else {
            strcpy(unread_text, "-");
        }
        pos += (size_t)snprintf(r->text + pos, sizeof(r->text) - pos,
                                "#%u replies=%u latest=%u updated=%s unread=%s %.80s\r\n",
                                row->summary.id, row->replies, row->latest, date, unread_text,
                                row->summary.title);
    }
    board_end_listing(r, pos, page.next);
}

static void display_article(const BoardRequest *q, uint32_t id, BoardResult *r, int inspect) {
    ArticleActor actor = article_actor(q);
    ArticleView view;
    /* Reuse an existing worker-owned buffer; do not add a full-body allocation.
     * Consume the structured result now and clear scratch before queue delivery. */
    ArticleOutcome result =
        article_read(&actor, id, inspect, &view, r->draft_body, sizeof(r->draft_body));
    if (result != ARTICLE_OK) {
        r->selected = 0;
        switch (result) {
        case ARTICLE_NOT_FOUND:
            board_fail(r, "ERR no article\r\n");
            break;
        case ARTICLE_REVOKED:
        case ARTICLE_ADMIN_REQUIRED:
        case ARTICLE_MEMBER_STORAGE:
        case ARTICLE_MODERATION_STORAGE:
        case ARTICLE_POLICY_STORAGE:
        case ARTICLE_EXTRAS_STORAGE:
            board_post_result(result, r);
            break;
        default:
            board_fail(r, "ERR article storage\r\n");
            break;
        }
    } else {
        r->selected = view.id;
        if (view.state == ARTICLE_VISIBLE) {
            r->feedback.article_access = 'R';
            r->feedback.article_access_id = view.id;
        }
        if (q->structured) {
            r->content.kind = 1;
            r->content.state = view.state;
            r->content.id = view.id;
            r->content.parent = view.parent;
            r->content.board = view.board;
            r->content.size = view.body_size;
            r->content.root = view.root;
            r->content.at = view.created;
            snprintf(r->content.author, sizeof(r->content.author), "%s", view.author);
            snprintf(r->content.title, sizeof(r->content.title), "%s", view.title);
        }
        if (view.state == ARTICLE_WITHDRAWN) {
            snprintf(r->text, sizeof(r->text), "WITHDRAWN %u PARENT %u\r\n", view.id, view.parent);
        } else if (view.state == ARTICLE_CONCEALED) {
            snprintf(r->text, sizeof(r->text), "HIDDEN %u PARENT %u\r\n", view.id, view.parent);
        } else {
            snprintf(r->text, sizeof(r->text),
                     "ARTICLE %u PARENT %u AUTHOR %.32s%s\r\nTITLE %.80s\r\nBODY %zu\r\n%sEND\r\n",
                     view.id, view.parent, *view.author ? view.author : "guest",
                     view.inspected_hidden ? " HIDDEN 1" : "", view.title, view.body_size,
                     r->draft_body);
        }
    }
    if (!q->structured || result != ARTICLE_OK) {
        OPENSSL_cleanse(r->draft_body, sizeof(r->draft_body));
    }
}

static void article_read_state(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = article_actor(q);
    ArticleUnreadPage page;
    int mark = q->op == 's' || q->op == 'u';
    ArticleOutcome result = mark ? article_mark_seen(&actor, q->board, q->number, q->op == 's')
                                 : article_unread(&actor, q->board, q->number, q->cursor, &page);
    if (result != ARTICLE_OK) {
        switch (result) {
        case ARTICLE_NOT_FOUND:
            board_fail(r, "ERR no article\r\n");
            break;
        case ARTICLE_READ_STATE_STORAGE:
            board_fail(r, "ERR read-state storage\r\n");
            break;
        case ARTICLE_LOGIN_REQUIRED:
        case ARTICLE_REVOKED:
        case ARTICLE_BOARD_DENIED:
        case ARTICLE_HIDDEN:
        case ARTICLE_MEMBER_STORAGE:
        case ARTICLE_MODERATION_STORAGE:
        case ARTICLE_POLICY_STORAGE:
        case ARTICLE_EXTRAS_STORAGE:
            board_post_result(result, r);
            break;
        default:
            board_fail(r, "ERR article storage\r\n");
            break;
        }
        return;
    }
    if (mark) {
        r->feedback.seen = q->op == 's';
        snprintf(r->text, sizeof(r->text), "%s %u\r\n", q->op == 's' ? "SEEN" : "UNSEEN",
                 q->number);
    } else if (q->op == 'n') {
        if (page.first) {
            display_article(q, page.first, r, 0);
        } else {
            strcpy(r->text, "NO UNREAD\r\n");
        }
    } else {
        OPERATION_PAGE(r, UNREAD, unread, page);
        size_t pos = (size_t)snprintf(r->text, sizeof(r->text), "UNREAD %u\r\n", page.total);
        for (unsigned i = 0; i < page.count; i++) {
            const ArticleUnreadRow *row = &page.rows[i];
            pos += (size_t)snprintf(r->text + pos, sizeof(r->text) - pos, "#%u root=%u %.80s\r\n",
                                    row->summary.id, row->root, row->summary.title);
        }
        board_end_listing(r, pos, page.next);
    }
}

/* Keep the legacy error vocabulary for WITHDRAW and RETITLE. */
static const char *article_change_error(ArticleOutcome result) {
    switch (result) {
    case ARTICLE_OK:
    case ARTICLE_CONFIRM:
        return NULL;
    case ARTICLE_LOGIN_REQUIRED:
        return "ERR login required\r\n";
    case ARTICLE_REVOKED:
        return "ERR session revoked\r\n";
    case ARTICLE_MEMBER_STORAGE:
        return "ERR member storage unavailable\r\n";
    case ARTICLE_MODERATION_STORAGE:
        return "ERR moderation storage unavailable\r\n";
    case ARTICLE_POLICY_STORAGE:
        return "ERR board policy storage\r\n";
    case ARTICLE_EXTRAS_STORAGE:
        return "ERR extras storage\r\n";
    case ARTICLE_NOT_FOUND:
        return "ERR no article\r\n";
    case ARTICLE_OWNER_REQUIRED:
        return "ERR article owner\r\n";
    case ARTICLE_IMPORTED:
        return "ERR imported article; use HIDE for local moderation\r\n";
    case ARTICLE_LINK_STORAGE:
        return "ERR link storage; restart inspection required\r\n";
    case ARTICLE_HIDDEN:
        return "ERR article hidden\r\n";
    case ARTICLE_POSTING_DENIED:
        return "ERR posting denied\r\n";
    case ARTICLE_INVALID_TITLE:
        return "ERR title 1..80 bytes, no controls\r\n";
    case ARTICLE_STORAGE:
    case ARTICLE_BUFFER_TOO_SMALL:
    case ARTICLE_INVALID_READ:
    case ARTICLE_LEGACY_BOARDS:
    case ARTICLE_LEGACY_MEMBERS:
    case ARTICLE_BODY_LIMIT:
    case ARTICLE_FULL:
    case ARTICLE_INVALID_DRAFT:
    case ARTICLE_LEGACY_BODY:
    case ARTICLE_POST_UNAVAILABLE:
    case ARTICLE_POST_UNCERTAIN:
    case ARTICLE_DRAFT_CONFLICT:
        return "ERR article storage\r\n";
    case ARTICLE_ADMIN_REQUIRED:
        return "ERR admin required\r\n";
    case ARTICLE_WITHDRAWN_TARGET:
        return "ERR article withdrawn\r\n";
    case ARTICLE_MODERATION_WRITE:
        return "ERR moderation storage uncertain\r\n";
    case ARTICLE_BOARD_DENIED:
        return "ERR board unavailable\r\n";
    case ARTICLE_INVALID_QUERY:
        return "ERR search query\r\n";
    case ARTICLE_INVALID_CURSOR:
        return "ERR search cursor\r\n";
    case ARTICLE_READ_STATE_STORAGE:
        return "ERR read-state storage\r\n";
    case ARTICLE_MANAGEMENT_INVALID:
        return "ERR command\r\n";
    case ARTICLE_CATALOG_STORAGE:
        return "ERR catalog storage\r\n";
    case ARTICLE_SETTINGS_STORAGE:
        return "ERR settings storage\r\n";
    }
    return NULL;
}

static void change_article(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = article_actor(q);
    ArticleOutcome result = q->action == EXTRA_WITHDRAW
                                ? article_withdraw(&actor, q->board, q->number, q->cursor == 1)
                                : article_retitle(&actor, q->board, q->number, q->title);
    if (result == ARTICLE_OK) {
        snprintf(r->text, sizeof(r->text),
                 q->action == EXTRA_WITHDRAW ? "WITHDRAW SAVED %u\r\n" : "RETITLED %u\r\n",
                 q->number);
    } else if (result == ARTICLE_CONFIRM) {
        snprintf(r->text, sizeof(r->text), "WITHDRAW CONFIRM %u\r\n", q->number);
    } else {
        const char *error = article_change_error(result);
        if (result == ARTICLE_REVOKED) {
            r->revoked = 1;
        }
        if (error) {
            board_fail(r, error);
        }
    }
}

static void article_query_error(BoardResult *r, ArticleOutcome result, const char *syntax) {
    switch (result) {
    case ARTICLE_INVALID_QUERY:
    case ARTICLE_INVALID_CURSOR:
        board_fail(r, syntax);
        break;
    case ARTICLE_REVOKED:
    case ARTICLE_BOARD_DENIED:
    case ARTICLE_MEMBER_STORAGE:
    case ARTICLE_MODERATION_STORAGE:
    case ARTICLE_POLICY_STORAGE:
    case ARTICLE_EXTRAS_STORAGE:
        board_post_result(result, r);
        break;
    default:
        board_fail(r, "ERR article storage\r\n");
        break;
    }
}

static void finish_article_query(const BoardRequest *q, BoardResult *r, const ArticlePage *page) {
    OPERATION_PAGE(r, ARTICLES, articles, *page);
    const char *scope = q->scope == ARTICLE_SUBTREE ? "SUBTREE" : q->scope ? "ALL" : "HERE";
    size_t pos;
    if (q->action == EXTRA_NEWS) {
        pos = (size_t)snprintf(r->text, sizeof(r->text), "NEWS %s %s\r\n", scope, q->title);
    } else {
        pos = (size_t)snprintf(r->text, sizeof(r->text), "FIND %s %s %s\r\n", scope, q->username,
                               q->title);
    }
    for (unsigned i = 0; i < page->count; i++) {
        const ArticleSummary *row = &page->rows[i];
        pos += (size_t)snprintf(r->text + pos, sizeof(r->text) - pos, "%u %u %u %s\r\n", row->id,
                                row->board, row->parent, row->title);
    }
    board_end_listing(r, pos, page->next);
}

static void list_article_news(const BoardRequest *q, BoardResult *r) {
    uint64_t since;
    if (!board_request_since(q, &since) || q->cursor > CONTENT_ID_MAX + 1 ||
        (q->scope < 0 || q->scope > 2)) {
        board_fail(r, "ERR extended syntax\r\n");
        return;
    }
    ArticleActor actor = article_actor(q);
    ArticlePage page;
    ArticleOutcome result =
        article_news(&actor, q->board, (ArticleScope)q->scope, q->cursor, since, q->until, &page);
    if (result != ARTICLE_OK) {
        article_query_error(r, result, "ERR extended syntax\r\n");
        return;
    }
    finish_article_query(q, r, &page);
}

static void find_articles(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = article_actor(q);
    ArticleFilter filter = {q->board, (ArticleScope)q->scope, q->username, q->title};
    ArticlePage page;
    ArticleScan scan;
    ArticleOutcome result = q->action == EXTRA_SCAN
                                ? article_scan(&actor, &filter, q->cursor, q->descending, &scan)
                                : article_find(&actor, &filter, q->cursor, &page);
    if (result != ARTICLE_OK) {
        article_query_error(r, result, "ERR find syntax\r\n");
        return;
    }
    if (q->action == EXTRA_SCAN) {
        r->sequence = 1;
        if (scan.article.id) {
            display_article(q, scan.article.id, r, 0);
            r->board = scan.article.board;
            r->direct = 1;
            r->sequence_next = scan.next;
            return;
        }
        strcpy(r->text, "SCAN END\r\n");
        return;
    }
    finish_article_query(q, r, &page);
}

static void read_direct_article(const BoardRequest *q, BoardResult *r) {
    ArticleMetadata item;
    if (!article_repository_find(q->number, &item) || (q->scope && item.board != q->board) ||
        (q->scope == 2 && item.root != q->cursor) || !catalog_read(item.board, q->user)) {
        board_fail(r, "ERR no article\r\n");
        return;
    }
    display_article(q, q->number, r, 0);
    r->board = item.board;
    r->direct = 1;
}

static void show_board_info(const BoardRequest *q, BoardResult *r) {
    uint32_t b = q->number ? q->number : q->board;
    ArticleActor actor = article_actor(q);
    ArticleBoardInfo info;
    char information[BOARD_INFO_MAX + 1];
    ArticleOutcome result = article_board_info(&actor, b, &info, information, sizeof(information));
    if (result != ARTICLE_OK) {
        board_post_result(result, r);
        return;
    }
    snprintf(r->text, sizeof(r->text), "INFO %u %s\r\nDESCRIPTION %s\r\n%sEND INFO\r\n", info.id,
             info.title, info.description, information);
}

int board_article_extra(const BoardRequest *q, BoardResult *r) {
    switch (q->action) {
    case EXTRA_WITHDRAW:
    case EXTRA_RETITLE:
        change_article(q, r);
        return 1;
    case EXTRA_FIND:
    case EXTRA_SCAN:
        find_articles(q, r);
        return 1;
    case EXTRA_DIRECT:
        read_direct_article(q, r);
        return 1;
    case EXTRA_BOARD_INFO:
        show_board_info(q, r);
        return 1;
    case EXTRA_NEWS:
        list_article_news(q, r);
        return 1;
    default:
        return 0;
    }
}

static void list_article_audit(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = article_actor(q);
    ArticleAuditPage page;
    ArticleOutcome result = article_audit(&actor, q->board, q->number, q->audit_article,
                                          q->audit_actor, q->title, &page);
    if (result != ARTICLE_OK) {
        if (result == ARTICLE_INVALID_QUERY) {
            board_fail(r, "ERR audit filter\r\n");
        } else if (result == ARTICLE_INVALID_CURSOR) {
            board_fail(r, "ERR audit cursor\r\n");
        } else if (result == ARTICLE_ADMIN_REQUIRED) {
            board_fail(r, "ERR admin required\r\n");
        } else {
            board_post_result(result, r);
        }
        return;
    }
    OPERATION_PAGE(r, ARTICLE_AUDIT, article_audit, page);
    size_t pos =
        (size_t)(page.article || page.actor
                     ? snprintf(r->text, sizeof(r->text), "AUDIT %u ARTICLE %u ACTORID %u\r\n",
                                page.start, page.article, page.actor)
                     : snprintf(r->text, sizeof(r->text), "AUDIT %u\r\n", page.start));
    for (unsigned i = 0; i < page.count; i++) {
        const ArticleAuditRow *row = &page.rows[i];
        char date[32] = "unknown";
        time_t stamp = (time_t)row->time;
        struct tm *tm = row->time ? localtime(&stamp) : NULL;
        if (tm) {
            strftime(date, sizeof(date), date_pattern(), tm);
        }
        const char *actions[] = {"HIDE",   "RESTORE",   "WITHDRAW", "RETITLE",
                                 "AUTHOR", "CHAT_KICK", "SUSPEND",  "RESUME"};
        pos += (size_t)snprintf(r->text + pos, sizeof(r->text) - pos,
                                "EVENT %u %s %u %s %s %u %u\r\n", row->sequence, date, row->actor,
                                row->actor_name, actions[row->action], row->target, row->board);
    }
    board_end_listing(r, pos, page.next);
}

static void board_list_error(ArticleOutcome result, BoardResult *r) {
    switch (result) {
    case ARTICLE_READ_STATE_STORAGE:
        board_fail(r, "ERR read-state storage\r\n");
        break;
    case ARTICLE_LOGIN_REQUIRED:
    case ARTICLE_REVOKED:
    case ARTICLE_BOARD_DENIED:
    case ARTICLE_MEMBER_STORAGE:
    case ARTICLE_MODERATION_STORAGE:
    case ARTICLE_POLICY_STORAGE:
    case ARTICLE_EXTRAS_STORAGE:
        board_post_result(result, r);
        break;
    default:
        board_fail(r, "ERR article storage\r\n");
        break;
    }
}

static void list_boards(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = article_actor(q);
    ArticleBoardsPage page;
    ArticleBoardRow next;
    ArticleOutcome result = q->op == 'J'
                                ? article_next_board(&actor, q->board, &next)
                                : article_boards(&actor, q->number, q->action == 'C', &page);
    if (result != ARTICLE_OK) {
        board_list_error(result, r);
        return;
    }
    if (q->op == 'J') {
        if (!next.id) {
            strcpy(r->text, "NEXTBOARD NONE\r\n");
            return;
        }
        r->board = next.id;
        snprintf(r->text, sizeof(r->text), "BOARD %u %.80s\r\n", next.id, next.title);
        return;
    }
    if (q->action == 'T') {
        for (unsigned i = 0; i < page.count; i++) {
            page.rows[i].parent = 0;
            page.rows[i].depth = 0;
        }
    }
    OPERATION_PAGE(r, BOARDS, boards, page);
    size_t pos = (size_t)snprintf(r->text, sizeof(r->text), "BOARDS\r\n");
    for (unsigned i = 0; i < page.count; i++) {
        const ArticleBoardRow *row = &page.rows[i];
        unsigned depth = row->depth;
        unsigned indent = depth > 12 ? 24 : depth * 2;
        char count[16];
        if (row->unread_known) {
            snprintf(count, sizeof(count), "%u", row->unread);
        } else {
            strcpy(count, "-");
        }
        pos += (size_t)snprintf(r->text + pos, sizeof(r->text) - pos,
                                "%*s#%u parent=%u depth=%u write=%s unread=%s %.80s\r\n",
                                (int)indent, "", row->id, row->parent, depth,
                                row->writable ? "yes" : "no", count, row->title);
    }
    board_end_listing(r, pos, page.next);
}

static void enter_board(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = article_actor(q);
    ArticleBoardEntry entry;
    ArticleOutcome result = article_enter_board(&actor, q->number, &entry);
    if (result != ARTICLE_OK) {
        board_post_result(result, r);
        return;
    }
    if (entry.password_board && q->action == 't') {
        board_fail(r, "ERR try later\r\n");
    } else if (entry.password_board) {
        r->service_action = '1';
        r->service_number = entry.id;
        r->board_grant = entry.password_board;
        strcpy(r->text, "BOARD PASSWORD\r\n");
    } else {
        r->board = entry.id;
        r->board_has_children = entry.has_children;
        if (entry.menu) {
            r->service_action = '7';
        }
        if (q->structured) {
            snprintf(r->service_text, sizeof(r->service_text), "%s", entry.title);
        }
        snprintf(r->text, sizeof(r->text), "BOARD %u %.80s\r\n", entry.id, entry.title);
    }
}

/* Keep the storage revision returned on deletion private. A status query
 * with no saved copy returns zero even when a previous copy was deleted. */
static void draft_revision_request(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = article_actor(q);
    uint32_t revision = 0;
    ArticleOutcome result;
    if (q->op == 'd') {
        result = article_draft_status(&actor, &revision);
    } else if (q->op == 'X') {
        result = article_draft_remove(&actor, q->cursor, &revision);
    } else {
        result = article_draft_save(&actor, q->board, q->number, q->title, q->body, q->cursor,
                                    &revision);
    }
    if (result != ARTICLE_OK) {
        board_post_result(result, r);
        return;
    }
    if (q->op == 'X') {
        strcpy(r->text, "DRAFT REMOVED\r\n");
        return;
    }
    r->draft_revision = revision;
    if (q->op == 'd' && !revision) {
        strcpy(r->text, "DRAFT NONE\r\n");
        return;
    }
    snprintf(r->text, sizeof(r->text), "DRAFT STORED %u\r\n", revision);
}

static void resume_draft(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = article_actor(q);
    ArticleDraftView draft = {0};
    ArticleOutcome result =
        article_draft_resume(&actor, &draft, r->draft_body, sizeof(r->draft_body));
    if (result != ARTICLE_OK) {
        board_post_result(result, r);
        return;
    }
    /* A saved draft can have an empty body. Only its revision signals presence. */
    if (!draft.revision) {
        strcpy(r->text, "DRAFT NONE\r\n");
        return;
    }
    r->draft_loaded = 1;
    r->draft_revision = draft.revision;
    r->draft_parent = draft.parent;
    r->board = draft.board;
    r->editing = 1;
    strcpy(r->draft_title, draft.title);
    strcpy(r->text, "DRAFT RESUMED\r\n");
}

static void execute_post(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = article_actor(q);
    const char *body = q->op == 'P' ? board_signed_body(q, r) : q->body;
    if (!body) {
        return;
    }
    ArticleOutcome result = q->op == 'e' ? article_prepare_post(&actor, q->board, q->number)
                                         : article_post(&actor, q->board, q->number, q->username,
                                                        q->title, body, &r->selected);
    if (result != ARTICLE_OK) {
        board_post_result(result, r);
        return;
    }
    if (q->op == 'P') {
        if (q->action == 'b') {
            r->board = q->board;
        }
        r->feedback.article_access = 'P';
        r->feedback.article_access_id = r->selected;
        snprintf(r->text, sizeof(r->text), "SAVED %u\r\n", r->selected);
    } else if (q->action == '?') {
        r->service_action = 'E';
        r->service_number = q->number ? 2 : 1;
    } else {
        r->editing = 1;
        strcpy(r->text, "EDIT end with . or /CANCEL\r\n");
    }
}

static void moderate_article(const BoardRequest *q, BoardResult *r) {
    if (!article_on_board(q->number, q->board)) {
        board_fail(r, "ERR no article\r\n");
        return;
    }
    if (q->op == 'i') {
        display_article(q, q->number, r, 1);
        return;
    }
    ArticleActor actor = article_actor(q);
    ArticleOutcome result = q->op == 'h' ? article_hide(&actor, q->board, q->number)
                                         : article_restore(&actor, q->board, q->number);
    switch (result) {
    case ARTICLE_OK:
        snprintf(r->text, sizeof(r->text), "%s %u\r\n", q->op == 'h' ? "HIDDEN SAVED" : "RESTORED",
                 q->number);
        break;
    case ARTICLE_NOT_FOUND:
        board_fail(r, "ERR no article\r\n");
        break;
    case ARTICLE_WITHDRAWN_TARGET:
        board_fail(r, "ERR article withdrawn\r\n");
        break;
    case ARTICLE_LOGIN_REQUIRED:
    case ARTICLE_REVOKED:
    case ARTICLE_ADMIN_REQUIRED:
    case ARTICLE_MEMBER_STORAGE:
    case ARTICLE_MODERATION_STORAGE:
    case ARTICLE_POLICY_STORAGE:
    case ARTICLE_EXTRAS_STORAGE:
        board_post_result(result, r);
        break;
    default:
        board_fail(r, "ERR moderation storage uncertain\r\n");
        break;
    }
}

static void navigate_article(const BoardRequest *q, BoardResult *r) {
    if (!q->number || q->number > article_repository_count()) {
        board_fail(r, "ERR no current article\r\n");
        return;
    }
    ArticleActor actor = article_actor(q);
    ArticleSummary target;
    ArticleDirection direction = q->op == 'U'   ? ARTICLE_PARENT
                                 : q->op == 'C' ? ARTICLE_CHILD
                                 : q->op == 'N' ? ARTICLE_NEXT
                                                : ARTICLE_PREVIOUS;
    ArticleOutcome result = q->scope && (direction == ARTICLE_NEXT || direction == ARTICLE_PREVIOUS)
                                ? article_flat_neighbour(&actor, q->board, q->number,
                                                         direction == ARTICLE_PREVIOUS, &target)
                                : article_navigate(&actor, q->board, q->number, direction, &target);
    if (result != ARTICLE_OK) {
        switch (result) {
        case ARTICLE_NOT_FOUND:
            board_fail(r, "ERR no article\r\n");
            break;
        case ARTICLE_REVOKED:
        case ARTICLE_BOARD_DENIED:
        case ARTICLE_MEMBER_STORAGE:
        case ARTICLE_MODERATION_STORAGE:
        case ARTICLE_POLICY_STORAGE:
        case ARTICLE_EXTRAS_STORAGE:
            board_post_result(result, r);
            break;
        default:
            board_fail(r, "ERR article storage\r\n");
            break;
        }
        return;
    }
    if (!target.id) {
        board_fail(r, "ERR no neighbour\r\n");
        return;
    }
    display_article(q, target.id, r, 0);
}

static void dispatch_article(const BoardRequest *q, BoardResult *r) {
    if (!catalog_read(q->board, q->user)) {
        board_fail(r, "ERR board unavailable\r\n");
        return;
    }
    if (q->op == 'f') {
        display_article_page(q, r, 1);
        return;
    }
    if (q->op == 'P' || q->op == 'e') {
        execute_post(q, r);
        return;
    }
    if (q->number && strchr("RUCNBTsunv", q->op) && !article_on_board(q->number, q->board)) {
        board_fail(r, "ERR no article\r\n");
        return;
    }
    if (strchr("hri", q->op)) {
        moderate_article(q, r);
        return;
    }
    if (q->number && strchr("su", q->op) && article_repository_unavailable(q->number)) {
        board_fail(r, "ERR article hidden\r\n");
        return;
    }
    if (q->op == 's' || q->op == 'u' || q->op == 'v' || q->op == 'n') {
        article_read_state(q, r);
        return;
    }
    if (q->op == 'R') {
        if (q->number == 0 || q->number > article_repository_count()) {
            board_fail(r, "ERR no article\r\n");
            return;
        }
        display_article(q, q->number, r, 0);
    } else if (q->op == 'U' || q->op == 'C' || q->op == 'N' || q->op == 'B') {
        navigate_article(q, r);
    } else if (q->op == 'T') {
        display_article_tree(q, r);
    } else if (q->op == 'O') {
        display_article_notes(q, r);
    } else {
        display_article_page(q, r, 0);
    }
}

void board_article_execute(const BoardRequest *q, BoardResult *r) {
    switch (q->op) {
    case 'A':
        list_article_audit(q, r);
        return;
    case 'b':
    case 'J':
        list_boards(q, r);
        return;
    case 'j':
        enter_board(q, r);
        return;
    case 'd':
    case 'w':
    case 'X':
        draft_revision_request(q, r);
        return;
    case 'o':
        resume_draft(q, r);
        return;
    default:
        dispatch_article(q, r);
    }
}
