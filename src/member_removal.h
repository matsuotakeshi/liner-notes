#ifndef LINER_MEMBER_REMOVAL_H
#define LINER_MEMBER_REMOVAL_H

/** @file
 * @brief Stable action codes shared by requests, results and RTMEMB01 X records.
 * Parsing a code does not authorize a transition or identify a target.
 */
typedef enum {
    MEMBER_REJECT = 1,             /**< Reject a pending application. */
    MEMBER_DELETE_APPLICATION = 2, /**< Delete a pending application. */
    MEMBER_RETIRE = 3,             /**< Retire the authenticated member. */
    MEMBER_DELETE = 4              /**< Delete an existing membership. */
} MemberRemoval;

/** Check the full unsigned input before encoding a one-byte record field. */
static inline int member_removal_valid(unsigned kind) {
    return kind >= MEMBER_REJECT && kind <= MEMBER_DELETE;
}

#endif
