#ifndef LINER_BOARD_RECORD_H
#define LINER_BOARD_RECORD_H

/** @file
 * @brief Private byte layout shared by article append and index replay.
 * RTBOARD5 keeps the version 4 layout. Store headers and I/O belong to board_journal.c.
 */
#include "board_frame.h"

/** Storage for one record including optional timestamp, author, board and checksum. */
typedef struct {
    unsigned char bytes[BOARD_V4_BASE + CONTENT_BODY];
} BoardRecordBuffer;

/** Borrowed byte spans. Decoded fields need not be terminated and live only
 * until the input buffer is reused. The author may be absent before version 3. */
typedef struct {
    uint32_t id, parent, board;
    uint64_t created;
    const char *title, *body, *author;
    size_t title_size, body_size, author_size;
} BoardRecord;

/** Read only the initialized prefix. Return the bounded total size or zero. */
size_t board_record_size(int version, const BoardRecordBuffer *buffer);

/** Validate a complete record against the next sequential ID. Leave out unchanged on failure. */
int board_record_decode(int version, const BoardRecordBuffer *buffer, size_t length,
                        uint32_t expected_id, BoardRecord *out);

/** Encode a checked post into independent storage. Return bytes written or zero. */
size_t board_record_encode(int version, const BoardRecord *record, BoardRecordBuffer *buffer);

#endif
