/**
 * @file catalog.h
 * @brief Board-worker catalog, access checks and durable changes.
 *
 * Serialize access on the board worker. Metadata and journal lookups do not
 * authorize a session. The caller must check the operation before disclosure.
 */
#ifndef CATALOG_H
#define CATALOG_H
#include <stdint.h>
#include <stddef.h>
#include "app_limits.h"
#include "catalog_types.h"

/** @brief Test subtree membership, including the subtree root.
 * @param[in] id Candidate board.
 * @param[in] parent Subtree root.
 * @return Nonzero if both exist and parent is id or one of its ancestors.
 */
int catalog_under(uint32_t id, uint32_t parent);

/** @brief Inspect both board ACLs for a group requirement.
 * @param[in] id Board number.
 * @param[in] group One-based group number.
 * @return Nonzero if the board exists and either ACL names the group.
 */
int catalog_group(uint32_t id, unsigned group);

/** @brief Check both ACLs without writing a move intent or changing membership.
 * @param[in] board Board number.
 * @param[in] from Required source group.
 * @param[in] to Distinct destination group.
 * @return Nonzero if the move is applicable and the rewritten specification fits.
 */
int catalog_group_move_fits(uint32_t board, unsigned from, unsigned to);

/** @brief Apply the ACL portion of a group move without changing member records.
 * @param[in] board Board number.
 * @param[in] actor Member responsible for the change.
 * @param[in] from Source group.
 * @param[in] to Destination group.
 * @retval 2 Only the destination is already referenced.
 * @retval 1 The change was recorded and applied.
 * @retval 0 Invalid, inapplicable or denied change.
 * @retval -1 Journal append or application failed.
 */
int catalog_replace_group(uint32_t board, uint32_t actor, unsigned from, unsigned to);

/** @brief Check active SIGOP delegation, including ancestors.
 * @param[in] board Board number.
 * @param[in] user Candidate member.
 * @return Nonzero for an approved, unsuspended delegate on an existing board.
 */
int catalog_sigop(uint32_t board, uint32_t user);

/** @brief Check board management scope independently of session validation.
 * @param[in] board Board number.
 * @param[in] user Acting member.
 * @return Nonzero for an existing board and an administrator or delegated SIGOP.
 */
int catalog_manage(uint32_t board, uint32_t user);

/** @brief Set or clear a direct SIGOP assignment after checking delegation authority.
 * @param[in] board Board number.
 * @param[in] user New delegate, or zero to clear.
 * @param[in] actor Member requesting the change.
 * @param[out] previous Required storage for the prior direct assignment. Read on success.
 * @retval 2 The assignment was already in effect.
 * @retval 1 The new assignment was recorded and applied.
 * @retval 0 Invalid request or insufficient authority.
 * @retval -1 Journal append or application failed.
 */
int catalog_role_set(uint32_t board, uint32_t user, uint32_t actor, uint32_t *previous);

/** @brief Inspect both change and delegation journals.
 * @return Nonzero if either journal has reported a storage fault.
 */
int catalog_storage_broken(void);

/** @brief Copy an existing board's settings without a management permission check.
 * @param[in] id Board number.
 * @param[out] out Caller-owned copy, cleared on failure when supplied.
 * @return Nonzero on success, zero for NULL output, missing board or broken storage.
 */
int catalog_config(uint32_t id, CatalogConfig *out);

/** @brief Parse an online board change against the current hierarchy without applying it.
 * @param[in] specification Borrowed, terminated board specification.
 * @param[out] out Caller-owned copy, cleared on failure when supplied.
 * @return Nonzero on a valid parse. This does not confer update permission.
 */
int catalog_decode(const char *specification, CatalogConfig *out);

/** @brief Look up the direct assignment without inheriting ancestor roles.
 * @param[in] board Board number.
 * @param[out] user Member number, zero if unassigned or on failure when supplied.
 * @return Nonzero on success, zero for NULL output, missing board or broken storage.
 */
int catalog_role_get(uint32_t board, uint32_t *user);

/** @brief Obtain the current board change journal position.
 * @return Last sequence number, zero for an empty journal. Check storage health separately.
 */
uint32_t catalog_change_count(void);

/** @brief Copy one journal entry without replaying the board change.
 * @param[in] sequence One-based change sequence.
 * @param[out] out Caller-owned row, cleared on failure when supplied.
 * @return Nonzero on success. A failed read or corrupt row marks the journal broken.
 */
int catalog_change_get(uint32_t sequence, CatalogChange *out);

/** @brief Reset the board table and load the initial hierarchy before journal replay.
 * @param[in] path Borrowed file path, or NULL for the built-in General board.
 * @return Nonzero on success. On failure the previous table is lost and partial data is unusable.
 */
int catalog_load(const char *path);

/** @brief Check whether a board is currently present and not deleted.
 * @param[in] id Board number.
 * @return Nonzero for an existing board, independently of user access.
 */
int catalog_exists(uint32_t id);

/** @brief Check for a catalog entry including a logically deleted board.
 * @param[in] id Board number.
 * @return Nonzero for an in-range, populated slot.
 */
int catalog_known(uint32_t id);

/** @brief Check listing visibility through delegation or the full chain of read ACLs.
 * @param[in] id Board number.
 * @param[in] user Viewer number.
 * @return Nonzero if visible. A visible board may still be locked.
 */
int catalog_visible(uint32_t id, uint32_t user);

/** @brief Check board visibility and the policy lock.
 * @param[in] id Board number.
 * @param[in] user Reader number.
 * @return Nonzero for a visible, unlocked board.
 */
int catalog_read(uint32_t id, uint32_t user);

/** @brief Configure the guest posting exception without bypassing read or write ACLs.
 * @param[in] id Board number. Numbers above the catalog limit are ignored.
 * @param[in] enabled One to allow guest eligibility, zero to disable it.
 */
void catalog_guest(uint32_t id, int enabled);

/** @brief Check delegation or posting eligibility, read access and the board write ACL.
 * @param[in] id Board number.
 * @param[in] user Writer number.
 * @return Nonzero for permitted writes. Missing and menu-only boards reject writes.
 */
int catalog_write(uint32_t id, uint32_t user);

/** @brief Look up the direct parent without checking bounds.
 * @param[in] id Previously validated board number.
 * @return Parent number, zero for a root.
 */
uint32_t catalog_parent(uint32_t id);

/** @brief Count ancestors in the loaded hierarchy.
 * @param[in] id Previously validated board number.
 * @return Number of parent links, zero for a root.
 */
unsigned catalog_depth(uint32_t id);

/** @brief Access the board title without checking bounds.
 * @param[in] id Previously validated board number.
 * @return Borrowed text. Copy before a catalog mutation or reload.
 */
const char *catalog_title(uint32_t id);

/** @brief Advance in depth-first catalog order without filtering for the viewer.
 * @param[in] id Validated current board. Begin the walk at board one.
 * @return Next board number, zero at the end.
 */
uint32_t catalog_next(uint32_t id);

/** @brief Access a board description without a visibility check.
 * @param[in] id Board number.
 * @return Borrowed text until a mutation or reload, empty for a missing board.
 */
const char *catalog_description(uint32_t id);

/** @brief Open and replay board changes followed by direct SIGOP assignments.
 * @param[in] base Borrowed path prefix for both journals.
 * @return Nonzero on success. On failure close both journals and discard partial state.
 */
int catalog_open_changes(const char *base);

/** @brief Close both journals, including after a partial open. */
void catalog_close_changes(void);

/** @brief Validate, authorize, append and apply an online board change.
 * @param[in] actor Acting member number.
 * @param[in] text Non-NULL borrowed, terminated board specification.
 * @param[out] id Required storage for the parsed board number. Use only on success.
 * @retval 1 The change was recorded and applied.
 * @retval 0 Invalid, out-of-policy or unauthorized request.
 * @retval -1 Journal append or application failed.
 */
int catalog_set(uint32_t actor, const char *text, uint32_t *id);
#endif
