#ifndef LINER_BATCH_CORE_H
#define LINER_BATCH_CORE_H

/** @file
 * @brief Session-local batch selection, download receipts and copy progress.
 *
 * Zero-initialize or reset each selection before use. The caller controls access,
 * storage and transfer operations. Borrowed pointers are valid for one call.
 */
#include "app_limits.h"
#include <stddef.h>
#include <stdint.h>

/** Maximum copy destination length in bytes, excluding the terminator. */
enum { BATCH_PATH_MAX = VAULT_CATEGORY_BYTES };

/** Receipt flags and sizes move with the selected files when a slot is removed. */
typedef struct {
    uint32_t ids[BATCH_CAPACITY];         /**< File IDs in selection order. */
    uint32_t sizes[BATCH_CAPACITY];       /**< Display sizes in bytes, initially zero. */
    unsigned char done[BATCH_CAPACITY];   /**< Download receipts by slot. */
    unsigned char copied[BATCH_CAPACITY]; /**< Copy receipts for the remembered path. */
    unsigned count;                       /**< Number of selected files. */
    unsigned copy_at;                     /**< Current copy slot, or count at the end. */
    char copy_path[BATCH_PATH_MAX + 1];   /**< Remembered destination, initially empty. */
} BatchSelection;

/** Ordered IDs passed by value without receipt or destination state. */
typedef struct {
    uint32_t ids[BATCH_CAPACITY]; /**< Storage for the first BATCH_CAPACITY entries. */
    unsigned count;               /**< Reported number of entries. */
} BatchIds;

/**
 * @brief Clear all selections, receipts, sizes and the remembered copy destination.
 * @param[out] b Session-owned selection to initialize or reuse.
 */
void batch_reset(BatchSelection *b);

/**
 * @brief Append a file without changing existing entries or their metadata.
 * @param[in,out] b Initialized session selection.
 * @param[in] id Nonzero file ID.
 * @param[in] limit Maximum entries for a new insertion, capped at BATCH_CAPACITY.
 * @return 1 for an insertion or an existing ID, 0 for zero ID or no space.
 */
int batch_add(BatchSelection *b, uint32_t id, unsigned limit);

/**
 * @brief Record an authorized detail result without changing existing receipts.
 * @param[in,out] b Selection to extend or refresh at the first matching slot.
 * @param[in] id Nonzero file ID.
 * @param[in] limit Insertion limit as in batch_add. Existing entries may still be updated.
 * @param[in] bytes Display size in bytes. Transfer checks remain the caller's responsibility.
 * @return 1 for an insertion or update, 0 if rejected with no change.
 */
int batch_add_sized(BatchSelection *b, uint32_t id, unsigned limit, uint32_t bytes);

/**
 * @brief Remove the first match, shifting sizes and both receipt sets with the IDs.
 * @param[in,out] b Selection whose copy cursor follows the remaining entries.
 * @param[in] id File ID to remove. An absent ID leaves the selection unchanged.
 */
void batch_remove(BatchSelection *b, uint32_t id);

/**
 * @brief Replace entries and clear sizes, receipts and copy position. Keep the destination.
 * @param[in,out] b Session selection.
 * @param[in] ids Borrowed list of valid IDs. Copy up to BATCH_CAPACITY in order, including repeats.
 */
void batch_replace(BatchSelection *b, const BatchIds *ids);

/**
 * @brief Apply one confirmed download receipt to all matching slots.
 * @param[in,out] b Session selection. Copy receipts are independent.
 * @param[in] id Downloaded file ID, ignored if absent.
 */
void batch_downloaded(BatchSelection *b, uint32_t id);

/**
 * @brief Take a snapshot of the selected IDs.
 * @param[in] b Borrowed session selection.
 * @param[in] pending_only Nonzero to omit downloaded entries, regardless of copy status.
 * @return Independent list in selection order.
 */
BatchIds batch_ids(const BatchSelection *b, int pending_only);

/**
 * @brief Combine transport success with download receipts.
 * @param[in] b Selection to check. An empty selection has no pending downloads.
 * @param[in] transfer_ok Nonzero for a successful transfer.
 * @return 1 only if the transfer succeeded and no download is pending, otherwise 0.
 */
int batch_download_complete(const BatchSelection *b, int transfer_ok);

/**
 * @brief Resume a copy or clear only copy receipts when the destination changes.
 * @param[in,out] b Session selection. The caller authorizes each actual copy.
 * @param[in] path Borrowed nonempty single line of at most BATCH_PATH_MAX bytes.
 * @param[out] id Next file ID, or zero on completion or rejection.
 * @return 1 for a pending copy, 0 if all copied, -1 for an invalid path or empty selection.
 */
int batch_copy_begin(BatchSelection *b, const char *path, uint32_t *id);

/**
 * @brief Acknowledge the current copy only after a successful worker receipt.
 * @param[in,out] b Selection positioned by batch_copy_begin or a previous successful copy.
 *                  On failure skip this call so the same item remains retryable.
 * @return Next file ID, or zero when no copy remains.
 */
uint32_t batch_copy_complete(BatchSelection *b);
#endif
