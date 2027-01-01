#ifndef CATALOG_CORE_H
#define CATALOG_CORE_H
#include "catalog.h"

/**
 * @file
 * @brief Worker-only board management with per-operation identity checks.
 *
 * The session supplies the actor. Core checks storage health, membership,
 * revocation and current permissions. Calls borrow inputs and copy results
 * into separate caller-owned storage. They do not change the terminal UI,
 * session selection or credentials.
 */

/** @brief Session identity supplied by the trusted worker request. */
typedef struct {
    uint32_t user;  /**< Authenticated member ID. */
    uint32_t epoch; /**< Authentication epoch checked for revocation. */
} CatalogActor;

/** @brief Result shared by catalog and board policy services. */
typedef enum {
    CATALOG_CORE_OK,
    CATALOG_CORE_LOGIN_REQUIRED,
    CATALOG_CORE_REVOKED,
    CATALOG_CORE_MEMBER_STORAGE,
    CATALOG_CORE_MODERATION_STORAGE,
    CATALOG_CORE_POLICY_STORAGE,
    CATALOG_CORE_STORAGE,
    CATALOG_CORE_DENIED,
    CATALOG_CORE_INVALID,
    CATALOG_CORE_CURSOR,
    CATALOG_CORE_NOT_EMPTY,
    CATALOG_CORE_INFO_LIMIT,
    CATALOG_CORE_BUFFER
} CatalogOutcome;

/**
 * @brief Recheck station administrator authority.
 * @param[in] actor Session identity.
 * @return CATALOG_CORE_OK for an active administrator, otherwise a storage,
 *         authentication or permission error.
 */
CatalogOutcome catalog_core_admin(const CatalogActor *actor);

/**
 * @brief Check management authority on the actual target board.
 * @param[in] actor Session identity.
 * @param[in] board Target board ID.
 * @return CATALOG_CORE_OK for an authorized manager, otherwise the failure reason.
 */
CatalogOutcome catalog_core_manage(const CatalogActor *actor, uint32_t board);

/**
 * @brief Read a board's configuration after checking management authority.
 * @param[in] actor Session identity.
 * @param[in] board Target board ID.
 * @param[out] out Independent settings snapshot, cleared on failure.
 * @return CATALOG_CORE_OK on success, otherwise the failure reason.
 */
CatalogOutcome catalog_core_info(const CatalogActor *actor, uint32_t board, CatalogConfig *out);

/**
 * @brief Validate and journal a six-field board specification in its original spelling.
 * For delegated managers an existing board requires authority in its old scope.
 * Creation and moves also require authority over the proposed parent.
 * @param[in] actor Session identity.
 * @param[in] specification Declarative text including a NUL within CATALOG_SPEC_CAPACITY.
 * @param[out] out_id Updated board ID on success, zero on failure.
 * @return CATALOG_CORE_OK on success. Invalid specifications and insufficient
 *         delegated scope both yield CATALOG_CORE_INVALID. Identity and storage
 *         failures retain their specific outcomes.
 */
CatalogOutcome catalog_core_update(const CatalogActor *actor, const char *specification,
                                   uint32_t *out_id);

/**
 * @brief List managed boards by ID, including inherited management authority.
 * @param[in] actor Session identity.
 * @param[out] out Assignments with user zero for no direct assignment. Cleared on failure.
 * @return CATALOG_CORE_OK even when no boards are managed, otherwise the failure reason.
 */
CatalogOutcome catalog_core_roles(const CatalogActor *actor, CatalogRoles *out);

/** @brief Page scan bound. Filtered candidates count against it even without an output row. */
enum { CATALOG_HISTORY_SCAN_LIMIT = 256 };

/**
 * @brief Read descending change history with a separate access check on each record.
 * @param[in] actor Session identity.
 * @param[in] current_board Board requiring SIGOP authority for a non-administrator
 *            to enter history. Records may refer to other managed boards.
 * @param[in] cursor Zero for newest, otherwise the prior page's next value.
 *            For nonzero input the first candidate sequence is cursor minus one.
 * @param[out] out Up to eight rows from at most 256 candidates, cleared on failure.
 *             Only next equal to zero signals the end. An empty page can continue.
 * @return CATALOG_CORE_OK on success, CATALOG_CORE_CURSOR for a position beyond
 *         the journal, or the authentication, authorization or storage failure.
 */
CatalogOutcome catalog_core_history(const CatalogActor *actor, uint32_t current_board,
                                    uint32_t cursor, CatalogHistory *out);
#endif
