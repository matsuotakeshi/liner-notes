/** @file
 * @brief Synchronous, protocol-neutral vault requests. No sockets or account lookups.
 */
#ifndef TRANSFER_H
#define TRANSFER_H

#include "vault_types.h"

/** @brief One operation per freshly resolved principal, including final publication. */
typedef enum {
    TRANSFER_INFO,   /**< Read published metadata. */
    TRANSFER_READ,   /**< Read one payload block. */
    TRANSFER_START,  /**< Reserve an upload. */
    TRANSFER_WRITE,  /**< Write or replay one block. */
    TRANSFER_STATUS, /**< Inspect an upload. */
    TRANSFER_FINISH, /**< Verify and publish the upload. */
    TRANSFER_CANCEL, /**< Cancel a reservation. */
    TRANSFER_CHECK   /**< Check the upload destination without reserving a file. */
} TransferOperation;

/** @brief Caller-owned input. Terminate all text fields used by the operation. */
typedef struct {
    TransferOperation operation; /**< Selects the fields below. */
    uint32_t id;                 /**< File or upload number for existing objects. */
    uint32_t offset;             /**< Starting byte for a read or write. */
    uint32_t size;               /**< Declared upload length in bytes for START. */
    size_t count; /**< At most VAULT_BLOCK bytes. Zero selects VAULT_CHUNK only for READ. */
    unsigned char bytes[VAULT_BLOCK];        /**< First count bytes for WRITE. */
    unsigned char sha256[32];                /**< Expected digest for START. */
    char name[128];                          /**< File name for START. */
    char description[256];                   /**< File description for START. */
    char category[VAULT_CATEGORY_BYTES + 1]; /**< Destination for START or CHECK. */
} TransferRequest;

/** @brief Caller-owned result, separate from the request. Consume only on VAULT_OK. */
typedef struct {
    VaultEntry entry;   /**< Published metadata for INFO or FINISH. */
    VaultUpload upload; /**< Copied upload state for STATUS. */
    uint32_t id;        /**< New upload number for START. */
    uint32_t received;  /**< Acknowledged upload length after WRITE, including replays. */
    size_t count;       /**< Returned bytes for READ. */
    unsigned char bytes[VAULT_BLOCK]; /**< First count bytes hold the READ payload. */
} TransferReply;

/** @brief Dispatch one request without retaining the principal or either buffer. */
typedef struct {
    void *context; /**< Borrowed backend state, passed unchanged to execute. */
    /** Return VAULT_OK with a completed reply or propagate the operation error. */
    VaultResult (*execute)(void *, const Principal *, const TransferRequest *, TransferReply *);
} TransferBackend;

/** @brief Adapt an open vault for synchronous transfers.
 * @param[in] v Borrowed vault. Keep it open for every call through the returned adapter.
 * @return Adapter by value. Its callback requires a fresh principal and separate, valid
 *         request and reply buffers. It clears the entire reply on error. This does
 *         not roll back bytes already written to storage.
 */
TransferBackend vault_transfer_backend(Vault *v);

#endif
