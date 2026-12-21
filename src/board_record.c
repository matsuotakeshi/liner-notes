#include "board_record.h"
#include "record_bytes.h"
#include <string.h>

#define COMPACT_FLAG 0x80000000u

enum {
    TIME_BYTES = 8,
    BOARD_BYTES = 4,
    CHECKSUM_BYTES = 4,
    AUTHOR_OFFSET = TIME_BYTES,
    BOARD_OFFSET = AUTHOR_OFFSET + BOARD_RECORD_AUTHOR
};

static size_t trailer_size(int version) {
    return CHECKSUM_BYTES + (version >= 2 ? TIME_BYTES : 0) +
           (version >= 3 ? BOARD_RECORD_AUTHOR : 0) + (version == 4 ? BOARD_BYTES : 0);
}

/* A compact record can also have a short body. Replay follows the stored
 * flag, while new posts use compact storage only above the legacy limit. */
static size_t record_size(int version, int compact, size_t body_size) {
    if (version < 1 || version > 4 || (compact && version != 4) ||
        body_size > (compact ? CONTENT_BODY : BOARD_RECORD_FIXED_BODY)) {
        return 0;
    }
    size_t stored = compact ? body_size : BOARD_RECORD_FIXED_BODY;
    return BOARD_RECORD_BODY_OFFSET + stored + trailer_size(version);
}

size_t board_record_size(int version, const BoardRecordBuffer *buffer) {
    int compact = (record_get32(buffer->bytes) & COMPACT_FLAG) != 0;
    return record_size(version, compact, record_get32(buffer->bytes + 12));
}

int board_record_decode(int version, const BoardRecordBuffer *buffer, size_t length,
                        uint32_t expected_id, BoardRecord *out) {
    if (length < BOARD_RECORD_PREFIX || length != board_record_size(version, buffer)) {
        return 0;
    }
    const unsigned char *raw = buffer->bytes;
    BoardRecord record = {
        .id = record_get32(raw) & ~COMPACT_FLAG,
        .parent = record_get32(raw + 4),
        .title_size = record_get32(raw + 8),
        .body_size = record_get32(raw + 12),
        .title = (const char *)raw + BOARD_RECORD_PREFIX,
        .body = (const char *)raw + BOARD_RECORD_BODY_OFFSET,
        .board = 1,
    };
    size_t payload = length - CHECKSUM_BYTES;
    if (record.id != expected_id || record.parent >= record.id || !record.title_size ||
        record.title_size > BOARD_RECORD_TITLE || !record.body_size ||
        record_fnv1a(raw, payload) != record_get32(raw + payload) ||
        memchr(record.title, 0, record.title_size) || memchr(record.body, 0, record.body_size)) {
        return 0;
    }
    const unsigned char *trailer = raw + length - trailer_size(version);
    if (version >= 2) {
        record.created = record_get64(trailer);
        if (record.created > 253402300799ULL) {
            return 0;
        }
    }
    if (version >= 3) {
        record.author = (const char *)trailer + AUTHOR_OFFSET;
        record.author_size = BOARD_RECORD_AUTHOR;
    }
    if (version == 4) {
        record.board = record_get32(trailer + BOARD_OFFSET);
    }
    *out = record;
    return 1;
}

size_t board_record_encode(int version, const BoardRecord *record, BoardRecordBuffer *buffer) {
    int compact = record->body_size > BOARD_RECORD_FIXED_BODY;
    size_t length = record_size(version, compact, record->body_size);
    if (!length || !record->title_size || record->title_size > BOARD_RECORD_TITLE ||
        !record->body_size || (version >= 3 && record->author_size > BOARD_RECORD_AUTHOR)) {
        return 0;
    }
    unsigned char *raw = buffer->bytes;
    memset(raw, 0, length);
    record_put32(raw, record->id | (compact ? COMPACT_FLAG : 0));
    record_put32(raw + 4, record->parent);
    record_put32(raw + 8, (uint32_t)record->title_size);
    record_put32(raw + 12, (uint32_t)record->body_size);
    memcpy(raw + BOARD_RECORD_PREFIX, record->title, record->title_size);
    memcpy(raw + BOARD_RECORD_BODY_OFFSET, record->body, record->body_size);
    unsigned char *trailer = raw + length - trailer_size(version);
    if (version >= 2) {
        record_put64(trailer, record->created);
    }
    if (version >= 3 && record->author_size) {
        memcpy(trailer + AUTHOR_OFFSET, record->author, record->author_size);
    }
    if (version == 4) {
        record_put32(trailer + BOARD_OFFSET, record->board);
    }
    size_t payload = length - CHECKSUM_BYTES;
    record_put32(raw + payload, record_fnv1a(raw, payload));
    return length;
}
