#ifndef VAULT_MANAGEMENT_CORE_H
#define VAULT_MANAGEMENT_CORE_H
#include "vault.h"

/**
 * @file
 * @brief Synchronous management operations on the owning vault worker.
 *
 * Resolve a trusted Principal for each call. Never accept client capability
 * fields. Repository ACLs and live guards enforce operation-specific rights.
 * Names, subjects and ACL expressions use the vault namespace.
 * Inputs are borrowed for this call and must not alias result snapshots.
 * Terminal command parsing and prompts belong to the caller.
 */

/** @brief File operation selected by the caller. */
typedef enum {
    VAULT_FILE_DESCRIPTION,
    VAULT_FILE_RENAME,
    VAULT_FILE_OWNER,
    VAULT_FILE_ASCII,
    VAULT_FILE_CATEGORY,
    VAULT_FILE_HIDE,
    VAULT_FILE_RESTORE,
    VAULT_FILE_DELETE
} VaultFileChangeKind;

/** @brief Only the fields selected by kind are consumed. */
typedef struct {
    VaultFileChangeKind kind; /**< Repository operation. */
    const char *text;         /**< Description, new name, owner or category as applicable. */
    int ascii;                /**< Value for VAULT_FILE_ASCII. */
} VaultFileChange;

/** @brief Board metadata fields accepted by vault_manage_board(). */
typedef enum {
    VAULT_BOARD_NAME,
    VAULT_BOARD_GUIDE,
    VAULT_BOARD_SIGOP,
    VAULT_BOARD_OPTIONS
} VaultBoardField;

/** @brief Distinguish a metadata failure from a later retention failure. */
typedef struct {
    VaultResult result;   /**< Overall result including retention. */
    int retention_failed; /**< Metadata succeeded. Do not repeat the update. */
} VaultBoardUpdate;

/** @brief A grant is valid only for the matching board and password revision. */
typedef struct {
    uint32_t board;    /**< One-based vault board ID. */
    uint32_t revision; /**< Password revision at successful verification. */
} VaultBoardGrant;

/**
 * @brief Apply a single file operation under its own repository policy.
 * @param[in,out] v Worker-owned vault.
 * @param[in] p Current actor.
 * @param[in] id Persistent file ID.
 * @param[in] change Operation and its text or ASCII flag, as selected by kind.
 * @return Context error first, then VAULT_INVALID for a missing change,
 *         unknown kind or missing required text, otherwise the file operation result.
 */
VaultResult vault_manage_file(Vault *v, const Principal *p, uint32_t id,
                              const VaultFileChange *change);

/**
 * @brief Copy a file into a vault board.
 * @param[in,out] v Worker-owned vault.
 * @param[in] p Current actor.
 * @param[in] id Source file ID.
 * @param[in] destination Vault path, including the empty string for root.
 * @param[out] out New file metadata, cleared on failure.
 * @return VAULT_OK on success or the validation or copy error.
 */
VaultResult vault_manage_copy(Vault *v, const Principal *p, uint32_t id, const char *destination,
                              VaultEntry *out);

/**
 * @brief Set the board's read and upload rules together.
 * @param[in,out] v Worker-owned vault.
 * @param[in] p Current actor, checked even for an unchanged policy.
 * @param[in] name Board path.
 * @param[in] read Read ACL expression.
 * @param[in] upload Upload ACL expression.
 * @return VAULT_OK on success or the validation or policy error.
 */
VaultResult vault_manage_policy(Vault *v, const Principal *p, const char *name, const char *read,
                                const char *upload);

/**
 * @brief Update one metadata field and prune download history after an options update.
 *
 * If retention_failed is set, the metadata operation already succeeded.
 * Report the storage error without retrying the change.
 * @param[in,out] v Worker-owned vault.
 * @param[in] p Current actor.
 * @param[in] name Board path.
 * @param[in] field Display name, guide, SIGOP or options.
 * @param[in] value Field value in vault configuration syntax.
 * @return Operation status and a separate indication of retention failure.
 */
VaultBoardUpdate vault_manage_board(Vault *v, const Principal *p, const char *name,
                                    VaultBoardField field, const char *value);

/**
 * @brief Check board visibility and optionally require management rights.
 * @param[in] v Worker-owned vault.
 * @param[in] p Current actor.
 * @param[in] name Board path.
 * @param[in] for_edit Nonzero to require can_manage on the returned board.
 * @param[out] out Board snapshot, cleared even on a failed edit check.
 * @return VAULT_OK on success, VAULT_DENIED for a failed edit check,
 *         or the board lookup or validation error.
 */
VaultResult vault_manage_inspect(Vault *v, const Principal *p, const char *name, int for_edit,
                                 VaultBoard *out);

/**
 * @brief Set or remove the board password without granting session access.
 * @param[in,out] v Worker-owned vault.
 * @param[in] p Current actor.
 * @param[in] name Board path.
 * @param[in] password Borrowed password, or an empty string to remove it.
 * @return VAULT_OK on success or the validation or password update error.
 */
VaultResult vault_manage_password(Vault *v, const Principal *p, const char *name,
                                  const char *password);

/**
 * @brief Verify a board password against the current revision.
 * @param[in] v Worker-owned vault.
 * @param[in] p Current reader identity.
 * @param[in] name Board path.
 * @param[in] password Borrowed candidate password.
 * @param[out] out Board ID and revision for the caller to retain on success.
 *                 Failure clears both fields. This call does not update a session.
 * @return VAULT_OK on success or the validation, lookup or password check error.
 */
VaultResult vault_manage_unlock(Vault *v, const Principal *p, const char *name,
                                const char *password, VaultBoardGrant *out);
#endif
