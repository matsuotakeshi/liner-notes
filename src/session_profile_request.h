#ifndef LINER_SESSION_PROFILE_REQUEST_H
#define LINER_SESSION_PROFILE_REQUEST_H

#include "operation.h"
#include "group_bits.h"
#include <string.h>

/**
 * @brief Pack a profile listing without changing session or navigation state.
 * @param q Caller-owned request. Identity and display flags remain with the caller.
 * @param scope Zero for all, one-based field index or PROFILE_GROUP_SCOPE.
 * @param group Group selection retained by the adapter, even outside group searches.
 * @param cursor First member to examine. Preserve the caller's initial zero or one.
 * @param query Validated, disjoint text through BOARD_TITLE bytes. MMM allows empty text.
 * @note The worker checks group validity, delegation and field visibility.
 */
static inline void session_profile_page_request(OperationRequest *q, int scope, uint32_t group,
                                                uint32_t cursor, const char *query) {
    q->op = 'Z';
    q->action = EXTRA_PROFILES;
    q->scope = scope;
    q->number = group;
    q->cursor = cursor;
    strcpy(q->title, query);
}

/**
 * @brief Pack a member field update from a profile or application form.
 * @param q Adapter-owned request. Keep the original title and value.
 * @param member Target member, carried in cursor for this worker operation.
 * @param field Resolved zero-based profile index, including zero for HANDLE.
 * @note The worker still checks the actor and target. Application-only notes
 *       follow the separate application update path.
 */
static inline void session_profile_admin_request(OperationRequest *q, uint32_t member,
                                                 uint32_t field) {
    q->op = ')';
    q->action = 'A';
    q->number = field;
    q->cursor = member;
}

/** RTBBS and Web validate group numbers before submission and use a wildcard.
 * MMM forwards its numeric input with an empty query for worker validation. */
static inline int session_profile_group_request(OperationRequest *q, uint32_t group,
                                                uint32_t cursor) {
    if (!group_number_valid(group)) {
        return 0;
    }
    session_profile_page_request(q, PROFILE_GROUP_SCOPE, group, cursor, "*");
    return 1;
}

#endif
