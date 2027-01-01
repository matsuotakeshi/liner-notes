#ifndef BOARD_POLICY_H
#define BOARD_POLICY_H
#include "catalog_types.h"
#include <stdint.h>
#include <stddef.h>

/** @file
 * @brief Board worker policy journal, public settings and password revisions.
 *
 * The worker serializes access. Supply valid board IDs, authorized actors
 * for writes and NUL-terminated strings. The caller checks catalog permissions
 * and prepares the article journal before changing policy. A password grant
 * only satisfies the password check and never replaces board authorization.
 */

/** @brief Open and replay the policy journal with defaults for unconfigured boards.
 * @param base Base path to which the .boardpolicy suffix is appended.
 * @return One on success, zero on path, open or replay failure, including an unfinished guide.
 */
int policy_open(const char *base);

/** @brief Close the journal and clear board state and the borrowed grant context.
 */
void policy_close(void);

/** @brief Report the current policy journal error state.
 * @return Nonzero if the journal is broken.
 */
int policy_broken(void);

/** @brief Select the password grants for subsequent worker checks.
 * @param grants Borrowed revision array indexed by board ID, or NULL to clear.
 * Keep the array valid until the context is replaced, cleared or closed.
 */
void policy_context(const uint32_t *grants);

/** @brief Find the first unsatisfied password gate, starting at the board and walking up.
 * @param board Target board ID.
 * @param user Member ID for the management exemption, or zero for a guest.
 * @return Blocking board ID, or zero for a manager or when all gates are satisfied.
 */
int policy_locked(uint32_t board, uint32_t user);

/** @brief Test the policy deletion marker.
 * @param board Board ID to inspect.
 * @return Nonzero if marked deleted. An out-of-range ID returns zero.
 */
int policy_deleted(uint32_t board);

/** @brief Read the menu flag without testing catalog visibility.
 * @param board Board ID to inspect.
 * @return Nonzero for a menu. An out-of-range ID returns zero.
 */
int policy_menu(uint32_t board);

/** @brief Read the configured display order.
 * @param board Valid board ID.
 * @return Sort key, initially the board ID.
 */
uint32_t policy_order(uint32_t board);

/** @brief Read the access log retention window.
 * @param board Valid board ID.
 * @return Number of recent matching records to retain. Zero disables recording.
 */
uint32_t policy_log_keep(uint32_t board);

/** @brief Read the configured article count limit.
 * @param board Valid board ID.
 * @return Maximum article count, or zero for no limit.
 */
uint32_t policy_max_articles(uint32_t board);

/** @brief Read the configured storage quota.
 * @param board Valid board ID.
 * @return Byte limit, or zero for no limit.
 */
uint64_t policy_max_bytes(uint32_t board);

/** @brief Borrow the current board guide.
 * @param board Valid board ID.
 * @return Worker-owned text. Copy before another update or journal close.
 */
const char *policy_info(uint32_t board);

/** @brief Validate the complete options record before appending it.
 * @param board Target board ID. The caller checks eligibility for conversion to a menu.
 * @param actor Member ID responsible for the change.
 * @param text BOARD or MENU followed by order, article limit, byte limit and log retention.
 * @return One on success, zero on journal failure, or -1 for invalid options.
 * Access log pruning is a separate step after success.
 */
int policy_options(uint32_t board, uint32_t actor, const char *text);

/** @brief Store a new board password revision or clear it.
 * @param board Target board ID.
 * @param actor Member ID responsible for the change.
 * @param password New password, or an empty string to remove the gate.
 * @return One on success, zero on credential generation or journal failure.
 */
int policy_password(uint32_t board, uint32_t actor, const char *password);

/** @brief Check the board password without installing a session grant.
 * @param board Board ID to check.
 * @param password Password supplied for this board.
 * @return Current revision on a match. Zero means invalid ID, no gate or no match.
 */
uint32_t policy_unlock(uint32_t board, const char *password);

/** @brief Write the guide in chunks and publish it on the final record.
 * @param board Target board ID.
 * @param actor Member ID responsible for the change.
 * @param body Multiline guide bounded by BOARD_INFO_MAX.
 * @return One on completion, zero on write failure, or -1 for invalid text.
 * A failed write may have appended part of the record sequence.
 */
int policy_information(uint32_t board, uint32_t actor, const char *body);

/** @brief Append the deletion marker. The caller handles access log cleanup.
 * @param board Eligible board ID validated by the caller.
 * @param actor Member ID responsible for the change.
 * @return One on success, zero if the record could not be appended and applied.
 */
int policy_delete(uint32_t board, uint32_t actor);

/** @brief Copy the non-secret settings of an existing board.
 * @param board Target board ID.
 * @param[out] out Caller-owned result, cleared on failure when supplied.
 * @return One on success, zero for missing output, absent board or broken policy journal.
 */
int policy_settings(uint32_t board, BoardPolicySettings *out);
#endif
