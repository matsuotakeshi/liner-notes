#ifndef MAIL_CORE_H
#define MAIL_CORE_H
#include <stddef.h>
#include <stdint.h>
#include "mail_attachments.h"
#include "mail_query.h"
#include "mail_files.h"
#include "transfer.h"

/** @file
 * Internal single-worker API. Actor is supplied by the trusted session, never
 * by a client as an authorization flag. No retained pointers or shared outputs;
 * input/output memory must not overlap. No administrator override of ownership.
 * The caller supplies the current actor on each request and owns all result storage.
 * All arguments are borrowed for the duration of the call. A failed request clears
 * supplied outputs, except for the explicit transfer status described below.
 */

/** @brief Trusted identity for one request, supplied by the session. */
typedef struct {
    uint32_t user;  /**< Member ID, or zero for guest mail to the SYSOP. */
    uint32_t epoch; /**< Session epoch checked for revocation. Guests use zero. */
} MailActor;

/** @brief Core result. A transfer also returns its own VaultResult. */
typedef enum {
    MAIL_CORE_OK,                 /**< Request evaluated. Check the transfer status if present. */
    MAIL_CORE_LOGIN_REQUIRED,     /**< No actor or a guest outside the SYSOP path. */
    MAIL_CORE_REVOKED,            /**< Invalid identity or revoked session. */
    MAIL_CORE_MEMBER_STORAGE,     /**< Member records are unavailable or inconsistent. */
    MAIL_CORE_MODERATION_STORAGE, /**< Moderation records are unavailable. */
    MAIL_CORE_DISABLED,           /**< Mail is disabled for this station. */
    MAIL_CORE_STORAGE,            /**< Mailbox or metadata operation failed. */
    MAIL_CORE_UNAVAILABLE,        /**< Invalid request, missing resource or denied access. */
    MAIL_CORE_BODY_LIMIT,         /**< Body exceeds the configured byte limit. */
    MAIL_CORE_BODY_STORAGE,       /**< Stored message text could not be retrieved or used. */
    MAIL_CORE_BUFFER_STORAGE,     /**< Could not save the imported text in the common buffer. */
    MAIL_CORE_SYSOP_UNAVAILABLE   /**< No eligible administrator found. */
} MailOutcome;

/** @brief Identifiers returned after the SYSOP message is committed. */
typedef struct {
    uint32_t id;        /**< Stored message ID. */
    uint32_t recipient; /**< Selected administrator ID. */
} MailDelivery;

/** @brief Login metadata obtained without marking incoming mail. */
typedef struct {
    unsigned unread;         /**< Total unread incoming messages. */
    uint32_t draft_revision; /**< Current draft revision, or zero if absent. */
} MailNotice;

/**
 * @brief Deliver to the lowest eligible administrator ID without changing a draft.
 * @param[in] actor Trusted member or explicit guest {0,0}. Only this entry permits guests.
 * @param[in] title Nonempty subject, at most 80 bytes.
 * @param[in] body Nonempty text within the station limit.
 * @param[out] out Delivery identifiers, published only after commit.
 * @return MAIL_CORE_OK, an admission or write error, or MAIL_CORE_SYSOP_UNAVAILABLE.
 */
MailOutcome mail_core_sysop_send(const MailActor *actor, const char *title, const char *body,
                                 MailDelivery *out);

/**
 * @brief Fetch optional login notices without reading message bodies or marking mail.
 * @param[in] actor Trusted member identity.
 * @param[out] out Unread count and draft revision. Both are zero on failure.
 * @return MAIL_CORE_OK or an admission or storage error. The caller decides login presentation.
 */
MailOutcome mail_core_notice(const MailActor *actor, MailNotice *out);

/**
 * @brief Reauthorize every private transfer request, including each block and finish.
 * @param[in] actor Trusted member identity.
 * @param[in] request Typed request. No public category or client capabilities are accepted.
 * @param[out] out Reply with no partial payload on failure.
 * @param[out] status VAULT_DENIED before admission, VAULT_INVALID on malformed input, or backend
 *         result.
 * @return MAIL_CORE_OK means evaluated. Check status separately. A Core failure prevents transfer.
 */
MailOutcome mail_core_transfer(const MailActor *actor, const TransferRequest *request,
                               TransferReply *out, VaultResult *status);

/** @brief Recipient and subject resolved for a new message or reply. */
typedef struct {
    uint32_t to;     /**< Eligible recipient ID at the time of preparation. */
    uint32_t parent; /**< Incoming message ID for replies, otherwise zero. */
    char title[81];  /**< Copied subject, possibly inherited from the incoming message. */
} MailCompose;

/** @brief Owned metadata snapshot. The optional body uses a separate caller buffer. */
typedef struct {
    uint32_t revision;           /**< Revision required to replace, consume or delete this draft. */
    uint32_t to;                 /**< Stored recipient ID. */
    uint32_t parent;             /**< Reply source ID, or zero for a new message. */
    char recipient[33];          /**< Recipient name copied at lookup. */
    char title[81];              /**< Stored subject. */
    MailAttachments attachments; /**< Stored selection, checked again before saving or sending. */
} MailDraft;

/**
 * @brief Borrowed write request. A nonzero revision must match the stored draft.
 * Saving with revision zero requires that no draft exists. Sending with zero
 * leaves any existing draft intact. A successful send with a revision consumes it.
 */
typedef struct {
    uint32_t to;                 /**< Recipient ID. Delivery also checks eligibility. */
    uint32_t parent;             /**< Reply source ID, or zero for a new message. */
    uint32_t revision;           /**< Expected draft revision, or zero as described above. */
    const char *title;           /**< NUL-terminated subject of at most 80 bytes. */
    const char *body;            /**< NUL-terminated text within the configured body limit. */
    MailAttachments attachments; /**< Files whose ownership must be checked before writing. */
} MailWrite;

/**
 * @brief Resolve a new recipient or an incoming reply without marking the source read.
 * @param[in] actor Trusted member identity.
 * @param[in] login Recipient login for new mail. Ignored for replies.
 * @param[in] reply Incoming message ID or zero for new mail.
 * @param[in] title Subject up to 80 bytes. An empty reply subject inherits the original.
 * @param[out] out Resolved recipient, parent and subject.
 * @return MAIL_CORE_OK, MAIL_CORE_UNAVAILABLE for an ineligible target, or an admission/storage
 *         error.
 */
MailOutcome mail_core_prepare(const MailActor *actor, const char *login, uint32_t reply,
                              const char *title, MailCompose *out);

/**
 * @brief Copy draft metadata for inspection or revalidate the recipient and parent on resume.
 * @param[in] actor Trusted member identity.
 * @param[in] resume Zero for metadata only, one to resume.
 * @param[out] out Metadata and attachment selection.
 * @param[out] body Writable text buffer, optional for metadata only.
 * @param[in] capacity Buffer bytes including the terminator.
 * @return MAIL_CORE_OK or an error. Metadata-only requests never load the body.
 */
MailOutcome mail_core_draft_get(const MailActor *actor, int resume, MailDraft *out, char *body,
                                size_t capacity);

/**
 * @brief Save a draft after rechecking attachment ownership, then clean up unused files.
 * @param[in] actor Trusted member identity.
 * @param[in] input Draft fields and expected revision. Recipient eligibility is rechecked on
 *         resume.
 * @param[out] revision Saved revision, zero on failure.
 * @return MAIL_CORE_OK or an admission, content, revision or storage error.
 */
MailOutcome mail_core_draft_save(const MailActor *actor, const MailWrite *input,
                                 uint32_t *revision);

/**
 * @brief Delete the current draft and clean up unused files only on success.
 * @param[in] actor Trusted member identity.
 * @param[in] revision Expected draft revision.
 * @return MAIL_CORE_OK or an admission, revision or storage error.
 */
MailOutcome mail_core_draft_delete(const MailActor *actor, uint32_t revision);

/**
 * @brief Revalidate attachments and recipient before committing delivery.
 * @param[in] actor Trusted member identity.
 * @param[in] input Message fields, reply parent and draft revision for the mailbox transaction.
 * @param[out] id Committed delivery ID, zero on failure.
 * @return MAIL_CORE_OK after delivery and cleanup, otherwise an admission, content or store error.
 */
MailOutcome mail_core_send(const MailActor *actor, const MailWrite *input, uint32_t *id);

/**
 * @brief Withdraw unread outgoing mail using the shared deletion record.
 * @param[in] actor Trusted member identity.
 * @param[in] id Message ID. Only its sender can retract it before it is marked read.
 * @return MAIL_CORE_OK on removal. Ineligible mail is unavailable. Storage errors skip cleanup.
 */
MailOutcome mail_core_retract(const MailActor *actor, uint32_t id);

/**
 * @brief Delete participant-visible mail and clean up unused attachments.
 * @param[in] actor Trusted member identity.
 * @param[in] id Message ID visible to the sender or recipient, including read mail.
 * @return MAIL_CORE_OK on removal, otherwise an admission, visibility or storage error.
 */
MailOutcome mail_core_delete(const MailActor *actor, uint32_t id);

/**
 * @brief Edit a transient selection without changing the stored draft.
 * @param[in] actor Trusted member identity.
 * @param[in] current Previous selection, distinct from out.
 * @param[in] id Owned file to add, zero to clear when adding, or ID to detach.
 * @param[in] detach One to remove even a stale selection, zero to add or clear.
 * @param[out] out New selection. Save and send recheck ownership.
 * @return MAIL_CORE_OK, MAIL_CORE_UNAVAILABLE on invalid selection, or an admission error.
 */
MailOutcome mail_core_attachment_select(const MailActor *actor, const MailAttachments *current,
                                        uint32_t id, int detach, MailAttachments *out);

/**
 * @brief Request removal of an attachment owned by the actor.
 * @param[in] actor Trusted member identity.
 * @param[in] id File ID to drop.
 * @return MAIL_CORE_OK on removal, MAIL_CORE_UNAVAILABLE on refusal, or an admission error.
 */
MailOutcome mail_core_attachment_drop(const MailActor *actor, uint32_t id);

/**
 * @brief List only the actor's uploads, including active uploads under the legacy dash name.
 * @param[in] actor Trusted member identity.
 * @param[in] cursor Inclusive file position, unlike the exclusive message cursor.
 * @param[out] out Up to eight owned rows and continuation metadata.
 * @return MAIL_CORE_OK or an admission or metadata error. Partial pages are discarded.
 */
MailOutcome mail_core_files(const MailActor *actor, uint32_t cursor, MailFilePage *out);

/**
 * @brief Resolve metadata for an owner or a participant in a live message.
 * @param[in] actor Trusted member identity.
 * @param[in] id Nonzero attachment ID.
 * @param[out] out Owned copy of file metadata.
 * @return MAIL_CORE_OK or an admission, visibility or metadata error.
 */
MailOutcome mail_core_attachment_info(const MailActor *actor, uint32_t id, MailFileInfo *out);

/**
 * @brief Copy attachment IDs in stored order without marking mail or reading blobs.
 * @param[in] actor Trusted member identity.
 * @param[in] id Participant-visible message ID.
 * @param[out] out Batch selection. The transfer path reauthorizes each file.
 * @return MAIL_CORE_OK, MAIL_CORE_UNAVAILABLE if absent or empty, or an admission/storage error.
 */
MailOutcome mail_core_attachment_batch(const MailActor *actor, uint32_t id, MailAttachments *out);

/**
 * @brief Replace the persistent common buffer with a visible body without marking or editing mail.
 * @param[in] actor Trusted member identity.
 * @param[in] id Participant-visible message ID. Attachment ownership is not required.
 * @return MAIL_CORE_OK, an admission or lookup error, MAIL_CORE_BODY_STORAGE or
 *         MAIL_CORE_BUFFER_STORAGE.
 */
MailOutcome mail_core_import(const MailActor *actor, uint32_t id);

/* Owned read models. Names are copied, sender=0 renders as guest. Read/list
 * authorization is participant-only, including for administrators. */

/** @brief Copied metadata for a message visible to the sender or recipient. */
typedef struct {
    uint32_t id;        /**< Message ID. */
    uint32_t sender;    /**< Sender ID, or zero for guest mail. */
    uint32_t recipient; /**< Recipient ID. */
    uint32_t parent;    /**< Reply source ID, or zero for an original message. */
    uint64_t time;      /**< Stored message timestamp. */
    int read;           /**< Nonzero when marked read by the recipient. */
    char from[33];      /**< Sender name or the guest label. */
    char to[33];        /**< Recipient name. */
    char title[81];     /**< Message subject. */
} MailSummary;

/** @brief Filters for ascending message IDs. Listing never marks messages read. */
typedef struct {
    MailListMode mode; /**< Requested view of participant-visible messages. */
    uint32_t cursor;   /**< Exclusive lower bound. Use zero for the first page. */
    const char *query; /**< Borrowed nonempty SEARCH term of at most 80 bytes, otherwise ignored. */
    uint64_t since;    /**< Inclusive lower timestamp for NEWS. */
    uint64_t until;    /**< Inclusive upper timestamp for NEWS, or zero for no upper bound. */
} MailQuery;

/** @brief One complete page. A failed lookahead invalidates all rows. */
typedef struct {
    unsigned count;      /**< Number of populated rows. */
    unsigned unread;     /**< Total unread incoming messages independent of the filter. */
    uint32_t next;       /**< ID before the next match, or zero if there is no next page. */
    MailSummary rows[8]; /**< Copied summaries in ascending ID order. */
} MailPage;

/**
 * @brief List participant-visible summaries without marking messages. Search is case-sensitive.
 * @param[in] actor Trusted member identity.
 * @param[in] query Listing mode and exclusive cursor, with optional search or news criteria.
 * @param[out] out Up to eight summaries plus total unread. Next precedes the next matching ID.
 * @return MAIL_CORE_OK or an error. Even a failed lookahead discards the entire page.
 */
MailOutcome mail_core_list(const MailActor *actor, const MailQuery *query, MailPage *out);

/** @brief Select an explicit ID, first unread incoming, latest visible or sequence. */
typedef enum { MAIL_READ_ID, MAIL_READ_UNREAD, MAIL_READ_LATEST, MAIL_READ_SEQUENCE } MailReadMode;

/** @brief Owned read result. The body is copied into a separate caller buffer. */
typedef struct {
    MailSummary message;         /**< ID zero marks the end of a successful sequence. */
    MailAttachments attachments; /**< Attachment IDs for the selected message. */
    uint32_t next;               /**< Inclusive next position, or zero at the boundary. */
    int sequence;                /**< Set for sequence reads, including the end marker. */
} MailRead;

/**
 * @brief Read one message, marking incoming mail before loading the body.
 * @param[in] actor Trusted member identity.
 * @param[in] mode ID, first unread, latest visible, or inclusive sequence.
 * @param[in] start ID or sequence position. Zero ends a sequence. Other modes ignore this field.
 * @param[in] descending Zero or one. Only descending sequence starts are clamped to the last ID.
 * @param[out] out Copied message and continuation. A successful sequence with ID zero means end.
 * @param[out] body Writable buffer for the NUL-terminated body.
 * @param[in] capacity Available bytes including the terminator.
 * @return MAIL_CORE_OK or an admission, lookup, size or storage error.
 * @warning A refresh or body failure may leave the durable mark set but returns no payload.
 */
MailOutcome mail_core_read(const MailActor *actor, MailReadMode mode, uint32_t start,
                           int descending, MailRead *out, char *body, size_t capacity);
#endif
