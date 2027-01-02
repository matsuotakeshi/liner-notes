#ifndef LINER_BOARD_ARTICLE_PAGES_H
#define LINER_BOARD_ARTICLE_PAGES_H

/** @file
 * @brief Worker reply formats for views and pages already authorized by Article Core.
 * Borrow inputs for this call only. Page replies carry legacy text and a cursor.
 * Structured jobs also receive an owned copy of the same page.
 */
#include "operation.h"

/** @brief Legacy article listing formats. */
typedef enum {
    BOARD_PAGE_LIST,   /**< Plain listing with a total. */
    BOARD_PAGE_SEARCH, /**< Search results with a query. */
    BOARD_PAGE_NEWS,   /**< New articles with a board scope. */
    BOARD_PAGE_FIND    /**< Filtered results with a board scope. */
} BoardArticlePageFormat;

/** @brief Copy metadata only. The caller decides whether to publish the view.
 * @param[in,out] content Destination receiving the article fields.
 * @param[in] view Authorized article snapshot.
 */
void board_reply_article_header(OperationContent *content, const ArticleView *view);

/** @brief Format a completed read, including placeholders for withdrawn or concealed articles.
 * @param[in,out] r Result holding the body in draft_body. Only structured reads publish metadata.
 * @param[in] view Authorized read outcome. The caller owns body cleanup and access logging.
 */
void board_reply_article_body(BoardResult *r, const ArticleView *view);

/** @brief Format article summaries, including board numbers in NEWS and FIND rows.
 * @param[in,out] r Job result receiving text, cursor and optional structured rows.
 * @param[in] page Authorized page in listing order.
 * @param[in] q Request supplying only the query header fields.
 * @param[in] format Listing family chosen by the caller.
 */
void board_reply_articles(BoardResult *r, const ArticlePage *page, const BoardRequest *q,
                          BoardArticlePageFormat format);

/** @brief Cap visual indentation without changing the actual depth or parent.
 * @param[in,out] r Job result receiving the tree page and cursor.
 * @param[in] page Authorized tree rows.
 */
void board_reply_tree(BoardResult *r, const ArticleTreePage *page);

/** @brief Distinguish an unavailable unread count from zero.
 * @param[in,out] r Job result receiving the notes and cursor.
 * @param[in] page Authorized notes selected by the caller.
 * @param[in] unread_only Nonzero to label an unread-only listing.
 */
void board_reply_notes(BoardResult *r, const ArticleNotesPage *page, int unread_only);

/** @brief Report unread rows without marking any as seen.
 * @param[in,out] r Job result receiving the unread listing and cursor.
 * @param[in] page Authorized unread rows.
 */
void board_reply_unread(BoardResult *r, const ArticleUnreadPage *page);

/** @brief Preserve the audit scope and history action names.
 * @param[in,out] r Job result receiving the audit page and cursor.
 * @param[in] page Authorized history rows and scope.
 */
void board_reply_article_audit(BoardResult *r, const ArticleAuditPage *page);

/** @brief Publish a board page without changing the source hierarchy.
 * @param[in,out] r Job result receiving the board listing and cursor.
 * @param[in] page Authorized board rows in presentation order.
 * @param[in] flat Nonzero to omit hierarchy in both the text and structured copy.
 */
void board_reply_boards(BoardResult *r, const ArticleBoardsPage *page, int flat);

#endif
