#ifndef LINER_MEMBER_FRAME_H
#define LINER_MEMBER_FRAME_H

/** @file
 * @brief RTMEMB01 byte lengths shared by the journal and SQLite codec.
 * Only drafts may extend past the fixed member row.
 */
#include "content_limits.h"
#include "record_bytes.h"

enum {
    MEMBER_ROW_BYTES = 128,
    MEMBER_CHECKSUM_BYTES = 4,
    MEMBER_LEVEL_GROUP_OFFSET = 12,
    MEMBER_GROUP_OFFSET = 8,
    MEMBER_GROUP_WORDS = 4,
    MEMBER_DRAFT_TITLE_OFFSET = 32,
    MEMBER_DRAFT_BODY_OFFSET = MEMBER_DRAFT_TITLE_OFFSET + 80,
    MEMBER_DRAFT_BASE = MEMBER_DRAFT_BODY_OFFSET + MEMBER_CHECKSUM_BYTES,
    MEMBER_DRAFT_FIXED_LIMIT = 1024,
    MEMBER_DRAFT_FIXED_SIZE = MEMBER_ROW_BYTES + MEMBER_DRAFT_FIXED_LIMIT
};

/** G uses four words for groups 1..100. The last word holds only groups 97..100.
 * Inspect it before copying any fields into the replay result or writing a SQL row.
 */
static inline int member_frame_groups_valid(const unsigned char *row) {
    return record_get32(row + MEMBER_GROUP_OFFSET + 4 * (MEMBER_GROUP_WORDS - 1)) <= 15;
}

/** The event can be a full SQLite integer. Do not narrow it before comparison. */
static inline int member_frame_is_draft(int event) {
    return event == 'D' || event == 'd';
}

/** Count bytes for a validated draft including padding and checksum.
 * A compact snapshot may be shorter than a live D record for the same text.
 */
static inline size_t member_frame_draft_size(unsigned char tag, size_t body_len) {
    if (tag == 'D') {
        return MEMBER_DRAFT_FIXED_SIZE;
    }
    size_t size = MEMBER_DRAFT_BASE + body_len;
    return size < MEMBER_ROW_BYTES ? MEMBER_ROW_BYTES : size;
}

/** Inspect the first 28 bytes. Return zero for a non-draft or excessive body. */
static inline size_t member_frame_measure_draft(const unsigned char *row) {
    uint32_t length = record_get32(row + 24);
    if (!member_frame_is_draft(row[0]) ||
        length > (row[0] == 'D' ? MEMBER_DRAFT_FIXED_LIMIT : CONTENT_BODY)) {
        return 0;
    }
    return member_frame_draft_size(row[0], length);
}

#endif
