#ifndef LINER_MEMBER_STARTUP_H
#define LINER_MEMBER_STARTUP_H

/** @file
 * @brief Process-wide member settings applied before starting the worker.
 * This interface does not grant access to member records or authentication.
 */
#include "registration_policy.h"

/** Station-wide RTBBS policy for profile visibility and activity reporting. */
extern int members_rtbbs_policy;

/** @brief Set the registration mode before starting workers.
 * @param[in] mode Validated MEMBER_REGISTRATION_* value. This setter does not validate options.
 */
void members_registration(int mode);

/** @brief Select the station's registration form.
 * @param[in] enabled Nonzero to request detailed applications.
 */
void members_registration_form(int enabled);

/** @brief Select login assignment for new accounts without renaming existing users.
 * @param[in] automatic Nonzero to use the station's automatic login format.
 */
void members_id_mode(int automatic);

/** @brief Validate and copy the spelling of automatic login candidates.
 * @param[in] prefix Borrowed, NUL-terminated login prefix. May be empty.
 * @param[in] digits Minimum decimal width, from 1 through MEMBER_ID_MAX_DIGITS.
 * @return 1 on success, 0 if either input is invalid. Failure preserves both settings.
 * @see member_startup_id_format()
 */
int members_id_format(const char *prefix, unsigned digits);

/** @brief Set an optional first login without reserving an account.
 * @param[in] name Borrowed, NUL-terminated login, or an empty string to clear the override.
 * @return 1 after copying the value, 0 if invalid with the previous value retained.
 * @see member_startup_id_format()
 */
int members_first_id(const char *name);

/** @brief Configure the SSH public key allowlist for immutable numeric member IDs.
 * @param[in] path Borrowed path, valid for the worker lifetime, or NULL to disable key login.
 * The worker reads the file at login. This setter neither opens it nor copies the path.
 */
void members_keys_path(const char *path);

#endif
