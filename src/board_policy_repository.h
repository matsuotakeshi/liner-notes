#ifndef BOARD_POLICY_REPOSITORY_H
#define BOARD_POLICY_REPOSITORY_H
#include "catalog_types.h"

/** @file
 * @brief Board worker storage for policy changes and access log queries.
 *
 * The Core checks identity and board scope. Index positions refer to the
 * current worker state and may change after compaction. No session or
 * terminal state belongs to this interface.
 */

/** @brief Check access and move journals.
 * @return Nonzero if either journal is broken. Check the policy journal separately.
 */
int board_policy_repository_broken(void);

/** @brief Ensure that the article journal supports policy changes.
 * @return One for format 5 or a successful header upgrade from version 4,
 * zero if the format cannot be prepared.
 */
int board_policy_repository_prepare(void);

/** @brief Check for articles that block conversion to a menu.
 * @param board Board ID to search for in the article index.
 * @return One if any article currently belongs to this board, regardless of visibility,
 * zero otherwise.
 */
int board_policy_repository_has_articles(uint32_t board);

/** @brief Apply access log retention after a policy change.
 * @return One on success, including when nothing needs removal. Failure marks the
 * access journal broken and returns zero without rolling back the policy change.
 */
int board_policy_repository_prune(void);

/** @brief Measure the entire access index before filtering.
 * @return Total number of indexed records across boards.
 */
uint32_t board_policy_repository_access_count(void);

/** @brief Copy an access record before filtering it for the requesting actor.
 * @param index Zero-based position in the current access index.
 * @param[out] out Required caller-owned record, cleared on failure.
 * @return One on success, zero for a broken repository or out-of-range position.
 */
int board_policy_repository_access_get(uint32_t index, BoardAccessRecord *out);
#endif
