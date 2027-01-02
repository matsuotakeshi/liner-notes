#ifndef LINER_BOARD_SUBSCRIPTIONS_H
#define LINER_BOARD_SUBSCRIPTIONS_H

/** @file
 * @brief Worker-only WANI and NET-COCK subscription and mode tables on the settings connection.
 */
#include "operation.h"

/** @brief Board layout overrides and per-member WANI subscriptions. */
#define WANI_SETTINGS_SCHEMA                                                                                 \
    "CREATE TABLE IF NOT EXISTS wani_board_views(board INTEGER PRIMARY KEY CHECK(board BETWEEN 0 AND 1024)," \
    "mode INTEGER NOT NULL CHECK(mode IN (1,2)));"                                                           \
    "CREATE TABLE IF NOT EXISTS wani_subscriptions(user INTEGER NOT NULL CHECK(user>0),"                     \
    "board INTEGER NOT NULL CHECK(board BETWEEN 1 AND 1024),PRIMARY KEY(user,board));"

/** @brief Independent NET-COCK input modes and subscriptions. */
#define NET_COCK_SCHEMA                                                                            \
    "CREATE TABLE IF NOT EXISTS net_cock_mode(user INTEGER PRIMARY KEY CHECK(user>0),"             \
    "mode INTEGER NOT NULL CHECK(mode IN (0,1)));"                                                 \
    "CREATE TABLE IF NOT EXISTS net_cock_subscriptions(user INTEGER NOT NULL CHECK(user>0),"       \
    "board INTEGER NOT NULL CHECK(board BETWEEN 1 AND 1024),PRIMARY KEY(user,board));"

/** @brief Select a fixed set of statements on the worker's settings connection. */
typedef enum {
    SUBSCRIPTIONS_WANI,    /**< WANI board subscriptions. */
    SUBSCRIPTIONS_NET_COCK /**< NET-COCK board subscriptions. */
} BoardSubscriptionProfile;

/** @brief Resolve a WANI layout, falling back to the site and then MultiNotes.
 * @param[in] board Readable board ID, or zero for the site default.
 * @param[out] mode Borrowed output. Use the selected layout only on success.
 * @return One on a valid result, zero on invalid stored mode or database error.
 */
int board_wani_view_get(uint32_t board, uint32_t *mode);

/** @brief Change the layout after the caller has authorized the update.
 * @param[in] board Target board ID, or zero for the site default.
 * @param[in] mode Flat or MultiNotes layout. WANI_VIEW_DEFAULT removes the override.
 * @return One on success, zero on invalid mode or database error.
 */
int board_wani_view_save(uint32_t board, int mode);

/** @brief Load a NET-COCK input mode, preserving the default for a missing row.
 * @param[in] user Authenticated member ID.
 * @param[in,out] mode Caller-supplied default. Discard the output on failure.
 * @return One for a saved mode or missing row, zero on database error.
 */
int board_net_mode_get(uint32_t user, uint32_t *mode);

/** @brief Persist the NET-COCK input mode on the worker connection.
 * @param[in] user Authenticated member ID.
 * @param[in] mode Requested setting, zero or one.
 * @param[out] saved Caller storage. Use only after successful statement finalization.
 * @return One on success, zero on invalid mode or database error.
 */
int board_net_mode_save(uint32_t user, uint32_t mode, uint32_t *saved);

/** @brief Apply one previously authorized subscription change.
 * @param[in] profile Independent subscription table.
 * @param[in] user Authenticated member ID.
 * @param[in] board Authorized board ID.
 * @param[in] subscribe Nonzero adds the board, zero removes it.
 * @return One if satisfied, including duplicate adds at capacity or absent removals.
 * Zero for an unknown profile, the 65th distinct subscription or a storage failure.
 */
int board_subscription_save(BoardSubscriptionProfile profile, uint32_t user, uint32_t board,
                            int subscribe);

/** @brief Recheck each board and omit denied entries in board ID order.
 * @param[in] profile Subscription table to read.
 * @param[in] actor Borrowed authenticated identity and current board grants.
 * @param[in,out] result Worker result. Only structured requests receive a copied scan list.
 * @return One on a complete scan. On zero, fail the operation and ignore any page,
 * including when statement finalization failed after the copy.
 */
int board_subscription_list(BoardSubscriptionProfile profile, const ArticleActor *actor,
                            BoardResult *result);

/** @brief Report whether a readable board is in the NET-COCK list.
 * @param[in] user Authenticated member ID.
 * @param[in] board Authorized board ID.
 * @param[in] entry Borrowed matching board with a terminated title.
 * @param[in,out] result Job output for ID, membership flag and title. Ignore on failure.
 * @return One for either membership state, zero on database error.
 */
int board_subscription_status(uint32_t user, uint32_t board, const ArticleBoardEntry *entry,
                              BoardResult *result);

#endif
