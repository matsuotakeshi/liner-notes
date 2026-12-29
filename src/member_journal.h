#ifndef LINER_MEMBER_JOURNAL_H
#define LINER_MEMBER_JOURNAL_H

/** @file
 * @brief Private access to the locked member journal for offline snapshots.
 * Keep the worker's account state, descriptor and failure latch in members.c.
 */
#include "member_index.h"
#include "members.h"

/** @brief Seal a complete record and write at the current position.
 * @param[in] out Borrowed writable descriptor, already positioned by the caller.
 * @param[in,out] row Writable record including four reserved checksum bytes.
 * @param[in] size Total record length in bytes, including the checksum.
 * @return One on a complete write, zero on sealing or write failure.
 * @warning A failed write may be partial. The caller handles sync and failure state.
 */
int member_journal_write_row(int out, unsigned char *row, size_t size);

/** @brief Copy the current combination of legacy and full settings.
 * @param[in] user Borrowed account slot valid throughout the call.
 * @return Independent values, including zero dimensions from legacy settings.
 * @pre Check the slot's preferences flag to distinguish an unset record.
 */
PreferenceRecord member_journal_preferences(const User *user);

/** @brief Load a draft from the locked source journal.
 * @param[in] index Borrowed draft index belonging to the open source.
 * @param[out] draft Caller-owned storage. Discard contents on read failure.
 * @retval 1 A stored draft and its revision were copied.
 * @retval 0 Vacant slot with current revision, or a read failure.
 * @note A read failure sets the journal failure latch. Check members_broken().
 */
int member_journal_read_draft(const DraftIndex *index, MemberDraft *draft);

/** @brief Prepare the payload of a draft record without copying its strings.
 * @param[in] draft Validated draft with terminated title and body.
 * @return Record view with byte lengths excluding terminators. Its pointers
 * remain valid only while the draft is alive and unchanged.
 */
MemberDraftRecord member_journal_draft_fields(const MemberDraft *draft);

#endif
