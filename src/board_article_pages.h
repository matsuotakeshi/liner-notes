#ifndef LINER_BOARD_ARTICLE_PAGES_H
#define LINER_BOARD_ARTICLE_PAGES_H

/** @file
 * @brief Worker reply formats for views and pages already authorized by Article Core.
 * Borrow inputs for this call only. Page replies carry legacy text and a cursor.
 * Structured jobs also receive an owned copy of the same page.
 */
#include "operation.h"

typedef enum {
    BOARD_PAGE_LIST,
    BOARD_PAGE_SEARCH,
    BOARD_PAGE_NEWS,
    BOARD_PAGE_FIND
} BoardArticlePageFormat;

/** Copy metadata only. The caller decides whether to publish this view. */
void board_reply_article_header(OperationContent *content, const ArticleView *view);

/** Format a completed read using the worker's draft_body buffer.
 * Only structured reads publish metadata. The caller owns body cleanup and access logging. */
void board_reply_article_body(BoardResult *r, const ArticleView *view);

/** Use the query fields for the header only. NEWS and FIND include board IDs. */
void board_reply_articles(BoardResult *r, const ArticlePage *page, const BoardRequest *q,
                          BoardArticlePageFormat format);

/** Cap indentation without changing the actual depth or parent. */
void board_reply_tree(BoardResult *r, const ArticleTreePage *page);

/** Preserve the distinction between an unavailable unread count and zero. */
void board_reply_notes(BoardResult *r, const ArticleNotesPage *page, int unread_only);

/** Report unread rows without marking any as seen. */
void board_reply_unread(BoardResult *r, const ArticleUnreadPage *page);

/** Preserve the audit scope and the history action names. */
void board_reply_article_audit(BoardResult *r, const ArticleAuditPage *page);

/** A flat list omits hierarchy in both formats without changing the source page. */
void board_reply_boards(BoardResult *r, const ArticleBoardsPage *page, int flat);

#endif
