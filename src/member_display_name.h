#ifndef LINER_MEMBER_DISPLAY_NAME_H
#define LINER_MEMBER_DISPLAY_NAME_H

/** @file
 * @brief Private display data for an already validated member on the board worker.
 */
#include <stdint.h>

/** Owned login and display text. Only login identifies the account. */
typedef struct {
    char login[33];  /**< Registered login, at most 32 bytes. */
    char handle[81]; /**< Profile handle or login if empty, at most 80 bytes. */
    int truncated;   /**< A longer handle was clipped. Conferences must use login. */
} MemberDisplayName;

/**
 * @brief Copy the current member's public names without retaining store pointers.
 * @param[in] user Named member already resolved by the caller on this worker.
 * @return Owned names for this operation only. Never use display text to authorize.
 * @note This lookup does not grant access or replace session and epoch checks.
 */
MemberDisplayName member_display_name(uint32_t user);

#endif
