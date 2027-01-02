#ifndef DOWNLOAD_REPOSITORY_H
#define DOWNLOAD_REPOSITORY_H
#include "vault.h"
#include "hex_lower.h"
#include <string.h>

/**
 * @file
 * @brief Receipt journal and in-memory history owned by the serialized worker.
 * The download Core checks access and ticket state. These storage operations
 * neither authorize a caller nor manage live tickets.
 */
/** One completion with its own copy of the ticket and transfer metadata. */
typedef struct {
    char token[33];    /**< NUL-terminated ticket token. */
    char subject[80];  /**< Principal subject used to match the receipt on retry. */
    char protocol[12]; /**< Transfer protocol name or UNKNOWN for legacy rows. */
    uint32_t file;     /**< Vault file number. */
    uint32_t size;     /**< Transferred size in bytes. */
    uint64_t at;       /**< Journal timestamp preserved during retention. */
} DownloadReceipt;

/**
 * @brief Check token syntax without looking up a ticket or receipt.
 * @param[in] p Borrowed NUL-terminated string or NULL.
 * @return Nonzero for exactly 32 lowercase hexadecimal digits.
 */
static inline int download_token_valid(const char *p) {
    return hex_lower_valid_field(p, 32);
}

/**
 * @brief Close the previous journal, then open and replay downloads.dat.
 * @param[in] directory Borrowed, non-null directory name.
 * @return Nonzero after a complete replay. Failure closes the journal and
 * discards all partially decoded rows and totals without truncating the file.
 */
int download_repository_open(const char *directory);

/** @brief Close the journal and release both receipt details and per-file totals. */
void download_repository_close(void);

/**
 * @brief Check the journal state before using its history.
 * @return Nonzero when the journal is open and has not been marked broken.
 */
int download_repository_ready(void);

/**
 * @brief Count detail rows in the current in-memory history.
 * @pre The worker has checked readiness.
 * @return Number of retained receipts, excluding summary rows. Per-file totals
 * can include downloads whose detail rows have already been pruned.
 */
size_t download_repository_count(void);

/**
 * @brief Copy one retained receipt in journal order.
 * @param[in] index Zero-based position in this history, not a persistent ID.
 * @param[out] out Caller-owned copy, cleared on failure when non-null.
 * @return Zero for a null output, an unavailable journal or an invalid index.
 * Otherwise return one.
 */
int download_repository_get(size_t index, DownloadReceipt *out);

/**
 * @brief Stage a receipt and publish it in memory after a synchronized append.
 * @param[in] r Borrowed, non-null receipt with terminated strings. The journal
 * assigns the timestamp and does not modify the supplied record.
 * @return One on success, zero on validation, allocation or journal failure.
 * @post The worker must mark the live ticket recorded on success before trying
 * retention. A retention failure does not undo the append.
 */
int download_repository_append(const DownloadReceipt *r);
#endif
