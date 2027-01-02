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

/** @brief Result of checking one payload path. */
typedef enum {
    PAYLOAD_ERROR = -1, /**< Invalid path or failed measurement. */
    PAYLOAD_ABSENT = 0, /**< Name not found. */
    PAYLOAD_PRESENT = 1 /**< Successfully measured regular file. */
} VaultPayloadStatus;

/** @brief Descriptor acquired for final verification. */
typedef struct {
    int fd;     /**< Owned read/write descriptor. */
    int staged; /**< Set when verifying an existing final file on retry. */
} VaultUploadSource;

/** @brief Partial upload opened for a checked resume. */
typedef struct {
    int fd;        /**< Owned read/write descriptor. */
    uint32_t size; /**< Measured bytes within the reservation. */
} VaultUploadPart;

/** @brief Directory creation policy. */
typedef enum {
    VAULT_ROOT_OPEN,      /**< Require an existing root. */
    VAULT_ROOT_INITIALIZE /**< Allow creation of a missing root. */
} VaultRootMode;

/** @brief Validate the root itself without opening the index.
 * @param[in] path Borrowed root path.
 * @param[in] mode Only initialization may create a directory.
 * @return VAULT_OK for a usable directory, VAULT_STORAGE on creation failure
 * other than an existing name, VAULT_INVALID on failed validation.
 */
VaultResult vault_prepare_root(const char *path, VaultRootMode mode);

/** @brief Sync directory changes while the caller holds any required lock.
 * @param[in] path Borrowed, validated vault root.
 * @return Nonzero on success. Windows preserves its existing no-op success.
 */
int vault_sync_root(const char *path);

/** @brief Open a regular file, rejecting final symlinks or detected reparse points.
 * @param[in] path Borrowed path. POSIX index operations use the storage backend.
 * @param[in] flags Platform open flags for the operation.
 * @return Owned descriptor on success, or -1 on failure. Close via vault_close_fd.
 */
int vault_open_regular(const char *path, int flags);

/** @brief Measure before applying reservation limits.
 * @param[in] fd Borrowed descriptor.
 * @param[out] size Full byte length on success only.
 * @return VAULT_OK on success, VAULT_STORAGE on stat failure, VAULT_INVALID for negative size.
 */
VaultResult vault_measure_payload(int fd, uint64_t *size);

/** @brief Compare the full file size to the required length.
 * @param[in] fd Borrowed descriptor.
 * @param[in] expected Exact byte length.
 * @return VAULT_OK for a match, VAULT_INVALID for wrong length, VAULT_STORAGE for stat failure.
 */
VaultResult vault_check_payload_length(int fd, uint32_t expected);

/** @brief Open the final name for reading.
 * @param[in] root Validated vault root.
 * @param[in] id Validated file number.
 * @param[in] expected_size Borrowed length or NULL when the copy stream checks it later.
 * @return Owned descriptor on success, or -1 on open or length check failure.
 */
int vault_open_payload(const char *root, uint32_t id, const uint32_t *expected_size);

/** @brief Create a new numbered file exclusively for import or copy.
 * @param[in] root Validated vault root.
 * @param[in] id File number allocated under the index lock.
 * @return Owned write descriptor on success, or -1 on failure.
 */
int vault_create_payload(const char *root, uint32_t id);

/** @brief Link a verified part to the final name without replacing an existing file.
 * @param[in] root Validated vault root. The caller must sync the directory.
 * @param[in] id Reserved file number.
 * @return Nonzero on success, zero on path or link failure.
 */
int vault_link_upload(const char *root, uint32_t id);

/** @brief Remove a regular payload under the index lock.
 * @param[in] root Validated vault root. The caller controls removal order and directory sync.
 * @param[in] id Validated file number.
 * @param[in] kind Name to remove.
 * @return Nonzero after removal or on an already absent file, zero on failure.
 */
int vault_remove_payload(const char *root, uint32_t id, VaultPayloadKind kind);

/** @brief Measure one path without leaving an open descriptor.
 * @param[in] path Borrowed path.
 * @param[out] size Measured bytes on success only, including zero for an empty file.
 * @return PAYLOAD_PRESENT on success, PAYLOAD_ABSENT only on ENOENT, PAYLOAD_ERROR otherwise.
 */
VaultPayloadStatus vault_file_size(const char *path, uint64_t *size);

/** @brief Resolve and measure a numbered file.
 * @param[in] root Validated root.
 * @param[in] id File number.
 * @param[in] kind Name to inspect.
 * @param[out] file Complete path if construction succeeds, even on absence.
 * @param[out] size Measured bytes only for a present regular file.
 * @return PAYLOAD_PRESENT, PAYLOAD_ABSENT or PAYLOAD_ERROR on path or measurement failure.
 */
VaultPayloadStatus vault_payload_size(const char *root, uint32_t id, VaultPayloadKind kind,
                                      char file[VAULT_PATH_CAPACITY], uint64_t *size);

/** @brief Report the staged or partial length, preferring the final name.
 * @param[in] root Validated vault root.
 * @param[in] id Reserved file number.
 * @param[in] reserved Maximum length in bytes.
 * @param[out] size Measured bytes or zero for two absent names. No file is created.
 * @return VAULT_OK on success. VAULT_STORAGE on probe failure or excess length leaves size unchanged.
 */
VaultResult vault_upload_received(const char *root, uint32_t id, uint32_t reserved, uint32_t *size);

/** @brief Acquire a resumable part, creating it if missing.
 * @param[in] root Validated vault root.
 * @param[in] id Active reservation number.
 * @param[in] reserved Maximum length in bytes.
 * @param[out] part Owned descriptor and checked length. Unchanged on failure.
 * @return VAULT_OK on success, VAULT_INVALID for a staged file,
 * VAULT_STORAGE on probe, open or length failure.
 */
VaultResult vault_open_upload_part(const char *root, uint32_t id, uint32_t reserved,
                                   VaultUploadPart *part);

/** @brief Acquire a staged file or its partial source for later verification.
 * @param[in] root Validated vault root.
 * @param[in] id Active reservation number.
 * @param[in] reserved Only a zero-byte reservation may create a missing part.
 * @param[out] source Owned descriptor and name selection. Unchanged on failure.
 * @return VAULT_OK on success, VAULT_STORAGE on probe or open failure.
 */
VaultResult vault_open_upload_finish(const char *root, uint32_t id, uint32_t reserved,
                                     VaultUploadSource *source);

#endif
