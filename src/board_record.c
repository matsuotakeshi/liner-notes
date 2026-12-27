#include "board_record.h"
#include "record_bytes.h"
#include <string.h>

size_t board_record_size(int version, const BoardRecordBuffer *buffer) {
    return board_frame_measure(version, buffer->bytes);
}

int board_record_decode(int version, const BoardRecordBuffer *buffer, size_t length,
                        uint32_t expected_id, BoardRecord *out) {
    if (length < BOARD_RECORD_PREFIX || length != board_record_size(version, buffer)) {
        return 0;
    }
    const unsigned char *raw = buffer->bytes;
    BoardRecord record = {
        .id = record_get32(raw) & ~BOARD_COMPACT_FLAG,
        .parent = record_get32(raw + 4),
        .title_size = record_get32(raw + 8),
        .body_size = record_get32(raw + 12),
        .title = (const char *)raw + BOARD_RECORD_PREFIX,
        .body = (const char *)raw + BOARD_RECORD_BODY_OFFSET,
        .board = 1,
    };
    size_t payload = length - BOARD_CHECKSUM_BYTES;
    if (record.id != expected_id || record.parent >= record.id || !record.title_size ||
        record.title_size > BOARD_RECORD_TITLE || !record.body_size ||
        record_fnv1a(raw, payload) != record_get32(raw + payload) ||
        memchr(record.title, 0, record.title_size) || memchr(record.body, 0, record.body_size)) {
        return 0;
    }
    const unsigned char *trailer = raw + length - board_frame_trailer(version);
    if (version >= 2) {
        record.created = record_get64(trailer);
        if (record.created > 253402300799ULL) {
            return 0;
        }
    }
    if (version >= 3) {
        record.author = (const char *)trailer + BOARD_AUTHOR_OFFSET;
        record.author_size = BOARD_RECORD_AUTHOR;
    }
    if (version == 4) {
        record.board = record_get32(trailer + BOARD_NUMBER_OFFSET);
    }
    *out = record;
    return 1;
}

size_t board_record_encode(int version, const BoardRecord *record, BoardRecordBuffer *buffer) {
    int compact = record->body_size > BOARD_RECORD_FIXED_BODY;
    size_t length = board_frame_size(version, compact, record->body_size);
    if (!length || !record->title_size || record->title_size > BOARD_RECORD_TITLE ||
        !record->body_size || (version >= 3 && record->author_size > BOARD_RECORD_AUTHOR)) {
        return 0;
    }
    unsigned char *raw = buffer->bytes;
    memset(raw, 0, length);
    record_put32(raw, record->id | (compact ? BOARD_COMPACT_FLAG : 0));
    record_put32(raw + 4, record->parent);
    record_put32(raw + 8, (uint32_t)record->title_size);
    record_put32(raw + 12, (uint32_t)record->body_size);
    memcpy(raw + BOARD_RECORD_PREFIX, record->title, record->title_size);
    memcpy(raw + BOARD_RECORD_BODY_OFFSET, record->body, record->body_size);
    unsigned char *trailer = raw + length - board_frame_trailer(version);
    if (version >= 2) {
        record_put64(trailer, record->created);
    }
    if (version >= 3 && record->author_size) {
        memcpy(trailer + BOARD_AUTHOR_OFFSET, record->author, record->author_size);
    }
    if (version == 4) {
        record_put32(trailer + BOARD_NUMBER_OFFSET, record->board);
    }
    size_t payload = length - BOARD_CHECKSUM_BYTES;
    record_put32(raw + payload, record_fnv1a(raw, payload));
    return length;
}
