/* Golden bytes are independent of the production encoder and its checksums. */
#include "board_record.h"
#include "record_bytes.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void board_bytes(int version, size_t body_size, size_t length, const unsigned char sum[4]) {
    static BoardRecordBuffer row;
    char body[1025];
    memset(body, 'X', sizeof(body));
    BoardRecord record = {
        .id = 0x12345678,
        .parent = 0x01020304,
        .board = 0xfedcba98u,
        .created = UINT64_C(0x2312345678),
        .title = "T",
        .title_size = 1,
        .body = body,
        .body_size = body_size,
        .author = "author",
        .author_size = 6,
    };
    memset(row.bytes, 0x5a, sizeof(row.bytes));
    assert(board_record_encode(version, &record, &row) == length);
    assert(row.bytes[length] == 0x5a);
    assert(!memcmp(row.bytes, "\x78\x56\x34", 3));
    assert(row.bytes[3] == (body_size == 1025 ? 0x92 : 0x12));
    assert(!memcmp(row.bytes + 4, "\x04\x03\x02\x01", 4));
    if (version >= 2) {
        size_t at = body_size == 1025 ? 1121 : 1120;
        assert(!memcmp(row.bytes + at, "\x78\x56\x34\x12\x23\0\0\0", 8));
    }
    if (version == 4) {
        assert(!memcmp(row.bytes + length - 8, "\x98\xba\xdc\xfe", 4));
    }
    assert(!memcmp(row.bytes + length - 4, sum, 4));
    assert(board_record_size(version, &row) == length);
    BoardRecord decoded = {0};
    assert(board_record_decode(version, &row, length, record.id, &decoded));
    assert(decoded.id == record.id && decoded.parent == record.parent);
    assert(decoded.created == (version >= 2 ? record.created : 0));
    assert(decoded.board == (version == 4 ? record.board : 1));
    assert(decoded.body_size == body_size && !memcmp(decoded.body, body, body_size));
    row.bytes[length - 1] ^= 0x80;
    decoded.id = 0;
    assert(!board_record_decode(version, &row, length, record.id, &decoded));
    assert(decoded.id == 0);
}

static void primitive_bytes(void) {
    unsigned char row[10];
    memset(row, 0x5a, sizeof(row));
    record_put32(row + 1, UINT32_MAX);
    assert(!memcmp(row, "\x5a\xff\xff\xff\xff\x5a", 6));
    assert(record_get32(row + 1) == UINT32_MAX);
    record_put64(row + 1, UINT64_C(0xfedcba9876543210));
    assert(!memcmp(row, "\x5a\x10\x32\x54\x76\x98\xba\xdc\xfe\x5a", 10));
    assert(record_get64(row + 1) == UINT64_C(0xfedcba9876543210));
    record_put64(row + 1, 0);
    assert(record_get64(row + 1) == 0);
    assert(record_fnv1a(row, 0) == 0x811c9dc5u);
    assert(record_fnv1a((const unsigned char *)"foobar", 6) == 0xbf9cf968u);
}

int main(void) {
    primitive_bytes();
    board_bytes(1, 1, 1124, (const unsigned char[]){0x69, 0x80, 0xf1, 0x24});
    board_bytes(2, 1, 1132, (const unsigned char[]){0xca, 0xe7, 0xff, 0x59});
    board_bytes(3, 1, 1164, (const unsigned char[]){0x05, 0x1d, 0x88, 0xdb});
    board_bytes(4, 1, 1168, (const unsigned char[]){0x0d, 0xc9, 0xb4, 0x70});
    board_bytes(4, 1025, 1169, (const unsigned char[]){0xd7, 0xe7, 0x4a, 0x08});
    puts("PASS: fixed and compact article layouts, timestamp, checksum and corrupt tail");
    return 0;
}
