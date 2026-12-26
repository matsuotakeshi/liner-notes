#ifndef LINER_BOARD_MEMBER_PAGES_H
#define LINER_BOARD_MEMBER_PAGES_H

/** @file
 * @brief Format authorized Member Core snapshots for the board worker.
 * Inputs are borrowed only during the call. Structured pages own their copies.
 */
#include "operation.h"

/** Regular lookup uses a length-prefixed block for a multiline biography. */
void board_reply_profile(BoardResult *r, const MemberProfile *profile);
/** A single match omits empty fields and keeps the search cursor. */
void board_reply_profile_match(BoardResult *r, const MemberProfile *profile, uint32_t next);
/** Include only summary rows, even for an empty search. */
void board_reply_profiles(BoardResult *r, const MemberProfilePage *page, const char *query);
/** Only for an authorized review, including the application notes. */
void board_reply_application(BoardResult *r, const MemberApplication *data);
/** Pending applications have a separate heading and no state column. */
void board_reply_applications(BoardResult *r, const MemberPage *page);
/** One member without a page cursor. */
void board_reply_member(BoardResult *r, const MemberSummary *member);
/** Member directory with a continuation cursor. */
void board_reply_members(BoardResult *r, const MemberPage *page);
/** Report a rights snapshot without applying or interpreting permissions. */
void board_reply_rights(BoardResult *r, const MemberRights *rights);

#endif
