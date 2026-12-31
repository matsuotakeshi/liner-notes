#ifndef DOWNLOAD_CORE_H
#define DOWNLOAD_CORE_H
#include "vault_types.h"
#include "download_protocol.h"
/** @file
 * Public vault downloads. Principal must be resolved by the trusted identity
 * provider for EACH request; never accept client-supplied capability bits.
 * One worker owns live tickets and repository. Inputs must not alias outputs.
 * All pointers are borrowed for the call. A null output returns DOWNLOAD_INVALID.
 * Non-null outputs are cleared before validation and contain no partial data on error.
 */

/** Outcome of a single operation, independent of the presentation layer. */
typedef enum {
    DOWNLOAD_OK,
    DOWNLOAD_DENIED,
    DOWNLOAD_NOT_FOUND,
    DOWNLOAD_INVALID,
    DOWNLOAD_BUSY,
    DOWNLOAD_STORAGE,
    DOWNLOAD_TICKET
} DownloadOutcome;

/** Ticket information captured at open time. */
typedef struct {
    char token[33];           /**< NUL-terminated token. */
    uint32_t size;            /**< File size in bytes. */
    unsigned char sha256[32]; /**< Expected digest. */
} DownloadOpened;

/** Data copied for a single fetch. */
typedef struct {
    uint32_t offset;                  /**< First byte offset. */
    size_t size;                      /**< Valid byte count, zero at EOF. */
    unsigned char bytes[VAULT_BLOCK]; /**< Payload up to size bytes. */
} DownloadBlock;

/** valid=0 preserves command error order for a malformed digest. */
typedef struct {
    int valid;               /**< Nonzero on successful parsing. */
    unsigned char bytes[32]; /**< Digest when valid. */
} DownloadDigest;

/** Confirmation result. */
typedef struct {
    uint32_t file; /**< Vault file number. */
} DownloadCompleted;

/** One retained receipt without its ticket. */
typedef struct {
    size_t sequence;   /**< One-based position in the current history. */
    uint32_t file;     /**< Vault file number. */
    uint32_t size;     /**< Recorded file size in bytes. */
    uint64_t at;       /**< Receipt timestamp. */
    char subject[80];  /**< Subject of the transfer. */
    char protocol[12]; /**< Stored worker label. */
} DownloadHistoryRow;

/** Newest-first scan, optionally filtered by file. */
typedef struct {
    size_t count;               /**< Number of returned receipts. */
    size_t next;                /**< Continuation cursor or zero at the end. */
    DownloadHistoryRow rows[8]; /**< Matching receipts. */
} DownloadHistory;

/** Download statistics for one file. */
typedef struct {
    uint32_t file;  /**< Vault file number. */
    uint64_t count; /**< Recorded completions. */
} DownloadCount;

/** Statistics in ascending file order. */
typedef struct {
    size_t count;          /**< Number of returned entries. */
    uint32_t next;         /**< Next eligible file number or zero. */
    DownloadCount rows[8]; /**< Visible file statistics. */
} DownloadStats;

/**
 * @brief Check repository health before capability or legacy syntax checks.
 * @param[in] principal Trusted identity for this request.
 * @return DOWNLOAD_STORAGE if unavailable, otherwise DOWNLOAD_OK or DOWNLOAD_DENIED.
 * @note Each operation rechecks admission. This result grants no later access.
 */
DownloadOutcome download_core_access(const Principal *principal);

/**
 * @brief Reserve a ticket bound to subject, file size and SHA-256.
 * @param[in] vault Public vault owned by this worker.
 * @param[in] principal Trusted identity with read access.
 * @param[in] id Nonzero file number.
 * @param[in] protocol Transfer method to store with the receipt.
 * @param[out] out Owned copy of the token and metadata.
 * @return DOWNLOAD_OK, an access or metadata error, DOWNLOAD_INVALID for bad arguments,
 *         DOWNLOAD_BUSY at quota or DOWNLOAD_STORAGE on random generator failure.
 * @note Finish or abort the ticket. It expires after more than 3600 seconds or on close.
 */
DownloadOutcome download_core_open(Vault *vault, const Principal *principal, uint32_t id,
                                   DownloadProtocol protocol, DownloadOpened *out);

/**
 * @brief Read a contiguous block or repeat an earlier range after file revalidation.
 * @param[in] vault Worker's public vault.
 * @param[in] principal Ticket owner.
 * @param[in] token NUL-terminated ticket from download_core_open.
 * @param[in] offset Start byte, at most the number of contiguous bytes already read.
 * @param[in] capacity VAULT_CHUNK or VAULT_BLOCK.
 * @param[out] out Copied block, possibly empty at EOF.
 * @return DOWNLOAD_OK, DOWNLOAD_TICKET if not live for this owner, DOWNLOAD_INVALID on
 *         bad arguments, or the access, metadata or read error. Failure advances no offset.
 */
DownloadOutcome download_core_fetch(Vault *vault, const Principal *principal, const char *token,
                                    uint32_t offset, size_t capacity, DownloadBlock *out);

/**
 * @brief Confirm a complete transfer once, or verify a retained receipt on replay.
 * @param[in] vault Worker's public vault.
 * @param[in] principal Owner of the ticket or receipt.
 * @param[in] token NUL-terminated ticket from download_core_open.
 * @param[in] digest Supplied SHA-256 and parse status.
 * @param[out] out Confirmed file number.
 * @return DOWNLOAD_OK on confirmation, DOWNLOAD_TICKET on unverifiable replay,
 *         DOWNLOAD_INVALID for invalid input or incomplete data, or an access/storage error.
 * @warning DOWNLOAD_STORAGE can follow a durable append. Retry with the same token.
 *          The live ticket remembers the append until consumed, aborted or expired.
 *          After restart, replay requires a retained receipt and a matching readable file.
 */
DownloadOutcome download_core_finish(Vault *vault, const Principal *principal, const char *token,
                                     const DownloadDigest *digest, DownloadCompleted *out);

/**
 * @brief Discard only this subject's live ticket. Never remove a durable receipt.
 * @param[in] principal Trusted identity with read access.
 * @param[in] token NUL-terminated ticket.
 * @return DOWNLOAD_OK even if absent, DOWNLOAD_INVALID for bad syntax or an access error.
 */
DownloadOutcome download_core_abort(const Principal *principal, const char *token);

/**
 * @brief Scan up to 256 receipts newest first. A filtered page may be empty with a next cursor.
 * @param[in] principal Trusted identity with CAP_VAULT_MANAGE.
 * @param[in] file File number or zero for all.
 * @param[in] cursor Zero to start, otherwise the previous page's next value.
 * @param[out] out Up to eight rows. A zero next value marks the end.
 * @return DOWNLOAD_OK, DOWNLOAD_INVALID, DOWNLOAD_DENIED or DOWNLOAD_STORAGE.
 */
DownloadOutcome download_core_history(const Principal *principal, uint32_t file, uint32_t cursor,
                                      DownloadHistory *out);

/**
 * @brief List visible completion counts in file order. Managers also see historical counts
 *        for missing or denied files with receipts.
 * @param[in] vault Worker's public vault.
 * @param[in] principal Trusted identity for visibility checks.
 * @param[in] file File number or zero for a page.
 * @param[in] cursor First file to consider (zero starts at one). Ignored for a single file.
 * @param[out] out Up to eight rows. A nonzero next value identifies the next eligible file.
 * @return DOWNLOAD_OK, an argument or identity error, or a repository or vault error.
 */
DownloadOutcome download_core_stats(Vault *vault, const Principal *principal, uint32_t file,
                                    uint32_t cursor, DownloadStats *out);
#endif
