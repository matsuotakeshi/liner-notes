#ifndef LINER_BOARD_MAIL_PAGES_H
#define LINER_BOARD_MAIL_PAGES_H

/** @file
 * @brief Format Mail Core snapshots for the single board worker.
 * Borrow inputs only during the call. The worker owns the body in r->draft_body.
 */
#include "operation.h"
#include "messages.h"

/** Preserve raw protocol strings and the existing two localized scopes. */
const char *board_mail_text(const BoardRequest *q, MessageId id, const char *raw);

/** Publish the same continuation position in the mail and listing fields. */
void board_reply_mail_list(const BoardRequest *q, BoardResult *r, const MailPage *page);
/** A private upload listing uses only the mail cursor. */
void board_reply_mail_files(const BoardRequest *q, BoardResult *r, const MailFilePage *page);
/** Keep the position of every draft attachment, including unavailable files. */
void board_reply_mail_draft(const BoardRequest *q, BoardResult *r,
                            const OperationMailDraft *detail);
/** Use files in attachment order. Copy only available metadata to the content view. */
void board_reply_mail_item(const BoardRequest *q, BoardResult *r, const MailRead *item,
                           const MailFileInfo files[MAIL_ATTACH_MAX]);

/** Copy Core-approved attachment IDs in delivery order for both text and typed consumers.
 * @pre The count has been checked by mail_core_attachment_batch.
 */
void board_reply_mail_batch(BoardResult *r, const MailAttachments *attachments);

#endif
