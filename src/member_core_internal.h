#ifndef LINER_MEMBER_CORE_INTERNAL_H
#define LINER_MEMBER_CORE_INTERNAL_H
#include "member_core.h"

enum { MEMBER_GROUP_LIMIT = 100, MEMBER_LOGIN_MAX_BYTES = 32 };

/**
 * @param[in] login Borrowed name or NULL. Inspect at most 33 bytes.
 * @return Length in bytes or zero for missing, empty and overlong input.
 *         The caller maps invalid names to its operation-specific result.
 */
static inline size_t member_login_length(const char *login) {
    if (!login) {
        return 0;
    }
    size_t length = 0;
    while (length <= MEMBER_LOGIN_MAX_BYTES && login[length]) {
        length++;
    }
    return length <= MEMBER_LOGIN_MAX_BYTES ? length : 0;
}

/** @return Member storage error before moderation error, or OK. Does not authorize a caller. */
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
