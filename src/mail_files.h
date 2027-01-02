#ifndef MAIL_FILES_H
#define MAIL_FILES_H

/** @file
 * @brief Private attachment store confined to the serialized mail worker.
 * @note Mail Core authenticates the caller first. This adapter derives the
 * member principal itself and never accepts caller-supplied capabilities.
 */

#include <stdint.h>
#include <stddef.h>
#include "transfer.h"

/** @brief Close any old store and configure lazy opening of the next one.
 * @param[in] base Borrowed mailbox path copied with a .mailfiles suffix.
 * NULL or 3500 bytes or more disables opening. Existing attachment history
 * prevents initialization of a missing store.
 */
void mail_files_config(const char *base);

/** @brief Release the open store and reclamation cache, retaining the configured path. */
void mail_files_close(void);

/** @brief Reclaim previously attached blobs with no remaining message references.
 * @note A closed store or broken mailbox skips the pass. Failures remain
 * eligible for retry. Successful or already absent IDs are cached until close.
 */
void mail_files_cleanup(void);

/** @brief Check whether a committed attachment belongs to the member.
 * @param[in] user Authenticated member number.
 * @param[in] id Private attachment ID.
 * @return Nonzero for the owner only. Zero on denial, absence or storage failure.
 */
int mail_files_owned(uint32_t user, uint32_t id);

/** @brief Reclaim an unreferenced attachment or cancel a pending upload.
 * @param[in] user Authenticated member number used for the vault operation.
 * @param[in] id Private attachment ID.
 * @return Nonzero on successful removal or cancellation. Zero otherwise.
 */
int mail_files_drop(uint32_t user, uint32_t id);

/** @brief Execute a validated transfer against the private vault.
 * @param[in] user Authenticated member number.
 * @param[in] q Borrowed request validated by Mail Core for this operation.
 * @param[out] r Caller-owned reply, cleared on failure when supplied.
 * @return VAULT_OK on success. Missing output is VAULT_INVALID, missing user or
 * request is VAULT_DENIED, and an unavailable store is VAULT_STORAGE.
 * Reads require ownership or a readable message. Other vault errors propagate.
 */
VaultResult mail_files_execute(uint32_t user, const TransferRequest *q, TransferReply *r);

/** @brief Copied upload metadata with no borrowed vault storage. */
typedef struct {
    uint32_t id;    /**< Private attachment ID. */
    uint32_t size;  /**< Declared payload size in bytes. */
    int active;     /**< Nonzero for an unfinished upload. */
    char name[128]; /**< Copied name or a dash for an unfinished upload. */
} MailFileInfo;

/** @brief Owner upload page. A zero next cursor ends enumeration. */
typedef struct {
    unsigned count;       /**< Number of populated rows. */
    uint32_t next;        /**< Next ID to scan, or zero at the end. */
    MailFileInfo rows[8]; /**< Owned rows in increasing ID order. */
} MailFilePage;

/** @brief Look up an attachment for its owner or a live message participant.
 * @param[in] user Authenticated member number.
 * @param[in] id Private attachment ID.
 * @param[out] out Caller-owned metadata, cleared on failure when supplied.
 * @return Nonzero for a visible entry. Zero on failure or missing output.
 */
int mail_files_info(uint32_t user, uint32_t id, MailFileInfo *out);

/** @brief List the member's own active and committed uploads.
 * @param[in] user Authenticated member number.
 * @param[in] cursor Inclusive private ID to scan, or zero to begin at one.
 * @param[out] out Caller-owned page cleared on failure when supplied.
 * @return Nonzero for a complete page, including an empty one. Zero on invalid
 * arguments or storage failure. No partial page is published.
 */
int mail_files_page(uint32_t user, uint32_t cursor, MailFilePage *out);

#endif
