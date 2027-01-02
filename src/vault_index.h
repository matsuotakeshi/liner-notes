#ifndef LINER_VAULT_INDEX_H
#define LINER_VAULT_INDEX_H

/** @file
 * @brief Private vault handle and locked journal operations.
 *
 * The public vault.h keeps the handle opaque. One caller owns each handle.
 * Access rules and payload publication stay outside the journal.
 */
#include "db_index.h"
#include "vault_catalog.h"
#include "vault_file_state.h"
#include "vault_paths.h"
#include "vault_payload.h"
#include "vault_record.h"

/** @brief Private state of one live vault or an exclusive offline projection. */
struct Vault {
    char root[VAULT_ROOT_CAPACITY]; /**< Live directory name copied on open. */
    uint32_t last;                  /**< Highest assigned file ID, including reservations. */
    VaultCatalog catalog;           /**< Policies and board metadata from accepted records. */
    VaultPayloadGuard guard;        /**< Write check with caller-owned context. */
    int64_t loaded;                 /**< Byte offset after the last accepted record or header. */
    int broken;           /**< Discard this handle if replay or publication left uncertain state. */
    uint32_t event_count; /**< Number of accepted events. */
    DbIndex events_db;    /**< Owned event cache, keyed by zero-based position. */
    DbIndex files_db;     /**< Owned file cache, keyed by persistent ID. */
    VaultActiveUploads active; /**< Pending reservations with room for their outcomes. */
    VaultQuota quota;          /**< Limits for new writes, independent of historical replay. */
};

/** @brief Open, lock and replay committed additions before handing over the descriptor.
 * @param[in,out] v Borrowed live handle. Failed replay invalidates it, open or lock failure does not.
 * @param[out] out Required storage. On success close the locked descriptor once with vault_close_fd.
 * @return VAULT_OK on transfer, VAULT_BUSY for lock failure, otherwise VAULT_STORAGE.
 * All failures leave the caller's output unchanged.
 */
VaultResult vault_index_begin(Vault *v, int *out);

/** @brief Look up a file under the index lock.
 * @param[in,out] v Borrowed handle whose file cache may evict earlier cells.
 * @param[in] id Validated persistent file ID. The slot may be empty.
 * @return Borrowed cell. Copy needed state before another lookup, write or unlock.
 */
const VaultFileState *vault_index_file(Vault *v, uint32_t id);

/** @brief Look up a journal event under the index lock.
 * @param[in,out] v Borrowed handle whose event cache may evict earlier cells.
 * @param[in] position Zero-based position below the current event count.
 * @return Borrowed cell. Copy needed state before another lookup, write or unlock.
 */
const VaultEvent *vault_index_event(Vault *v, uint32_t position);

/** @brief Numeric range or scan of ordered registration events under one lock.
 * Replay accepts each new ID once, in increasing order. The cursor retains no cells.
 */
typedef struct {
    uint32_t first; /**< Inclusive lower bound or next dense slot. */
    uint32_t end;   /**< Exclusive upper bound. */
    uint32_t event; /**< Next audit position on the sparse path. */
    int sparse;     /**< Nonzero to scan registrations instead of numeric slots. */
} VaultFileRange;

/** @brief Select direct slots or sorted registration events for a locked scan.
 * @param[in] v Borrowed handle with the current event count.
 * @param[in] first Inclusive initial candidate.
 * @param[in] end Exclusive limit. No candidates if at or below first.
 * @return Caller-owned cursor for this lock interval.
 */
VaultFileRange vault_index_range(const Vault *v, uint32_t first, uint32_t end);

/** @brief Advance to a candidate. Check current state and permissions separately.
 * @param[in,out] v Same locked handle. The scan can evict event cells.
 * @param[in,out] range Caller-owned cursor from vault_index_range.
 * @param[out] id Next candidate on success. Dense ranges can include gaps.
 * @return One on success. Stop at zero, which leaves the output unchanged.
 */
int vault_index_next_id(Vault *v, VaultFileRange *range, uint32_t *id);

/** @brief Check event capacity without consuming it.
 * @param[in] v Borrowed locked handle or exclusive copy.
 * @param[in] additional Extra slots beyond the outcomes already reserved.
 * @return Nonzero if the additional events fit.
 */
int vault_index_has_room(const Vault *v, size_t additional);

/** @brief Check live publisher and global slots before borrowing a file cell.
 * @param[in,out] v Locked handle. Counting reservations can evict file cells.
 * @param[in] publisher Borrowed validated subject.
 * @return Nonzero if a slot is available. Check event and byte quotas separately.
 */
int vault_index_can_reserve(Vault *v, const char *publisher);

/** @brief Write the format header at the start of a new index.
 * @param[in] fd Borrowed writable descriptor. The caller syncs and closes it.
 * @return Nonzero if the complete header was written.
 */
int vault_index_write_header(int fd);

/** @brief Attribution for one record or a complete group of guide fragments. */
typedef struct {
    const char *actor; /**< Borrowed through the operation. Only the text is copied. */
    uint64_t at;       /**< Timestamp recorded with this actor. */
} VaultEventOrigin;

/** @brief Seal, write, sync and apply an entry under the live lock or to an exclusive copy.
 * @param[in,out] v Destination handle. Discard on storage failure.
 * @param[in] fd Borrowed destination descriptor. The caller closes it.
 * @param[in] entry Borrowed validated registration or reservation.
 * @param[in] kind Journal entry action matching the supplied data.
 * @return VAULT_OK on success, VAULT_DENIED or VAULT_LIMIT before writing, else VAULT_STORAGE.
 */
VaultResult vault_index_append_entry(Vault *v, int fd, const VaultEntry *entry,
                                     VaultEntryKind kind);

/** @brief Seal, write, sync and apply one event under the live lock or to an exclusive copy.
 * @param[in,out] v Destination handle. Discard on storage failure.
 * @param[in] fd Borrowed destination descriptor. The caller closes it.
 * @param[in] kind Validated event code.
 * @param[in] id Target identifier as defined for this event code.
 * @param[in] origin Actor and timestamp for this call.
 * @param[in] text Borrowed validated payload within the event text limit.
 * @return VAULT_OK on success, VAULT_DENIED or VAULT_LIMIT before writing, else VAULT_STORAGE.
 */
VaultResult vault_index_append_event(Vault *v, int fd, char kind, uint32_t id,
                                     VaultEventOrigin origin, const char *text);

/** @brief Write the length, fragments and commit under a single lock and timestamp.
 * @param[in,out] v Destination handle. Any failure invalidates the live handle.
 * @param[in] fd Borrowed destination descriptor. The caller closes it.
 * @param[in] id Target board identifier.
 * @param[in] origin Actor and timestamp shared by the entire sequence.
 * @param[in] value Borrowed, validated guide text.
 * @param[in] format Live or offline snapshot encoding. Discard any failed snapshot.
 * @return VAULT_OK after commit. VAULT_DENIED, VAULT_LIMIT or VAULT_STORAGE may leave a prefix.
 */
VaultResult vault_index_append_guide(Vault *v, int fd, uint32_t id, VaultEventOrigin origin,
                                     const char *value, VaultGuideFormat format);

#endif
