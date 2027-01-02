#ifndef MEMBERS_H
#define MEMBERS_H
/** @file
 * @brief Access the active member journal, its account index and per-member state.
 * The caller serializes use of this process-wide store. Stored account fields
 * alone do not authorize a session or an operation.
 */
#include <stdint.h>
#include "member_startup.h"
#include "content_limits.h"
#include "chat_preferences.h"
#include "preference_record.h"

/** @brief Caller-owned draft data and optimistic revision for one account. */
typedef struct {
    uint32_t board;              /**< Destination board ID, zero for an empty slot. */
    uint32_t parent;             /**< Parent article ID, zero for a new topic. */
    uint32_t revision;           /**< Slot version retained even after removal. */
    char title[81];              /**< NUL-terminated title, at most 80 bytes. */
    char body[CONTENT_BODY + 1]; /**< NUL-terminated text, at most CONTENT_BODY bytes. */
} MemberDraft;

/** @brief Read the current draft, including its revision after removal.
 * @param[in] user One-based member ID.
 * @param[out] draft Caller storage, untouched for an unallocated ID.
 * @return One for a stored draft. Zero indicates a vacant slot, missing ID or read failure.
 * @note Check members_broken() before using the result of a read.
 */
int members_draft(uint32_t user, MemberDraft *draft);

/** @brief Save or remove the draft if the slot still matches.
 * @param[in] user Allocated member ID.
 * @param[in] draft Borrowed input with terminated strings. Ignored for removal.
 * @param[in] expected Current revision, or zero for a new save into an empty slot.
 * @param[in] remove Nonzero to delete an occupied slot.
 * @param[out] revision Receives the next revision only after a successful write and sync.
 * @retval 1 Committed.
 * @retval 0 Revision conflict or removal of a vacant slot.
 * @retval -1 Invalid account or data, exhausted revision or store failure.
 */
int members_store_draft(uint32_t user, const MemberDraft *draft, uint32_t expected, int remove,
                        uint32_t *revision);

/** @brief Open or create the journal and acquire the exclusive store lock.
 * @param[in] path Borrowed path for this open operation.
 * @pre No other member journal is open in this process.
 * @retval 1 Both indexes are ready.
 * @retval 0 No journal or index remains open. Partial replay results are discarded.
 * @note Opening may replay the journal if its checkpoints cannot be used.
 * @see members_close
 */
int members_open(const char *path);

/** @brief Release both indexes and the descriptor, invalidating borrowed names.
 * @post The store is disabled and its member count and failure latch are reset.
 * @note Checkpointing is attempted only for a healthy open journal.
 */
void members_close(void);

/** @brief Look up a reserved login, including pending and retired accounts.
 * @param[in] name Borrowed NUL-terminated login.
 * @return One-based member ID, or zero when absent or the name index is closed.
 */
uint32_t members_find(const char *name);

/** @brief Read the allocation count for the current journal.
 * @return Number of allocated IDs, including pending and removed accounts.
 */
uint32_t members_count(void);

/** @brief Check whether the member store has an open descriptor.
 * @return Nonzero while open, even when members_broken() reports a failure.
 */
int members_enabled(void);

/** @brief Query or persist the journal-wide profile requirement.
 * @param[in] user Zero to query only, or an allocated ID to set a missing marker.
 * @return One when already set or successfully appended, zero if unset or unsuccessful.
 * @note Once present, the marker is returned without validating the supplied ID.
 */
int members_profile_marker(uint32_t user);

/** @brief Copy the merged display settings from a single account lookup.
 * @param[in] user One-based member ID.
 * @param[out] out Independent copy. Legacy records may have zero dimensions.
 * @return One on success, zero without changing the output for missing or unset data.
 * @note Check members_broken() separately.
 */
int members_read_preferences(uint32_t user, PreferenceRecord *out);

/** @brief Read the legacy subset of saved display preferences.
 * @param[in] user One-based member ID.
 * @param[out] language Stored language flag.
 * @param[out] pager Stored page-stop flag.
 * @return One if both were copied, zero with both outputs unchanged otherwise.
 */
int members_preferences(uint32_t user, int *language, int *pager);

/** @brief Update language and page stopping without replacing extended fields.
 * @param[in] user Allocated member ID.
 * @param[in] language Legacy language flag, zero or one.
 * @param[in] pager Page-stop flag, zero or one.
 * @return One for a committed or unchanged setting, zero on rejection or failure.
 */
int members_save_preferences(uint32_t user, int language, int pager);

/** @brief Copy delivery preferences and resolve mute IDs to login names.
 * @param[in] user One-based member ID.
 * @param[out] out Independent snapshot, all zero for an unallocated ID.
 */
void members_chat_preferences(uint32_t user, ChatPreferences *out);

/** @brief Validate a chat preference request and persist a change if needed.
 * @param[in] user Allocated ID of the preference owner.
 * @param[in] action Query, change reception, mute or unmute.
 * @param[in] name Borrowed login for mute or unmute, NULL for all other actions.
 * @retval 1 Query accepted, unchanged setting or committed change.
 * @retval 0 Invalid request, invalid target or exhausted mute slots.
 * @retval -1 Invalid owner, exhausted revision or store failure.
 * @see members_chat_preferences
 */
int members_chat_update(uint32_t user, ChatPreferenceAction action, const char *name);

/** @brief Read the mail delivery notice flag and its revision together.
 * @param[in] user One-based member ID.
 * @param[out] deny Nonzero if notices are suppressed, zero for a missing member.
 * @param[out] revision Current revision or zero for a missing member.
 */
void members_mail_notify(uint32_t user, int *deny, uint32_t *revision);

/** @brief Change mail notification delivery without affecting chat preferences.
 * @param[in] user Allocated member ID.
 * @param[in] deny One to suppress notices, zero to enable them.
 * @return One for an unchanged or committed flag, zero on rejection or failure.
 */
int members_set_mail_notify(uint32_t user, int deny);

/** @brief Inspect the sticky journal failure flag.
 * @return Nonzero after a latched failure. Stop using that store and close it.
 * @note A clear flag does not imply that the store is open.
 */
int members_broken(void);

/** @brief Persist a password reset with its operator identity.
 * @param[in] user Non-deleted account to update.
 * @param[in] actor Non-deleted operator authorized by the caller.
 * @param[in] replacement Borrowed new password, 8 to 128 bytes.
 * @retval 1 Committed.
 * @retval 0 Invalid replacement length.
 * @retval -1 Unavailable account, credential generation error or store failure.
 */
int members_reset_password(uint32_t user, uint32_t actor, const char *replacement);

/** @brief Verify the current credential before saving a self-service change.
 * @param[in] user One-based member ID.
 * @param[in] current Borrowed current password.
 * @param[in] replacement Borrowed different password, 8 to 128 bytes.
 * @retval 1 Committed.
 * @retval 0 Invalid or unchanged replacement, or current credential not accepted.
 * @retval -1 Unavailable account, credential generation error or store failure.
 */
int members_password(uint32_t user, const char *current, const char *replacement);

/** @brief Check an approved member against the current SSH allowlist.
 * @param[in] name Borrowed login.
 * @param[in] fingerprint Key fingerprint as 64 lowercase hexadecimal digits.
 * @pre The SSH transport has already verified the key signature.
 * @return Positive member ID for an allowed key, zero otherwise.
 * @note Session and suspension checks remain the caller's responsibility.
 */
int members_key_auth(const char *name, const char *fingerprint);

/** @brief Verify a password or register an account according to station policy.
 * @param[in] name Login for verification or free registration. Ignored for automatic issuance.
 * @param[in] password Borrowed password, 8 to 128 bytes.
 * @param[in] create Zero to verify, nonzero to register.
 * @return Positive member ID on success, zero on rejection or failure.
 * @warning Creation may return the ID of a pending application. Check members_pending()
 * before proceeding with login.
 */
int members_auth(const char *name, const char *password, int create);

/** @brief Borrow the login of an allocated account regardless of its status.
 * @param[in] id One-based member ID.
 * @return NULL for an unallocated ID. Copy the returned name before another account
 * lookup can evict the cache cell, and before closing the store.
 */
const char *members_name(uint32_t id);

/** @brief Read a member's article marker without changing it.
 * @param[in] user Allocated member ID.
 * @param[in] article Article number from one through CONTENT_ID_MAX.
 * @return Nonzero for a set bit, zero for unread or invalid input.
 */
int members_seen(uint32_t user, uint32_t article);

/** @brief Record a read-state change and publish the bit only after sync.
 * @param[in] user Allocated member ID.
 * @param[in] article Article number from one through CONTENT_ID_MAX.
 * @param[in] seen Nonzero for read, zero for unread.
 * @return One on success or no change, zero on invalid input or store failure.
 * @note A failed append may already have advanced the in-memory article bound.
 */
int members_mark(uint32_t user, uint32_t article, int seen);

/** @brief Stored rights snapshot independent of session authorization. */
typedef struct {
    int level;          /**< Stored level from zero through five. */
    uint32_t groups[4]; /**< Membership words in increasing group order. */
} MemberAccess;

/** @brief Copy the level and group words from one account cache cell.
 * @param[in] user Allocated ID, including pending and retired accounts.
 * @return Independent values, all zero for an unallocated ID.
 * @note Check existence, session validity and access policy separately.
 */
MemberAccess members_access(uint32_t user);

/** @brief Read the stored level independently of account status.
 * @param[in] user One-based member ID.
 * @return Level from zero through five, or zero for an unallocated ID.
 */
int members_level(uint32_t user);

/** @brief Read only the legacy membership mask.
 * @param[in] user One-based member ID.
 * @return Mask for groups 1 to 32, or zero if unallocated.
 * @see members_group_word
 */
uint32_t members_groups(uint32_t user);

/** @brief Read one word of the extended membership mask.
 * @param[in] user One-based member ID.
 * @param[in] word Zero-based word number, zero through three.
 * @return Membership bits, or zero for an invalid word or unallocated ID.
 */
uint32_t members_group_word(uint32_t user, unsigned word);

/** @brief Inspect a stored group bit independently of authorization.
 * @param[in] user One-based member ID.
 * @param[in] group Group number from 1 through 100.
 * @return Nonzero for membership, zero for absence or invalid input.
 */
int members_in_group(uint32_t user, unsigned group);

/** @brief Append an authorized single-group change using all four mask words.
 * @param[in] user Allocated member ID to update.
 * @param[in] actor Allocated ID of the operator authorized by the caller.
 * @param[in] group Group number from 1 through 100.
 * @param[in] add Nonzero to add membership, zero to remove it.
 * @retval 1 Committed.
 * @retval 2 Already in the requested state.
 * @retval 0 Invalid ID or group number.
 * @retval -1 Append failed.
 */
int members_group_change(uint32_t user, uint32_t actor, unsigned group, int add);

/** @brief Apply an authorized group move across allocated member slots.
 * @param[in] actor Allocated ID of the operator authorized by the caller.
 * @param[in] from Source group number from 1 through 100.
 * @param[in] to Distinct destination group number from 1 through 100.
 * @retval 1 Move recorded, even if no account held the source bit.
 * @retval 0 Invalid operator ID or endpoints.
 * @retval -1 Append failed before the move was applied.
 * @note The caller coordinates changes to other stores.
 */
int members_group_move(uint32_t actor, unsigned from, unsigned to);

/** @brief Read extended preferences, returning zeros for missing settings.
 * @param[in] user One-based member ID.
 * @param[out] editor Stored editor selection.
 * @param[out] columns Terminal width in cells, possibly zero for a legacy record.
 * @param[out] rows Terminal height in lines, possibly zero for a legacy record.
 * @param[out] aux Auxiliary settings mask.
 */
void members_ui_preferences(uint32_t user, int *editor, unsigned *columns, unsigned *rows,
                            unsigned *aux);

/** @brief Persist the full display preference record.
 * @param[in] user Allocated member ID.
 * @param[in] language Legacy language flag, zero or one.
 * @param[in] pager Page-stop flag, zero or one.
 * @param[in] editor Editor selection, zero or one.
 * @param[in] columns Terminal width in cells, 20 to 240.
 * @param[in] rows Terminal height in lines, 5 to 100.
 * @param[in] aux Auxiliary settings mask, zero to 15.
 * @return One on commit or no change, zero on invalid input or append failure.
 */
int members_save_ui_preferences(uint32_t user, int language, int pager, int editor,
                                unsigned columns, unsigned rows, unsigned aux);

/** @brief Check for a live application awaiting approval.
 * @param[in] user One-based member ID.
 * @return Nonzero only for a non-deleted pending account.
 */
int members_pending(uint32_t user);

/** @brief Check for an allocated account without a removal record.
 * @param[in] id One-based member ID.
 * @return Nonzero even for a pending application, zero if absent or removed.
 * @see members_approved
 */
int members_active(uint32_t id);

/** @brief Check the member row for an approved, non-deleted account.
 * @param[in] user One-based member ID.
 * @return Nonzero for an active account without a pending application.
 * @note Callers still enforce suspension, session validity and operation permissions.
 */
int members_approved(uint32_t user);

/** @brief Read the removal code of an allocated account.
 * @param[in] id One-based member ID.
 * @return Stored removal kind, or zero for a missing or non-deleted account.
 */
int members_deleted(uint32_t id);

/** @brief Record removal of an application or membership after Core authorization.
 * @param[in] id Non-deleted account to remove.
 * @param[in] actor Non-deleted operator authorized by the caller.
 * @param[in] kind MemberRemoval code matching the application or membership state.
 * @retval 1 Committed with the ID and name still reserved.
 * @retval 0 Invalid account or transition.
 * @retval -1 Append failed.
 */
int members_remove(uint32_t id, uint32_t actor, unsigned kind);

/** @brief Copy an open, locked member journal to a new private file for offline use.
 * @param[in] output Path that must not exist. Never pass the source as a destination.
 * @pre No live session may retain setting or draft revisions across this copy.
 * @return One after a complete write and sync, zero otherwise.
 * @warning On failure the caller must discard any partial output created by this
 * call. Never remove a preexisting file. The source journal remains in place.
 * @callgraph
 */
int members_compact(const char *output);

/** @brief Save an authorized level and base mask without changing extended groups.
 * @param[in] user Allocated member ID to update.
 * @param[in] actor Allocated operator ID authorized by the caller.
 * @param[in] level Stored level from zero through five.
 * @param[in] groups Bit mask for groups 1 through 32.
 * @retval 1 Committed.
 * @retval 2 Both fields already match.
 * @retval 0 Invalid account or level.
 * @retval -1 Append failed.
 */
int members_rights(uint32_t user, uint32_t actor, int level, uint32_t groups);

/** @brief Clear a pending application only after its approval record is synced.
 * @param[in] user Non-deleted applicant ID.
 * @param[in] actor Allocated operator ID authorized by the caller.
 * @retval 1 Committed.
 * @retval 0 Invalid ID or application state.
 * @retval -1 Append failed.
 */
int members_approve(uint32_t user, uint32_t actor);
#endif
