#ifndef PROFILE_STORE_H
#define PROFILE_STORE_H

/** @file
 * @brief Serialized profile journal, replay index and per-viewer field projection.
 * @note The caller authenticates the viewer and checks store health. Lookups
 * borrow text. Copy it before another lookup, store close or reconfiguration.
 */
#include "member_fields.h"

/** @brief Close the previous store and rebuild the working index from the journal.
 * @param[in] base Borrowed path stem, or NULL to leave the store closed.
 * @return One on success, including the disabled case. Zero on startup failure.
 * A failed replay discards its working index. Do not serve requests on failure.
 */
int profile_store_open(const char *base);

/** @brief Close the journal, finish the index and invalidate borrowed profile text. */
void profile_store_close(void);

/** @brief Inspect the durable journal failure flag.
 * @return Nonzero if broken. A zero value does not establish that the store is open.
 */
int profile_store_broken(void);

/** @brief Read a field without applying viewer restrictions. The caller must authorize access.
 * @param owner Active member ID.
 * @param field Profile field or PROFILE_BUFFER.
 * @return Borrowed text, empty if unavailable. Copy before further store lookups.
 */
const char *profile_value(uint32_t owner, unsigned field);

/** @brief Apply viewer restrictions, including private and month/day-only fields.
 * @param owner Active member ID.
 * @param viewer Active member viewing the profile.
 * @param field Profile field, excluding PROFILE_BUFFER.
 * @param[out] scratch Caller storage used only for a masked birthday.
 * @return Borrowed text or scratch, empty if unavailable. Copy before further lookups.
 */
const char *profile_visible(uint32_t owner, uint32_t viewer, unsigned field, char scratch[16]);

/** @brief Record a change by an administrator on behalf of an active member.
 * @param actor Administrator ID recorded on every fragment.
 * @param target Profile owner.
 * @param field Profile field, excluding the private buffer.
 * @param text Borrowed NUL-terminated value.
 * @return One on success, zero on storage failure, -1 on invalid or denied input.
 */
int profile_admin_set(uint32_t actor, uint32_t target, unsigned field, const char *text);

/** @brief Write an authorized member's own profile field or private buffer.
 * @param owner Member ID used for both editor and owner.
 * @param field Profile field or PROFILE_BUFFER.
 * @param text Borrowed NUL-terminated value.
 * @return One on success, zero on storage failure, -1 on invalid input.
 */
int profile_set(uint32_t owner, unsigned field, const char *text);

/** @brief Save an authorized member's visibility choice.
 * @param owner Member ID used for both editor and owner.
 * @param field Profile field.
 * @param mode Visibility mode permitted for this field.
 * @return One on success, zero on storage failure, -1 on invalid input.
 */
int profile_visibility(uint32_t owner, unsigned field, unsigned mode);

/** @brief Search the visible projection of an already selected member.
 * @param[in] u Profile owner selected by the caller.
 * @param[in] viewer Viewing member. Visibility is checked for each field lookup.
 * @param[in] field One public form field, or a negative value for all form fields.
 * @param[in] query Borrowed substring. A lone asterisk accepts the candidate
 * without a field lookup and is not an authorization check.
 * @return One for a wildcard or a match within nonempty visible text, zero otherwise.
 */
int profile_match(uint32_t u, uint32_t viewer, int field, const char *query);
#endif
