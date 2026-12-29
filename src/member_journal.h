#ifndef LINER_MEMBER_JOURNAL_H
#define LINER_MEMBER_JOURNAL_H

/** @file
 * @brief Private access to the locked member journal for offline snapshots.
 * Keep the worker's account state, descriptor and failure latch in members.c.
 */
#include "member_index.h"
#include "members.h"

/** Seal the caller's row in place and write it to a borrowed descriptor.
 * Return zero on failure, possibly after a partial write. No seek or sync.
 */
int member_journal_write_row(int out, unsigned char *row, size_t size);

/** Copy the merged legacy and full settings from a borrowed account slot. */
PreferenceRecord member_journal_preferences(const User *user);

/** Read a borrowed slot under the source lock. A vacant draft returns zero
 * with its revision. A read error returns zero and marks the journal broken.
 */
int member_journal_read_draft(const DraftIndex *index, MemberDraft *draft);

/** Borrow the title and body of a validated draft until its next modification. */
MemberDraftRecord member_journal_draft_fields(const MemberDraft *draft);

#endif
