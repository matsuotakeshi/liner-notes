#ifndef LINER_BOARD_FEATURES_H
#define LINER_BOARD_FEATURES_H

/** @file
 * @brief Read station settings fixed at startup. Operations still enforce authorization.
 */
#include <stdint.h>

/** @brief Check whether a recognized feature was left enabled.
 * @param[in] name Borrowed case-sensitive name such as chat, mail or vault.
 * @return Nonzero for an enabled feature. Unknown names return zero.
 */
int board_feature_enabled(const char *name);

/** @brief Match an account against the configured connector for a board.
 * @param[in] board One-based board number.
 * @param[in] user Local member number claimed for the connector.
 * @return Nonzero for an exact, nonzero match on an in-range board.
 * @note This lookup neither verifies peer signatures nor authenticates a session.
 */
int board_link_enabled(uint32_t board, uint32_t user);
#endif
