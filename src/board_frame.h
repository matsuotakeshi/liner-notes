#ifndef LINER_BOARD_FRAME_H
#define LINER_BOARD_FRAME_H

/** @file
 * @brief RTBOARD wire layout for both journal I/O and SQLite column projection.
 * RTBOARD5 adds required sidecars but still uses version 4 article frames.
 */
#include "content_limits.h"
#include "record_bytes.h"

#define BOARD_COMPACT_FLAG 0x80000000u

enum {
    BOARD_RECORD_PREFIX = 16,
    BOARD_RECORD_TITLE = 80,
    BOARD_RECORD_AUTHOR = 32,
    BOARD_RECORD_BODY_OFFSET = BOARD_RECORD_PREFIX + BOARD_RECORD_TITLE,
    BOARD_RECORD_FIXED_BODY = 1024,
    BOARD_TIME_BYTES = 8,
    BOARD_NUMBER_BYTES = 4,
    BOARD_CHECKSUM_BYTES = 4,
    /* In the trailer the timestamp precedes the author and board number. */
    BOARD_AUTHOR_OFFSET = BOARD_TIME_BYTES,
    BOARD_NUMBER_OFFSET = BOARD_AUTHOR_OFFSET + BOARD_RECORD_AUTHOR,
    BOARD_V4_TRAILER = BOARD_NUMBER_OFFSET + BOARD_NUMBER_BYTES + BOARD_CHECKSUM_BYTES,
    BOARD_V4_BASE = BOARD_RECORD_BODY_OFFSET + BOARD_V4_TRAILER
};

/** Count the trailer of a validated version, including its checksum. */
static inline size_t board_frame_trailer(int version) {
    if (version == 4) {
        return BOARD_V4_TRAILER;
    }
    return BOARD_CHECKSUM_BYTES + (version >= 2 ? BOARD_TIME_BYTES : 0) +
           (version >= 3 ? BOARD_RECORD_AUTHOR : 0);
}

/** Return bytes to reserve, or zero for an invalid layout or excessive body.
 * Short compact records are valid on replay even when a new post would use a fixed row.
 */
static inline size_t board_frame_size(int version, int compact, size_t body_size) {
    if (version < 1 || version > 4 || (compact && version != 4) ||
        body_size > (compact ? CONTENT_BODY : BOARD_RECORD_FIXED_BODY)) {
        return 0;
    }
    size_t stored = compact ? body_size : BOARD_RECORD_FIXED_BODY;
    return BOARD_RECORD_BODY_OFFSET + stored + board_frame_trailer(version);
}

/** Read only the 16-byte prefix. Content and checksum validation belong to replay. */
static inline size_t board_frame_measure(int version, const unsigned char *row) {
    int compact = (record_get32(row) & BOARD_COMPACT_FLAG) != 0;
    return board_frame_size(version, compact, record_get32(row + 12));
}

#endif
