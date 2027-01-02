#ifndef LINER_BOARD_MEMBER_PAGES_H
#define LINER_BOARD_MEMBER_PAGES_H

/** @file
 * @brief Format authorized Member Core snapshots for the board worker.
 * Inputs are borrowed only during the call. Structured pages own their copies.
 */
#include "operation.h"

/** @brief Report one profile with a length-prefixed multiline biography.
 * @param[in,out] r Job result receiving the profile.
 * @param[in] profile Snapshot already filtered for the viewer.
 */
void board_reply_profile(BoardResult *r, const MemberProfile *profile);
/** @brief Report a single match without empty fields.
 * @param[in,out] r Job result receiving the profile and search cursor.
 * @param[in] profile Snapshot already filtered for the viewer.
 * @param[in] next Continuation position, zero for the last match.
 */
void board_reply_profile_match(BoardResult *r, const MemberProfile *profile, uint32_t next);
/** @brief Report summary rows, including a cursor for an empty search.
 * @param[in,out] r Job result receiving the profile summaries.
 * @param[in] page Authorized matches and continuation position.
 * @param[in] query Terminated search text for the header.
 */
void board_reply_profiles(BoardResult *r, const MemberProfilePage *page, const char *query);
/** @brief Include the application notes for an authorized reviewer.
 * @param[in,out] r Job result receiving the review details.
 * @param[in] data Application already approved for disclosure to this reviewer.
 */
void board_reply_application(BoardResult *r, const MemberApplication *data);
/** @brief Report pending applications under their own heading without a state column.
 * @param[in,out] r Job result receiving the listing and application display mode.
 * @param[in] page Authorized applications and continuation position.
 */
void board_reply_applications(BoardResult *r, const MemberPage *page);
/** @brief Report one member without a page cursor.
 * @param[in,out] r Job result receiving the member detail.
 * @param[in] member Authorized member summary.
 */
void board_reply_member(BoardResult *r, const MemberSummary *member);
/** @brief Publish the member directory with a continuation cursor.
 * @param[in,out] r Job result receiving the directory page.
 * @param[in] page Authorized member summaries and continuation position.
 */
void board_reply_members(BoardResult *r, const MemberPage *page);
/** @brief Report a rights snapshot without applying or interpreting permissions.
 * @param[in,out] r Job result receiving the rights copy and display mode.
 * @param[in] rights Authorized rights snapshot.
 */
void board_reply_rights(BoardResult *r, const MemberRights *rights);

#endif
