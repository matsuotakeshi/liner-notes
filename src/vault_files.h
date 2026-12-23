#ifndef LINER_VAULT_FILES_H
#define LINER_VAULT_FILES_H

/** @file
 * @brief Private vault file operations for validated paths.
 *
 * Callers authorize the operation and hold the index lock for numbered files.
 * A successful open transfers one descriptor to the caller. These helpers do
 * not publish a file, modify the journal or choose the caller's permissions.
 */
#include "vault_paths.h"
#include "vault_types.h"

typedef enum { PAYLOAD_ERROR = -1, PAYLOAD_ABSENT = 0, PAYLOAD_PRESENT = 1 } VaultPayloadStatus;

typedef struct {
    int fd;
    int staged; /**< Set when verifying an existing final file on retry. */
} VaultUploadSource;

typedef struct {
    int fd;
    uint32_t size;
} VaultUploadPart;

typedef enum { VAULT_ROOT_OPEN, VAULT_ROOT_INITIALIZE } VaultRootMode;

/** Check the borrowed root path without opening its index. Only initialization
 * may create the directory. Reject a missing path, non-directory or final link.
 * Return STORAGE for a failed creation other than an existing name.
 */
VaultResult vault_prepare_root(const char *path, VaultRootMode mode);

/** Sync a validated root after a directory change. Return nonzero on success.
 * Windows retains its existing no-op. The caller owns the index lock, if any.
 */
int vault_sync_root(const char *path);

/** Open a regular file with the supplied flags, or return -1. The index
 * uses the storage backend on POSIX. Reject final symlinks and detected reparse points. */
int vault_open_regular(const char *path, int flags);

/** Borrow fd. Set size only on success, before applying any reservation limit. */
VaultResult vault_measure_payload(int fd, uint64_t *size);

/** Borrow fd. Distinguish wrong length (INVALID) from failed measurement (STORAGE). */
VaultResult vault_check_payload_length(int fd, uint32_t expected);

/** Open the numbered payload for reading, or return -1. Pass NULL for a copy
 * whose length is checked later in the guarded stream. */
int vault_open_payload(const char *root, uint32_t id, const uint32_t *expected_size);

/** Exclusively create a numbered file for import or copy. Return -1 on failure. */
int vault_create_payload(const char *root, uint32_t id);

/** Link the verified partial file to its final name without replacing an
 * existing file. The caller retains responsibility for directory sync. */
int vault_link_upload(const char *root, uint32_t id);

/** Remove one regular numbered file. Absence succeeds for retries. The
 * caller controls removal order and directory sync under the index lock. */
int vault_remove_payload(const char *root, uint32_t id, VaultPayloadKind kind);

/** Only ENOENT means absent. Set size only for a present file, including an empty one. */
VaultPayloadStatus vault_file_size(const char *path, uint64_t *size);

/** As above for a numbered payload. On successful path construction file
 * holds the resolved name even when the payload is absent. */
VaultPayloadStatus vault_payload_size(const char *root, uint32_t id, VaultPayloadKind kind,
                                      char file[VAULT_PATH_CAPACITY], uint64_t *size);

/** Report bytes on disk without creating a part. Both names absent means zero.
 * Leave size unchanged on error, including a payload larger than reserved. */
VaultResult vault_upload_received(const char *root, uint32_t id, uint32_t reserved, uint32_t *size);

/** Open or create a resumable part. Reject staged files. Use part only on success. */
VaultResult vault_open_upload_part(const char *root, uint32_t id, uint32_t reserved,
                                   VaultUploadPart *part);

/** Open a staged file or its partial source for final verification. Only an empty
 * reservation can create a missing part. Only success transfers an open descriptor. */
VaultResult vault_open_upload_finish(const char *root, uint32_t id, uint32_t reserved,
                                     VaultUploadSource *source);

#endif
