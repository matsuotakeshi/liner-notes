/* Golden bytes are independent of the production encoder and its checksums. */
#include "board_record.h"
#include "content_limits.h"
#include "member_record.h"
#include "journal_number.h"
#include "decimal_input.h"
#include "record_bytes.h"
#include "record_frame_cases.h"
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
    assert(decoded.title == (const char *)row.bytes + 16 && decoded.title_size == 1);
    assert(decoded.body == (const char *)row.bytes + 96);
    if (version >= 3) {
        assert(decoded.author_size == 32 && !memcmp(decoded.author, "author", 6));
        assert(decoded.author == (const char *)row.bytes + length - (version == 4 ? 40 : 36));
    } else {
        assert(!decoded.author && !decoded.author_size);
    }
    /* A rejected frame must not replace an existing view, even partially. */
    BoardRecord previous = {.id = 73, .body = "previous", .body_size = 8};
    assert(!board_record_decode(version, &row, length - 1, record.id, &previous));
    assert(!board_record_decode(version, &row, length, record.id + 1, &previous));
    assert(previous.id == 73 && previous.body_size == 8 && !strcmp(previous.body, "previous"));
    row.bytes[length - 1] ^= 0x80;
    decoded.id = 0;
    assert(!board_record_decode(version, &row, length, record.id, &decoded));
    assert(decoded.id == 0);
}

static void journal_frame_sizes(void) {
    static BoardRecordBuffer row;
    unsigned char draft[128] = {0};
    for (size_t i = 0; i < sizeof(frame_cases) / sizeof(frame_cases[0]); ++i) {
        record_put32(row.bytes + 12, frame_cases[i].body);
        record_put32(row.bytes, 1);
        assert(board_record_size(4, &row) == frame_cases[i].article_fixed);
        record_put32(row.bytes, 0x80000001u);
        assert(board_record_size(4, &row) == frame_cases[i].article_compact);
        for (int version = 1; version <= 3; ++version) {
            assert(!board_record_size(version, &row));
        }
        record_put32(draft + 24, frame_cases[i].body);
        draft[0] = 'D';
        assert(member_record_draft_size(draft) == frame_cases[i].draft_fixed);
        draft[0] = 'd';
        assert(member_record_draft_size(draft) == frame_cases[i].draft_compact);
    }
    record_put32(row.bytes + 12, 1);
    record_put32(row.bytes, 1);
    assert(!board_record_size(0, &row));
    assert(!board_record_size(5, &row));
    record_put32(draft + 24, 0);
    draft[0] = 'A';
    assert(!member_record_draft_size(draft));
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
    assert(record_zero_range(row, 1, 9) && record_zero_range(row, 9, 9));
    assert(!record_zero_range(row, 0, 9) && !record_zero_range(row, 1, 10));
    assert(record_fnv1a(row, 0) == 0x811c9dc5u);
    assert(record_fnv1a((const unsigned char *)"foobar", 6) == 0xbf9cf968u);
}

static void account_bytes(void) {
    unsigned char row[128], salt[16], hash[32];
    memset(row, 0xaa, sizeof(row));
    memset(salt, 0x71, sizeof(salt));
    memset(hash, 0x39, sizeof(hash));
    unsigned char want[128] = {'J', 1, 0, 0, 0x34, 0x12, 0, 0, 'a', 'b'};
    memset(want + 40, 0x71, 16);
    memset(want + 56, 0x39, 32);
    memcpy(want + 88, "\xc0\x27\x09", 3);
    member_record_account(row, 0x1234, 1, "ab", salt, hash);
    assert(!memcmp(row, want, sizeof(row)));
    want[0] = 'A';
    want[1] = 0;
    member_record_account(row, 0x1234, 0, "ab", salt, hash);
    assert(!memcmp(row, want, sizeof(row)));
    member_record_profile(row, 1);
    assert(!memcmp(row, (const unsigned char[128]){'p', 0, 0, 0, 1}, sizeof(row)));
}

static void member_event_bytes(void) {
    unsigned char row[128];
    memset(row, 0xaa, sizeof(row));
    const uint64_t when = UINT64_C(0x0123456789);
    const unsigned char removed[128] = {'X', 0, 0, 0, 3, 0,    0,    0,    4,    0, 0,
                                        0,   2, 0, 0, 0, 0x89, 0x67, 0x45, 0x23, 1};
    member_record_removal(row, 3, 4, 2, when);
    assert(!memcmp(row, removed, sizeof(row)));
    const unsigned char read[128] = {'R', 0, 0, 0, 3, 0, 0, 0, 0xfe, 0xff, 0xff, 0x7f, 1};
    member_record_seen(row, 3, 0x7ffffffe, 1);
    assert(!memcmp(row, read, sizeof(row)));
    const unsigned char mute[128] = {'M', 0, 0, 0, 3, 0, 0, 0, 1, 0, 0, 0, 2};
    member_record_notification(row, 3, (NotificationRecord){.tag = 'M', .enabled = 1, .target = 2});
    assert(!memcmp(row, mute, sizeof(row)));
    const PreferenceRecord settings = {.language = 1, .columns = 80, .rows = 24};
    const unsigned char pref[128] = {'f', 0, 0, 0, 3, 0, 0, 0, 1, 0, 0, 0, 80, 0, 0, 0, 24};
    member_record_preferences(row, 3, &settings);
    assert(!memcmp(row, pref, sizeof(row)));
}

/* Decoding must not partially overwrite a previous successful result. */
static void preference_rows(void) {
    unsigned char row[128];
    PreferenceRecord out = {0};
    const PreferenceRecord full = {1, 0, 1, 240, 100, 15};
    member_record_preferences(row, 42, &full);
    assert(member_record_read_preferences(row, &out));
    assert(out.language == 1 && out.pager == 0 && out.editor == 1);
    assert(out.columns == 240 && out.rows == 100 && out.aux == 15);

    const PreferenceRecord legacy = {.pager = 1};
    member_record_preferences(row, 42, &legacy);
    row[0] = 'f';
    assert(!member_record_read_preferences(row, &out));
    row[0] = 'p';
    assert(!member_record_read_preferences(row, &out));
    assert(out.language == 1 && out.pager == 0 && out.editor == 1);
    assert(out.columns == 240 && out.rows == 100 && out.aux == 15);

    row[0] = 'F';
    assert(member_record_read_preferences(row, &out));
    assert(out.language == 0 && out.pager == 1 && out.editor == 0);
    assert(!out.columns && !out.rows && !out.aux);
}

static void notification_rows(void) {
    unsigned char row[128];
    NotificationRecord event = {0};
    member_record_notification(
        row, 9, (NotificationRecord){.tag = 'M', .enabled = 1, .target = UINT32_C(0x12345678)});
    assert(member_record_read_notification(row, &event));
    assert(event.tag == 'M' && event.enabled == 1 && event.target == UINT32_C(0x12345678));

    row[0] = 'N';
    assert(!member_record_read_notification(row, &event));
    row[0] = 'C';
    assert(!member_record_read_notification(row, &event));
    assert(event.tag == 'M' && event.enabled == 1 && event.target == UINT32_C(0x12345678));

    member_record_notification(row, 9, (NotificationRecord){.tag = 'N', .enabled = 0, .target = 0});
    assert(member_record_read_notification(row, &event));
    assert(event.tag == 'N' && !event.enabled && !event.target);
    row[0] = 'C';
    assert(member_record_read_notification(row, &event));
    assert(event.tag == 'C' && !event.enabled && !event.target);
    row[0] = 'F';
    assert(!member_record_read_notification(row, &event));
}

static void password_headers(void) {
    unsigned char row[128];
    unsigned char want[128] = {'Q', 0, 0, 0, 1, 0, 0, 0, 2};
    const uint64_t when = UINT64_C(0x0123456789);
    memset(row, 0xaa, sizeof(row));
    memcpy(want + 12, "\x89\x67\x45\x23\x01", 5);
    memcpy(want + 88, "\xc0\x27\x09", 3);
    member_record_password_init(row, 1, 2, when);
    assert(!memcmp(row, want, sizeof(row)));
    want[0] = 'P';
    memset(want + 8, 0, 12);
    member_record_password_init(row, 1, 0, when);
    assert(!memcmp(row, want, sizeof(row)));
}

/** Each reader must reject other tags and leave its last valid result intact. */
/* The 28 reserved bits are rejected on replay, never silently masked. */
static void member_group_bits(void) {
    for (unsigned i = 0; i < 128; i++) {
        unsigned char row[128];
        uint32_t words[4] = {0};
        words[i / 32] = UINT32_C(1) << (i % 32);
        member_record_groups(row, 1, 3, words, 0);
        assert(row[8 + i / 8] == (1u << (i % 8)));
        MemberGroupsRecord groups = {.actor = 7};
        if (i < 100) {
            assert(member_record_read_groups(row, &groups));
            assert(groups.actor == 3 && !memcmp(groups.words, words, sizeof(words)));
        } else {
            assert(!member_record_read_groups(row, &groups));
            assert(groups.actor == 7);
        }
        if (i < 32) {
            MemberRightsRecord level;
            member_record_level(row, 1, 3, 5, words[0], 0);
            assert(row[12 + i / 8] == (1u << (i % 8)));
            assert(member_record_read_rights(row, &level) && level.groups == words[0]);
            member_record_approval(row, 1, 3, 0);
            row[12 + i / 8] = (unsigned char)(1u << (i % 8));
            assert(!member_record_read_rights(row, &level));
        }
    }
}

static void member_rights_readers(void) {
    unsigned char row[128];
    MemberRightsRecord rights;
    MemberGroupsRecord groups;
    MemberGroupMoveRecord move;
    const uint32_t words[4] = {UINT32_MAX, 2, 4, 15};

    member_record_group_move(row, 100, 32, 2, MEMBER_TIME_MAX);
    assert(member_record_read_group_move(row, &move));
    assert(move.from == 100 && move.to == 32 && move.actor == 2);
    member_record_group_move(row, 1, 2, 3, MEMBER_TIME_MAX + 1);
    assert(!member_record_read_group_move(row, &move));

    member_record_groups(row, 1, 3, words, 0);
    assert(!member_record_read_group_move(row, &move));
    assert(move.from == 100 && move.to == 32 && move.actor == 2);
    assert(member_record_read_groups(row, &groups));
    assert(groups.actor == 3 && !memcmp(groups.words, words, sizeof(words)));
    row[20] = 16;
    row[24] = 4;
    assert(!member_record_read_groups(row, &groups));

    member_record_level(row, 1, 4, 5, UINT32_MAX, 0);
    assert(!member_record_read_groups(row, &groups));
    assert(groups.actor == 3 && !memcmp(groups.words, words, sizeof(words)));
    assert(member_record_read_rights(row, &rights));
    assert(rights.level == 5 && rights.groups == UINT32_MAX && rights.actor == 4);
    row[8] = 6;
    assert(!member_record_read_rights(row, &rights));
    row[8] = 0;
    row[0] = 'V';
    assert(!member_record_read_rights(row, &rights));
    member_record_level(row, 1, 3, 1, 0, 0);
    row[0] = 'V';
    assert(!member_record_read_rights(row, &rights));
    row[0] = 'G';
    assert(!member_record_read_rights(row, &rights));
    assert(rights.level == 5 && rights.groups == UINT32_MAX && rights.actor == 4);
    member_record_approval(row, 1, 3, 0);
    assert(member_record_read_rights(row, &rights));
    assert(!rights.level && !rights.groups && rights.actor == 3);
}

static void member_rights_bytes(void) {
    const uint64_t when = UINT64_C(0x0123456789);
    const uint32_t words[4] = {0x80000001u, 2, 4, 8};
    unsigned char row[128], want[128] = {'G', 0, 0, 0, 3, 0, 0, 0, 1, 0, 0, 0x80};
    memset(row, 0xaa, sizeof(row));
    want[12] = 2;
    want[16] = 4;
    want[20] = 8;
    want[24] = 2;
    memcpy(want + 28, "\x89\x67\x45\x23\x01", 5);
    member_record_groups(row, 3, 2, words, when);
    assert(!memcmp(row, want, sizeof(row)));
    memset(want + 8, 0, sizeof(want) - 8);
    want[0] = 'L';
    want[8] = 5;
    want[12] = 1;
    want[15] = 0x80;
    want[16] = 2;
    memcpy(want + 20, "\x89\x67\x45\x23\x01", 5);
    member_record_level(row, 3, 2, 5, words[0], when);
    assert(!memcmp(row, want, sizeof(row)));
    want[0] = 'V';
    memset(want + 8, 0, 8);
    member_record_approval(row, 3, 2, when);
    assert(!memcmp(row, want, sizeof(row)));
    memset(want, 0, sizeof(want));
    want[0] = 'g';
    want[4] = 100;
    want[8] = 32;
    want[12] = 2;
    memcpy(want + 16, "\x89\x67\x45\x23\x01", 5);
    member_record_group_move(row, 100, 32, 2, when);
    assert(!memcmp(row, want, sizeof(row)));
}

static void member_draft_bytes(void) {
    static unsigned char row[CONTENT_BODY + 128];
    const MemberDraftRecord value = {
        .board = 2,
        .parent = 1,
        .title = (const unsigned char *)"T",
        .body = (const unsigned char *)"A\r\n",
        .title_len = 1,
        .body_len = 3,
    };
    unsigned char want[1152] = {'D', 1, 0, 0, 7, 0, 0, 0, 2, 0, 0, 0, 1};
    want[16] = 5;
    want[20] = 1;
    want[24] = 3;
    want[32] = 'T';
    memcpy(want + 112, "A\r\n", 3);
    assert(member_record_draft_valid(&value));
    memset(row, 0x5a, sizeof(row));
    assert(member_record_draft(row, 7, 5, &value, MEMBER_DRAFT_LIVE) == sizeof(want));
    assert(!memcmp(row, want, sizeof(want)) && row[1152] == 0x5a);
    want[0] = 'd';
    want[16] = 1;
    row[128] = 0x5a;
    assert(member_record_draft(row, 7, 1, &value, MEMBER_DRAFT_SNAPSHOT) == 128);
    assert(!memcmp(row, want, 128) && row[128] == 0x5a);
    uint32_t revision = 0;
    assert(member_record_draft_size(row) == 128);
    assert(member_record_draft_header(row, &revision) && revision == 1);
    MemberDraftRecord decoded = {0};
    assert(member_record_read_draft(row, 128, &decoded));
    assert(decoded.title == row + 32 && decoded.body == row + 112);
    assert(decoded.title_len == 1 && decoded.body_len == 3);
    decoded.board = 99;
    assert(!member_record_read_draft(row, 127, &decoded));
    assert(!member_record_read_draft(row, 129, &decoded));
    row[115] = 1;
    assert(!member_record_read_draft(row, 128, &decoded) && decoded.board == 99);
    row[1] = 2;
    revision = 7;
    assert(!member_record_draft_header(row, &revision) && revision == 7);
}

static void member_checksums(void) {
    unsigned char row[129] = {0};
    member_record_profile(row, 42);
    unsigned char original[sizeof(row)];
    memcpy(original, row, sizeof(row));
    uint32_t key = 77;
    for (size_t size = 0; size < 128; size++) {
        assert(!member_record_seal(row, size));
        assert(!member_record_checked_key(row, size, &key) && key == 77);
    }
    assert(!memcmp(row, original, sizeof(row)));
    row[128] = 0x5a;
    assert(member_record_seal(row, 128) && row[128] == 0x5a);
    assert(member_record_checked_key(row, 128, &key) && key == 42);
    row[4] ^= 1;
    assert(!member_record_checked_key(row, 128, &key) && key == 42);
}

/* Command fields allow padding. Journal fields require canonical spelling.
 * Neither may consume an overflowing number or publish a partial field. */
static void decimal_contracts(void) {
    const char *line = "0004294967295 tail";
    uint32_t field = 5;
    const char *end = decimal_prefix(line, 0, UINT32_MAX, &field);
    assert(end && !strcmp(end, " tail") && field == UINT32_MAX);
    field = 5;
    const char *cursor = line;
    assert(!journal_number32(&cursor, UINT32_MAX, ' ', &field));
    assert(cursor == line && field == 5);
    assert(!decimal_bounded_field("0", 1, 7, &field) && field == 5);
    assert(!decimal_bounded_field("007x", 1, 7, &field) && field == 5);
    assert(!decimal_prefix("4294967296", 0, UINT32_MAX, &field) && field == 5);
    assert(decimal_bounded_field("007", 1, 7, &field) && field == 7);
    assert(!decimal_prefix("8", 0, 7, &field) && field == 7);
    assert(!decimal_prefix("1", 0, 0, &field) && field == 7);
}

/* A failed field must leave both the caller's cursor and destination intact. */
static void journal_ids(void) {
    const char *invalid[] = {"0 ", "01 ", "4294967296 ", "1x ", "-1 ", " 1"};
    uint32_t id = 5;
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        const char *cursor = invalid[i];
        assert(!journal_id32(&cursor, UINT32_MAX, ' ', &id));
        assert(cursor == invalid[i] && id == 5);
    }
    const char *cursor = "1 4294967295";
    assert(journal_id32(&cursor, 1, ' ', &id) && id == 1);
    const char *last = cursor;
    assert(!journal_id32(&cursor, UINT32_MAX - 1, '\0', &id));
    assert(cursor == last && id == 1);
    assert(journal_id32(&cursor, UINT32_MAX, '\0', &id) && id == UINT32_MAX && !*cursor);
}

static void journal_numbers(void) {
    static const char *const invalid[] = {
        "",
        "00",
        "01",
        "+1",
        "-1",
        " 1",
        "1 ",
        "1x",
        "18446744073709551616",
        "9999999999999999999999999999999999999999999999999999999999999999",
    };
    uint64_t value = 42;
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        const char *cursor = invalid[i];
        assert(!journal_number64(&cursor, UINT64_MAX, '\0', &value));
        assert(cursor == invalid[i] && value == 42);
    }
    const char *cursor = "0 18446744073709551615 100001";
    assert(journal_number64(&cursor, 0, ' ', &value) && !value);
    assert(journal_number64(&cursor, UINT64_MAX, ' ', &value) && value == UINT64_MAX);
    const char *last = cursor;
    assert(!journal_number64(&cursor, 100000, '\0', &value));
    assert(cursor == last && value == UINT64_MAX);
    assert(journal_number64(&cursor, 100001, '\0', &value) && value == 100001);
    assert(!*cursor);
    uint32_t field = 0;
    cursor = "4294967295 4294967296";
    assert(journal_number32(&cursor, UINT32_MAX, ' ', &field) && field == UINT32_MAX);
    last = cursor;
    assert(!journal_number32(&cursor, UINT32_MAX, '\0', &field));
    assert(cursor == last && field == UINT32_MAX);
    cursor = "0";
    assert(journal_number32(&cursor, 0, '\0', &field) && !field && !*cursor);
    puts("PASS: canonical journal numbers, overflow and cursor boundaries");
}

int main(void) {
    journal_frame_sizes();
    puts("PASS: article versions and draft frame sizes at journal boundaries");
    decimal_contracts();
    journal_numbers();
    journal_ids();
    member_checksums();
    primitive_bytes();
    account_bytes();
    member_event_bytes();
    preference_rows();
    notification_rows();
    member_group_bits();
    member_rights_readers();
    member_rights_bytes();
    password_headers();
    member_draft_bytes();
    puts("PASS: member account, read, notification, removal and rights record bytes");
    board_bytes(1, 1, 1124, (const unsigned char[]){0x69, 0x80, 0xf1, 0x24});
    board_bytes(2, 1, 1132, (const unsigned char[]){0xca, 0xe7, 0xff, 0x59});
    board_bytes(3, 1, 1164, (const unsigned char[]){0x05, 0x1d, 0x88, 0xdb});
    board_bytes(4, 1, 1168, (const unsigned char[]){0x0d, 0xc9, 0xb4, 0x70});
    board_bytes(4, 1025, 1169, (const unsigned char[]){0xd7, 0xe7, 0x4a, 0x08});
    puts("PASS: fixed and compact article layouts, timestamp, checksum and corrupt tail");
    return 0;
}
