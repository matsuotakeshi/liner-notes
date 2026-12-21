#define _POSIX_C_SOURCE 200809L
#include "board_article_pages.h"
#include "board_request.h"
#include "date_filter.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

void board_reply_article_header(OperationContent *content, const ArticleView *view) {
    content->kind = 1;
    content->state = view->state;
    content->id = view->id;
    content->parent = view->parent;
    content->board = view->board;
    content->size = view->body_size;
    content->root = view->root;
    content->at = view->created;
    snprintf(content->author, sizeof(content->author), "%s", view->author);
    snprintf(content->title, sizeof(content->title), "%s", view->title);
}

void board_reply_article_body(BoardResult *r, const ArticleView *view) {
    if (r->structured) {
        board_reply_article_header(&r->content, view);
    }
    if (view->state == ARTICLE_WITHDRAWN) {
        snprintf(r->text, sizeof(r->text), "WITHDRAWN %u PARENT %u\r\n", view->id, view->parent);
    } else if (view->state == ARTICLE_CONCEALED) {
        snprintf(r->text, sizeof(r->text), "HIDDEN %u PARENT %u\r\n", view->id, view->parent);
    } else {
        snprintf(r->text, sizeof(r->text),
                 "ARTICLE %u PARENT %u AUTHOR %.32s%s\r\nTITLE %.80s\r\nBODY %zu\r\n%sEND\r\n",
                 view->id, view->parent, *view->author ? view->author : "guest",
                 view->inspected_hidden ? " HIDDEN 1" : "", view->title, view->body_size,
                 r->draft_body);
    }
}

static int page_indent(uint32_t depth) {
    return depth > 12 ? 24 : (int)depth * 2;
}

static void page_date(uint64_t timestamp, char date[32]) {
    time_t stamp = (time_t)timestamp;
    struct tm *local = timestamp ? localtime(&stamp) : NULL;
    strcpy(date, "unknown");
    if (local) {
        strftime(date, 32, date_pattern(), local);
    }
}

static void page_unread(int known, uint32_t unread, char count[16]) {
    if (known) {
        snprintf(count, 16, "%u", unread);
    } else {
        strcpy(count, "-");
    }
}

static size_t article_listing_header(BoardResult *r, const BoardRequest *q,
                                     BoardArticlePageFormat format, uint32_t total) {
    if (format == BOARD_PAGE_LIST) {
        return (size_t)snprintf(r->text, sizeof(r->text), "LIST %u\r\n", total);
    }
    if (format == BOARD_PAGE_SEARCH) {
        return (size_t)snprintf(r->text, sizeof(r->text), "SEARCH %s\r\n", q->title);
    }
    const char *scope = q->scope == ARTICLE_SUBTREE ? "SUBTREE" : q->scope ? "ALL" : "HERE";
    if (format == BOARD_PAGE_NEWS) {
        return (size_t)snprintf(r->text, sizeof(r->text), "NEWS %s %s\r\n", scope, q->title);
    }
    return (size_t)snprintf(r->text, sizeof(r->text), "FIND %s %s %s\r\n", scope, q->username,
                            q->title);
}

void board_reply_articles(BoardResult *r, const ArticlePage *page, const BoardRequest *q,
                          BoardArticlePageFormat format) {
    OPERATION_PAGE(r, ARTICLES, articles, *page);
    size_t pos = article_listing_header(r, q, format, page->total);
    for (unsigned i = 0; i < page->count; i++) {
        const ArticleSummary *row = &page->rows[i];
        if (format == BOARD_PAGE_NEWS || format == BOARD_PAGE_FIND) {
            pos += (size_t)snprintf(r->text + pos, sizeof(r->text) - pos, "%u %u %u %s\r\n",
                                    row->id, row->board, row->parent, row->title);
        } else {
            pos += (size_t)snprintf(r->text + pos, sizeof(r->text) - pos, "%u %u %s\r\n", row->id,
                                    row->parent, row->title);
        }
    }
    board_end_listing(r, pos, page->next);
}

void board_reply_tree(BoardResult *r, const ArticleTreePage *page) {
    OPERATION_PAGE(r, TREE, tree, *page);
    size_t pos = (size_t)snprintf(r->text, sizeof(r->text), "TREE %u\r\n", page->root);
    for (unsigned i = 0; i < page->count; i++) {
        const ArticleTreeRow *row = &page->rows[i];
        pos +=
            (size_t)snprintf(r->text + pos, sizeof(r->text) - pos,
                             "%*s#%u parent=%u depth=%u %.80s\r\n", page_indent(row->depth), "",
                             row->summary.id, row->summary.parent, row->depth, row->summary.title);
    }
    board_end_listing(r, pos, page->next);
}

void board_reply_notes(BoardResult *r, const ArticleNotesPage *page, int unread_only) {
    OPERATION_PAGE(r, NOTES, notes, *page);
    size_t pos =
        (size_t)snprintf(r->text, sizeof(r->text),
                         unread_only ? "NOTES UNREAD %u\r\n" : "NOTES %u\r\n", page->total);
    for (unsigned i = 0; i < page->count; i++) {
        const ArticleNoteRow *row = &page->rows[i];
        char date[32];
        char unread_text[16];
        page_date(row->updated, date);
        page_unread(page->unread_known, row->unread, unread_text);
        pos += (size_t)snprintf(r->text + pos, sizeof(r->text) - pos,
                                "#%u replies=%u latest=%u updated=%s unread=%s %.80s\r\n",
                                row->summary.id, row->replies, row->latest, date, unread_text,
                                row->summary.title);
    }
    board_end_listing(r, pos, page->next);
}

void board_reply_unread(BoardResult *r, const ArticleUnreadPage *page) {
    OPERATION_PAGE(r, UNREAD, unread, *page);
    size_t pos = (size_t)snprintf(r->text, sizeof(r->text), "UNREAD %u\r\n", page->total);
    for (unsigned i = 0; i < page->count; i++) {
        const ArticleUnreadRow *row = &page->rows[i];
        pos += (size_t)snprintf(r->text + pos, sizeof(r->text) - pos, "#%u root=%u %.80s\r\n",
                                row->summary.id, row->root, row->summary.title);
    }
    board_end_listing(r, pos, page->next);
}

void board_reply_article_audit(BoardResult *r, const ArticleAuditPage *page) {
    static const char *const actions[] = {
        [ARTICLE_AUDIT_HIDE] = "HIDE",         [ARTICLE_AUDIT_RESTORE] = "RESTORE",
        [ARTICLE_AUDIT_WITHDRAW] = "WITHDRAW", [ARTICLE_AUDIT_RETITLE] = "RETITLE",
        [ARTICLE_AUDIT_AUTHOR] = "AUTHOR",     [ARTICLE_AUDIT_CHAT_KICK] = "CHAT_KICK",
        [ARTICLE_AUDIT_SUSPEND] = "SUSPEND",   [ARTICLE_AUDIT_RESUME] = "RESUME",
    };
    OPERATION_PAGE(r, ARTICLE_AUDIT, article_audit, *page);
    size_t pos =
        (size_t)(page->article || page->actor
                     ? snprintf(r->text, sizeof(r->text), "AUDIT %u ARTICLE %u ACTORID %u\r\n",
                                page->start, page->article, page->actor)
                     : snprintf(r->text, sizeof(r->text), "AUDIT %u\r\n", page->start));
    for (unsigned i = 0; i < page->count; i++) {
        const ArticleAuditRow *row = &page->rows[i];
        char date[32];
        page_date(row->time, date);
        pos += (size_t)snprintf(r->text + pos, sizeof(r->text) - pos,
                                "EVENT %u %s %u %s %s %u %u\r\n", row->sequence, date, row->actor,
                                row->actor_name, actions[row->action], row->target, row->board);
    }
    board_end_listing(r, pos, page->next);
}

void board_reply_boards(BoardResult *r, const ArticleBoardsPage *page, int flat) {
    OPERATION_PAGE(r, BOARDS, boards, *page);
    size_t pos = (size_t)snprintf(r->text, sizeof(r->text), "BOARDS\r\n");
    for (unsigned i = 0; i < page->count; i++) {
        const ArticleBoardRow *row = &page->rows[i];
        uint32_t parent = flat ? 0 : row->parent;
        uint32_t depth = flat ? 0 : row->depth;
        if (flat && r->structured) {
            r->page.data.boards.rows[i].parent = parent;
            r->page.data.boards.rows[i].depth = depth;
        }
        char count[16];
        page_unread(row->unread_known, row->unread, count);
        pos += (size_t)snprintf(r->text + pos, sizeof(r->text) - pos,
                                "%*s#%u parent=%u depth=%u write=%s unread=%s %.80s\r\n",
                                page_indent(depth), "", row->id, parent, depth,
                                row->writable ? "yes" : "no", count, row->title);
    }
    board_end_listing(r, pos, page->next);
}
