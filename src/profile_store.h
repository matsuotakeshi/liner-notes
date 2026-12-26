#ifndef PROFILE_STORE_H
#define PROFILE_STORE_H
#include "member_fields.h"
int profile_store_open(const char *);
void profile_store_close(void);
int profile_store_broken(void);
/** Read a field without applying viewer restrictions. The caller must authorize access.
 * @param owner Active member ID.
 * @param field Profile field or PROFILE_BUFFER.
 * @return Borrowed text, empty if unavailable. Copy before further store lookups.
 */
const char *profile_value(uint32_t owner, unsigned field);
/** Apply viewer restrictions, including private and month/day-only fields.
 * @param owner Active member ID.
 * @param viewer Active member viewing the profile.
 * @param field Profile field, excluding PROFILE_BUFFER.
 * @param[out] scratch Caller storage for a masked birthday.
 * @return Borrowed text or scratch, empty if unavailable. Copy before further lookups.
 */
const char *profile_visible(uint32_t owner, uint32_t viewer, unsigned field, char scratch[16]);
/** Record a change by an administrator on behalf of an active member.
 * @param actor Administrator ID recorded on every fragment.
 * @param target Profile owner.
 * @param field Profile field, excluding the private buffer.
 * @param text Borrowed NUL-terminated value.
 * @return One on success, zero on storage failure, -1 on invalid or denied input.
 */
int profile_admin_set(uint32_t actor, uint32_t target, unsigned field, const char *text);
/** Write an authorized member's own profile field or private buffer.
 * @param owner Member ID used for both editor and owner.
 * @param field Profile field or PROFILE_BUFFER.
 * @param text Borrowed NUL-terminated value.
 * @return One on success, zero on storage failure, -1 on invalid input.
 */
int profile_set(uint32_t owner, unsigned field, const char *text);
/** Save an authorized member's visibility choice.
 * @param owner Member ID used for both editor and owner.
 * @param field Profile field.
 * @param mode Visibility mode permitted for this field.
 * @return One on success, zero on storage failure, -1 on invalid input.
 */
int profile_visibility(uint32_t owner, unsigned field, unsigned mode);
int profile_match(uint32_t owner, uint32_t viewer, int field, const char *query);
#endif
