#ifndef LINER_BOARD_MAIL_PAGES_H
#define LINER_BOARD_MAIL_PAGES_H

/** @file
 * @brief Format Mail Core snapshots for the single board worker.
 * Borrow inputs only during the call. The worker owns the body in r->draft_body.
 */
#include "operation.h"
#include "messages.h"

/** @brief Select a legacy mail format without interpreting it.
 * @param[in] q Request selecting raw text with scope zero or a localized message otherwise.
 * @param[in] id Message identifier for localized output.
 * @param[in] raw Trusted, terminated protocol format for scope zero.
 * @return Borrowed raw pointer or static message text. Scope two selects English.
 */
const char *board_mail_text(const BoardRequest *q, MessageId id, const char *raw);

/** @brief Publish the same continuation position in the mail and listing fields.
 * @param[in] q Request carrying the language scope, operation and optional search text.
 * @param[in,out] r Job result receiving the page and both cursor fields.
 * @param[in] page Authorized summaries and unread count.
 */
void board_reply_mail_list(const BoardRequest *q, BoardResult *r, const MailPage *page);
/** @brief Publish private uploads using only the mail cursor.
 * @param[in] q Request supplying the language scope.
 * @param[in,out] r Job result receiving the file listing and mail cursor.
 * @param[in] page Authorized private uploads and continuation position.
 */
void board_reply_mail_files(const BoardRequest *q, BoardResult *r, const MailFilePage *page);
/** @brief Keep the position of every draft attachment, including unavailable files.
 * @param[in] q Request supplying the language scope.
 * @param[in,out] r Job result receiving the draft summary and attachment lines.
 * @param[in] detail Authorized draft and file slots in attachment order.
 */
void board_reply_mail_draft(const BoardRequest *q, BoardResult *r,
                            const OperationMailDraft *detail);
/** @brief Report mail and copy only available file metadata to the structured content view.
 * @param[in] q Request supplying the language scope and structured flag.
 * @param[in,out] r Fresh job result with the read body in draft_body.
 * @param[in] item Authorized message and attachment references.
 * @param[in] files Corresponding file slots in attachment order, with zero IDs for missing files.
 */
void board_reply_mail_item(const BoardRequest *q, BoardResult *r, const MailRead *item,
                           const MailFileInfo files[MAIL_ATTACH_MAX]);

/** @brief Publish approved attachment IDs in delivery order for both text and typed consumers.
 * @pre The count has been checked by mail_core_attachment_batch.
 * @param[in,out] r Job result receiving the batch IDs and count.
 * @param[in] attachments Authorized attachment batch.
 */
void board_reply_mail_batch(BoardResult *r, const MailAttachments *attachments);

#endif
