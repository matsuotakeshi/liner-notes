#ifndef LINER_EVENT_FRAME_H
#define LINER_EVENT_FRAME_H

/** @file
 * @brief Fixed event layouts used by both the append journals and SQLite.
 * Byte positions are relative to the record, including the four-byte event header.
 * The common sequence starts at byte 4. Event policy stays with each journal.
 */
#include "record_bytes.h"

/* Durable event journals (LNPROF01 through LNULOCK1). */
#define DJ_TEXT 3000
#define DJ_ROW 4096
#define DJ_TEXT_OFFSET 28
#define DJ_CHECKSUM_OFFSET (DJ_ROW - 4)
enum { DJ_ACTOR_OFFSET = 8, DJ_TARGET_OFFSET = 12, DJ_TIME_OFFSET = 16 };

/* RTMOD001 has no text area. */
enum {
    ACTION_TARGET_OFFSET = 8,
    ACTION_BOARD_OFFSET = 12,
    ACTION_ACTOR_OFFSET = 16,
    ACTION_TIME_OFFSET = 20,
    ACTION_CHECKSUM_OFFSET = 28,
    ACTION_BYTES = 32
};

/* RTEXTRA1 reserves space after the text for a timestamp and moderation anchor. */
enum {
    EXTRA_TARGET_OFFSET = 8,
    EXTRA_ACTOR_OFFSET = 12,
    EXTRA_TEXT_OFFSET = 20,
    EXTRA_TEXT_MAX = 320,
    EXTRA_TIME_OFFSET = EXTRA_TEXT_OFFSET + EXTRA_TEXT_MAX,
    EXTRA_ANCHOR_OFFSET = 348,
    EXTRA_PADDING_OFFSET = 352,
    EXTRA_CHECKSUM_OFFSET = 508,
    EXTRA_ROW_BYTES = 512
};

/** Check only unused text and trailing padding of a complete RTEXTRA1 row.
 * The caller bounds length and decides whether the metadata area is allowed.
 */
static inline int extra_frame_padding(const unsigned char *row, size_t length) {
    return record_zero_range(row, EXTRA_TEXT_OFFSET + length, EXTRA_TIME_OFFSET) &&
           record_zero_range(row, EXTRA_PADDING_OFFSET, EXTRA_CHECKSUM_OFFSET);
}

#endif
