/** @file
 * @brief Private mail journal and rebuildable indexes owned by one board worker.
 *
 * Use an open store and authenticated IDs supplied by Mail Core. Callers check
 * recipient eligibility and attachment ownership before writes. Check mailbox_broken()
 * separately from a missing result. Stop using a broken store until reopened.
 */
#ifndef MAILBOX_H
#define MAILBOX_H
#include <stdint.h>
#include "content_limits.h"
#include "mail_attachments.h"

/** @brief Indexed metadata. Copy the record before another lookup can reuse its cell. */
typedef struct {
    uint32_t id;          /**< Message number or draft revision. */
    uint32_t sender;      /**< Member number, zero for guest mail. */
    uint32_t recipient;   /**< Destination member. */
    uint32_t parent;      /**< Original message number for a reply, otherwise zero. */
    uint32_t body_size;   /**< Body bytes excluding the terminator. */
    uint64_t time;        /**< Unix seconds, zero for a new draft or unavailable timestamp. */
    uint64_t body_offset; /**< Byte offset in the journal, not a pointer. */
    MailAttachments attachments; /**< Private file numbers in delivery order. */
    int read;                    /**< Recipient has marked this message read. */
    int deleted;                 /**< Deleted messages are hidden from both participants. */
    char title[81];              /**< NUL-terminated title. */
} MailMessage;

/** @brief Find the high-water mark for private attachments.
 * @return Highest recorded file number including history, or zero if absent.
 */
uint32_t mailbox_attachment_last(void);

/** @brief Read a previously authorized message or draft body.
 * @param[in] m Valid metadata for this journal or a copy of that metadata.
 * @return Borrowed NUL-terminated text. Copy before the next body read or close.
 *         An empty draft is valid. A failed read returns empty text and marks the store broken.
 */
const char *mailbox_body(const MailMessage *m);

/** @brief Check historical attachment use, including removed records.
 * @param[in] id Private file number.
 * @return Nonzero if this file number has been recorded.
 */
int mailbox_attachment_used(uint32_t id);

/** @brief Check whether reclamation must preserve a file.
 * @param[in] id Nonzero private file number.
 * @return Nonzero for a live message or draft reference. This is not read authorization.
 */
int mailbox_attachment_referenced(uint32_t id);

/** @brief Check the mail link for a private file.
 * @param[in] id Private file number.
 * @param[in] user Authenticated member number.
 * @return Nonzero for a current sender or recipient of an undeleted message
 *         containing this file. Draft references alone grant no access here.
 */
int mailbox_attachment_readable(uint32_t id, uint32_t user);

/** @brief Close the previous store and restore all indexes together or replay the journal.
 * @param[in] members_path Borrowed member path used to derive the mail path, or NULL to disable.
 * @return Nonzero when ready or disabled. Zero on open, lock or replay failure.
 *         A disabled store must not receive requests.
 */
int mailbox_open(const char *members_path);

/** @brief Checkpoint a healthy open store and release all indexes and the descriptor.
 * Invalidates borrowed records. Safe to repeat.
 */
void mailbox_close(void);

/** @brief Check the journal failure flag, not whether a store is open.
 * @return Nonzero after a fatal journal failure until the next open attempt.
 */
int mailbox_broken(void);

/** @brief Find the upper bound of the message number range.
 * @return Number of indexed messages, including deleted ones and excluding drafts.
 */
uint32_t mailbox_count(void);

/** @brief Obtain a search candidate without checking visibility or exact matching.
 * @param[in] start Inclusive starting message number.
 * @param[in] text Borrowed NUL-terminated query from Mail Core.
 * @return Next candidate or zero if exhausted. Short queries return start
 *         for caller-side matching. Always check mailbox_get() before use.
 */
uint32_t mailbox_search_next(uint32_t start, const char *text);

/** @brief Look up a live message for one participant.
 * @param[in] id Message number.
 * @param[in] user Authenticated sender or recipient.
 * @return Borrowed index cell or NULL if unavailable. Copy before another lookup or write.
 */
const MailMessage *mailbox_get(uint32_t id, uint32_t user);

/** @brief Look up the member's saved draft.
 * @param[in] user Authenticated owner.
 * @return Borrowed index cell or NULL if absent or unavailable. Copy before further index access.
 */
const MailMessage *mailbox_draft(uint32_t user);

/** @brief Append a draft only when the expected revision matches.
 * @param[in] user Authenticated owner.
 * @param[in] to Destination member.
 * @param[in] parent Original message number or zero.
 * @param[in] title Borrowed NUL-terminated title.
 * @param[in] body Borrowed NUL-terminated body, possibly empty.
 * @param[in] attachments Borrowed list of authorized files or NULL.
 * @param[in] expected Current revision, zero when creating a draft.
 * @param[out] revision Required destination, written only on success.
 * @return Nonzero on success. Zero for stale input, invalid data or persistence failure.
 */
int mailbox_save_draft(uint32_t user, uint32_t to, uint32_t parent, const char *title,
                       const char *body, const MailAttachments *attachments, uint32_t expected,
                       uint32_t *revision);

/** @brief Remove a matching saved draft.
 * @param[in] user Authenticated owner.
 * @param[in] expected Required current revision.
 * @return Nonzero on success, zero for a missing or stale draft or storage error.
 */
int mailbox_delete_draft(uint32_t user, uint32_t expected);

/** @brief Append a message and optionally consume a matching draft in the same record.
 * @param[in] from Authenticated sender or zero for authorized guest mail.
 * @param[in] to Destination member.
 * @param[in] parent Original message number or zero.
 * @param[in] title Borrowed NUL-terminated title.
 * @param[in] body Borrowed NUL-terminated body ending in CRLF.
 * @param[in] attachments Borrowed list of authorized files or NULL.
 * @param[in] revision Draft revision to consume, zero to leave any draft unchanged.
 * @param[out] id Required destination, written only on success.
 * @return Nonzero on success. Zero for invalid input, stale revision, limit or storage failure.
 */
int mailbox_send(uint32_t from, uint32_t to, uint32_t parent, const char *title, const char *body,
                 const MailAttachments *attachments, uint32_t revision, uint32_t *id);

/** @brief Record a read by the recipient.
 * @param[in] id Message number.
 * @param[in] user Authenticated participant.
 * @return Nonzero on success, including a sender-only view or an already read message.
 *         Zero for an invisible message or storage failure.
 */
int mailbox_mark(uint32_t id, uint32_t user);

/** @brief Delete a visible message for both participants.
 * @param[in] id Message number.
 * @param[in] user Authenticated participant.
 * @return Nonzero on success, zero if invisible or persistence failed.
 */
int mailbox_remove(uint32_t id, uint32_t user);

/** @brief Count live unread messages addressed to a member.
 * @param[in] user Authenticated member number.
 * @return Count, or zero for no member or closed index.
 */
unsigned mailbox_unread(uint32_t user);
#endif
