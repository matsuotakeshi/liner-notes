#ifndef BOARD_TOPOLOGY_CORE_H
#define BOARD_TOPOLOGY_CORE_H
#include "catalog_core.h"

/**
 * @file
 * @brief Board deletion, article moves and quota checks on the serialized worker.
 *
 * Mutations recheck authority from session identity. The caller owns confirmation,
 * board selection and wire messages. Moves preserve article IDs and signed provenance.
 */

/** @brief Admission, storage or completion status for one board operation. */
typedef enum {
    TOPOLOGY_OK,
    TOPOLOGY_DENIED,
    TOPOLOGY_REVOKED,
    TOPOLOGY_MEMBER_STORAGE,
    TOPOLOGY_MODERATION_STORAGE,
    TOPOLOGY_POLICY_STORAGE,
    TOPOLOGY_CATALOG_STORAGE,
    TOPOLOGY_EXTRAS_STORAGE,
    TOPOLOGY_SETTINGS_STORAGE,
    TOPOLOGY_INVALID,
    TOPOLOGY_NOT_EMPTY,
    TOPOLOGY_MOVE_TARGET,
    TOPOLOGY_FULL
} BoardTopologyOutcome;

/**
 * @brief Delete an empty board or commit a plan to remove a subtree.
 *
 * Empty deletion checks source management before preparation and then checks
 * station administrator rights. A cascade requires those rights before
 * preparation. A failed replay can leave committed work for startup.
 * @param[in] actor Trusted session identity and authentication epoch.
 * @param[in] board Board ID. Board 1 is protected in both modes.
 * @param[in] cascade Zero requires no children or articles, including withdrawn
 *                    articles. Nonzero includes the board and its descendants.
 * @return TOPOLOGY_OK on completion or the rejection or storage reason.
 */
BoardTopologyOutcome board_topology_delete(const CatalogActor *actor, uint32_t board, int cascade);

/**
 * @brief Move a thread or reply branch after checking ancestry and destination quota.
 * @param[in] actor Trusted identity requiring source management and station admin rights.
 * @param[in] from Source board ID.
 * @param[in] root Article ID in the source board.
 * @param[in] to Distinct destination board ID that does not designate a menu.
 * @param[in] branch Nonzero selects the subtree at root. Zero requires a thread root.
 * @return TOPOLOGY_OK on completion, TOPOLOGY_FULL for insufficient quota,
 *         or the authority, target or storage error.
 */
BoardTopologyOutcome board_topology_move(const CatalogActor *actor, uint32_t from, uint32_t root,
                                         uint32_t to, int branch);

/**
 * @brief Check available quota without mutating state or authorizing a read.
 *
 * Hidden articles consume quota. Withdrawn articles do not. A zero policy
 * limit leaves that dimension unrestricted.
 * @param[in] board Destination board ID supplied by the worker.
 * @param[in] extra_count Proposed additional live articles.
 * @param[in] extra_bytes Proposed additional body bytes.
 * @return 1 if both limits allow the addition, 0 if full or -1 on uncertain
 *         metadata, storage failure or byte count overflow.
 */
int board_topology_capacity(uint32_t board, uint32_t extra_count, uint64_t extra_bytes);
#endif
