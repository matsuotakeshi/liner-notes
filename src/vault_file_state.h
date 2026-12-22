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
#endif
