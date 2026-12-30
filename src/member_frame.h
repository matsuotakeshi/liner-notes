#ifndef LINER_MEMBER_FRAME_H
#define LINER_MEMBER_FRAME_H

/** @file
 * @brief RTMEMB01 byte lengths shared by the journal and SQLite codec.
 * Only drafts may extend past the fixed member row.
 */
#include "content_limits.h"
#include "record_bytes.h"

/** Byte offsets and capacity limits for journal rows, independent of the C ABI. */
enum {
    /** Minimum row size, including the checksum. */
    MEMBER_ROW_BYTES = 128,
    /** Length of the checksum at the end of each row. */
    MEMBER_CHECKSUM_BYTES = 4,
    /** Start of the group mask in an L row. */
    MEMBER_LEVEL_GROUP_OFFSET = 12,
    /** Start of the group words in a G row. */
    MEMBER_GROUP_OFFSET = 8,
    /** Number of 32-bit words for groups 1 through 100. */
    MEMBER_GROUP_WORDS = 4,
    /** First title byte in either draft layout. */
    MEMBER_DRAFT_TITLE_OFFSET = 32,
    /** First body byte after the reserved title space. */
    MEMBER_DRAFT_BODY_OFFSET = MEMBER_DRAFT_TITLE_OFFSET + 80,
    /** Compact draft overhead before minimum-size padding. */
    MEMBER_DRAFT_BASE = MEMBER_DRAFT_BODY_OFFSET + MEMBER_CHECKSUM_BYTES,
    /** Largest body accepted in a fixed D row, in bytes. */
    MEMBER_DRAFT_FIXED_LIMIT = 1024,
    /** Total size in bytes of every fixed D row. */
    MEMBER_DRAFT_FIXED_SIZE = MEMBER_ROW_BYTES + MEMBER_DRAFT_FIXED_LIMIT
};

/**
 * @brief Check the unused high bits of a G record before replay or conversion to SQLite.
 * @param[in] row Borrowed G record with at least 24 readable bytes.
 * @return Nonzero if the fourth word uses only the bits for groups 97 through 100.
 * @note The caller checks the tag, checksum and actor separately.
 */
static inline int member_frame_groups_valid(const unsigned char *row) {
    return record_get32(row + MEMBER_GROUP_OFFSET + 4 * (MEMBER_GROUP_WORDS - 1)) <= 15;
}

/**
 * @brief Classify a draft tag without truncating an integer from SQLite.
 * @param[in] event Event code as read by the caller.
 * @return Nonzero for exactly D (fixed) or d (compact).
 */
static inline int member_frame_is_draft(int event) {
    return event == 'D' || event == 'd';
}

/**
 * @brief Size an already validated draft including padding and checksum.
 * @param[in] tag D for fixed storage or d for compact storage.
 * @param[in] body_len Body bytes, at most MEMBER_DRAFT_FIXED_LIMIT for D or CONTENT_BODY for d.
 * @return The fixed size for D, otherwise at least MEMBER_ROW_BYTES.
 * @see member_frame_measure_draft
 */
static inline size_t member_frame_draft_size(unsigned char tag, size_t body_len) {
    if (tag == 'D') {
        return MEMBER_DRAFT_FIXED_SIZE;
    }
    size_t size = MEMBER_DRAFT_BASE + body_len;
    return size < MEMBER_ROW_BYTES ? MEMBER_ROW_BYTES : size;
}

/**
 * @brief Determine how many bytes to read before validating a draft.
 * @param[in] row Borrowed prefix with at least 28 readable bytes.
 * @return Total row size or zero for a non-draft or an excessive body length.
 * @note This checks neither the availability of the remaining bytes nor their checksum.
 */
static inline size_t member_frame_measure_draft(const unsigned char *row) {
    uint32_t length = record_get32(row + 24);
    if (!member_frame_is_draft(row[0]) ||
        length > (row[0] == 'D' ? MEMBER_DRAFT_FIXED_LIMIT : CONTENT_BODY)) {
        return 0;
    }
    return member_frame_draft_size(row[0], length);
}

#endif
