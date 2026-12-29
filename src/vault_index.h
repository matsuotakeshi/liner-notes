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

struct Vault {
    char root[VAULT_ROOT_CAPACITY];
    uint32_t last;
    VaultCatalog catalog;
    VaultPayloadGuard guard;
    int64_t loaded;
    int broken;
    uint32_t event_count;
    DbIndex events_db;
    DbIndex files_db;
    VaultActiveUploads active;
    VaultQuota quota;
};

/** Open, lock and replay committed records. On success the caller owns the
 * descriptor until close. On failure leave *out unchanged. A failed replay
 * invalidates the handle, unlike failure to open or acquire the lock.
 */
VaultResult vault_index_begin(Vault *v, int *out);

/** Borrow cache cells under the lock. Pass a validated file ID or zero-based
 * event position. Copy anything needed across further lookups or writes.
 */
const VaultFileState *vault_index_file(Vault *v, uint32_t id);
const VaultEvent *vault_index_event(Vault *v, uint32_t position);

/* Iterate [first, end) under the index lock. For sparse ranges the A and R
 * audit records are a sorted index of every assigned ID. Replay normalizes
 * entry tags and accepts each new ID only once, in increasing order.
 * Read current state and permissions separately. Never retain a borrowed cell.
 */
typedef struct {
    uint32_t first;
    uint32_t end;
    uint32_t event;
    int sparse;
} VaultFileRange;

/** Choose direct numeric slots or sorted registration events under the lock. */
VaultFileRange vault_index_range(const Vault *v, uint32_t first, uint32_t end);

/** Return the next candidate ID. Dense ranges can include gaps. Stop at zero
 * return, which leaves the caller's ID unchanged.
 */
int vault_index_next_id(Vault *v, VaultFileRange *range, uint32_t *id);

/** Account for active uploads before reserving additional live events. */
int vault_index_has_room(const Vault *v, size_t additional);

/** Check live publisher and global slots before borrowing a file cell. */
int vault_index_can_reserve(Vault *v, const char *publisher);

/** Write the format header to a new index. The caller syncs and closes it. */
int vault_index_write_header(int fd);

/* Keep the actor and timestamp together. The actor is borrowed only for
 * this write or one group of guide fragments, never retained in the index. */
typedef struct {
    const char *actor;
    uint64_t at;
} VaultEventOrigin;

/** Append under the live index lock or to an exclusive offline copy.
 * Each call borrows fd and its input, checks the guard and remaining space,
 * writes and syncs the sealed row, then applies it. Discard a broken handle.
 */
VaultResult vault_index_append_entry(Vault *v, int fd, const VaultEntry *entry,
                                     VaultEntryKind kind);
VaultResult vault_index_append_event(Vault *v, int fd, char kind, uint32_t id,
                                     VaultEventOrigin origin, const char *text);

/** Write a complete guide sequence. Any failure invalidates the live handle.
 * On snapshot failure the caller must discard the partial destination.
 */
VaultResult vault_index_append_guide(Vault *v, int fd, uint32_t id, VaultEventOrigin origin,
                                     const char *value, VaultGuideFormat format);

#endif
