/**
 * @file vault_file_state.h
 * @brief Private, in-memory projection of a file and its upload reservation.
 */
#ifndef LINER_VAULT_FILE_STATE_H
#define LINER_VAULT_FILE_STATE_H

#include "vault_types.h"

typedef struct {
    VaultEntry entry, upload;
    unsigned char state, hidden, deleted;
    char protocol[VAULT_PROTOCOL_BYTES + 1];
} VaultFileState;

/* Replay appends increasing IDs. An outcome removes only its own slot.
 * Never retain a pointer into the repository's file cache here. */
typedef struct {
    uint32_t ids[VAULT_UPLOADS];
    unsigned count;
} VaultActiveUploads;

/**
 * @brief Apply a publication, reservation or legacy hide to a single cache row.
 * @param[in,out] file Borrowed row for entry->id, after all other lookups.
 * @param[in,out] active Ordered reservations. Only a new reservation consumes a slot.
 * @param[in,out] entry Decoded scratch value. A legacy hide restores its omitted category here.
 * @param[in,out] event Normalized action A, R or D and file ID, with audit fields initially empty.
 * @return One on success. Failure leaves the row and reservations unchanged.
 * The caller checks increasing registration IDs, journal space and per-subject limits.
 */
int vault_file_apply_entry(VaultFileState *file, VaultActiveUploads *active, VaultEntry *entry,
                           VaultEvent *event);

/** Check the length of a NUL-terminated label. Callers validate the character set. */
int vault_protocol_fits(const char *label);

/**
 * @brief Apply one decoded file change and fill its audit record.
 * @param[in,out] file Borrowed cache row for event->file, valid until the next lookup.
 * @param[in,out] active Ordered reservations in the same locked index.
 * @param[in,out] event Validated by vault_record_read_file_event, with before initially empty.
 * @return One on success. A rejected transition leaves the file and slots unchanged.
 */
int vault_file_apply_event(VaultFileState *file, VaultActiveUploads *active, VaultEvent *event);

/** File state to reproduce during offline compaction. A zero action omits
 * the corresponding event. The protocol and changed owner borrow strings
 * from the locked source row and are NULL when no event is needed.
 */
typedef struct {
    VaultEntry registration;
    int reservation;
    const char *protocol;
    char outcome;
    uint64_t outcome_time;
    const char *owner;
    int ascii;
    char visibility;
} VaultFileSnapshot;

/** Project a valid file row into a registration and its subsequent changes.
 * Return zero for a gap without modifying out. Consume the snapshot before
 * another source lookup or unlock. Only the destination index may change.
 */
int vault_file_snapshot(const VaultFileState *file, VaultFileSnapshot *out);

#endif
