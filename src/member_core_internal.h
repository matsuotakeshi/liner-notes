#ifndef LINER_MEMBER_CORE_INTERNAL_H
#define LINER_MEMBER_CORE_INTERNAL_H
#include "member_core.h"
#include "bounded_text.h"

/**
 * @file
 * @brief Shared account checks for Member Core operations on the board worker.
 * Check the result before performing the operation. No check reserves an
 * account or extends the validity of an actor across worker requests.
 */
enum { MEMBER_LOGIN_MAX_BYTES = 32 };

/**
 * @brief Measure a login name without validating its characters or looking it up.
 * @param[in] login Borrowed name or NULL. Inspect at most 33 bytes.
 * @return Length in bytes or zero for missing, empty and overlong input.
 *         The caller maps invalid names to its operation-specific result.
 */
static inline size_t member_login_length(const char *login) {
    size_t length = bounded_text_length(login, MEMBER_LOGIN_MAX_BYTES + 1);
    return length <= MEMBER_LOGIN_MAX_BYTES ? length : 0;
}

/**
 * @brief Check the two backing stores without authorizing a caller.
 * @return MEMBER_CORE_STORAGE for a broken member store, otherwise
 *         MEMBER_CORE_MODERATION_STORAGE for a broken moderation store,
 *         otherwise MEMBER_CORE_OK.
 */
MemberOutcome member_account_health(void);

/**
 * @brief Recheck account and moderation state before each member-only operation.
 * @param[in] actor Borrowed session identity for this call. NULL or user zero denotes a guest.
 * @return Storage errors take precedence over revocation and LOGIN_REQUIRED.
 *         OK guarantees a current, nonzero user, without granting any admin rights.
 */
MemberOutcome member_require_login(const MemberActor *actor);

/**
 * @brief Require an authenticated global administrator for account management.
 * @param[in] actor Borrowed for this call, NULL denotes a guest.
 * @return Login check result, then ADMIN_REQUIRED for non-admin members, otherwise OK.
 * @see member_require_login
 */
MemberOutcome member_require_admin(const MemberActor *actor);

#endif
