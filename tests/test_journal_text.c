/* Journal text is private until a matching end marker commits the whole change. */
#define _POSIX_C_SOURCE 200809L
#include "journal_text.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static DurableRow captured[4];
static unsigned calls;
static unsigned reject_at;

static int capture(DurableRow *row) {
    assert(calls < sizeof(captured) / sizeof(captured[0]));
    captured[calls++] = *row;
    return calls != reject_at;
}

static void rejected_record(const unsigned char *bytes, uint32_t previous) {
    DurableRow output;
    memset(&output, 0x5a, sizeof(output));
    unsigned char before[sizeof(output)];
    memcpy(before, &output, sizeof(before));
    assert(!dj_decode(bytes, previous, &output));
    assert(!memcmp(before, &output, sizeof(before)));
}

static void record_integrity(void) {
    unsigned char bytes[DJ_ROW];
    DurableRow row;
    assert(dj_encode(bytes, 'J', 1, 13, 45, UINT64_MAX, "abc", 3));
    assert(dj_decode(bytes, 0, &row));
    assert(row.kind == 'J' && row.sequence == 1 && row.actor == 13 && row.target == 45);
    assert(row.time == UINT64_MAX && !strcmp(row.text, "abc"));
    rejected_record(bytes, 1);
    rejected_record(bytes, UINT32_MAX);
    bytes[DJ_CHECKSUM_OFFSET] ^= 1;
    rejected_record(bytes, 0);

    /* Recompute the checksum so malformed text and padding fail independently. */
    bytes[DJ_TEXT_OFFSET + 3] = 'x';
    record_put32(bytes + DJ_CHECKSUM_OFFSET, dj_sum(bytes));
    rejected_record(bytes, 0);
    bytes[DJ_TEXT_OFFSET + 3] = 0;
    bytes[DJ_TEXT_OFFSET + 1] = 0;
    record_put32(bytes + DJ_CHECKSUM_OFFSET, dj_sum(bytes));
    rejected_record(bytes, 0);
}

static void split_text(void) {
    char body[DJ_TEXT + 3];
    memset(body, 'x', DJ_TEXT - 1);
    memcpy(body + DJ_TEXT - 1, "\xe3\x81\x82", 4);
    DurableRow start = {.actor = 13, .target = 45, .text = "header"};
    for (unsigned reject = 1; reject <= 4; reject++) {
        DurableRow row = start;
        calls = 0;
        reject_at = reject;
        assert(!journal_text_write(&row, body, sizeof(body) - 1, capture));
        assert(calls == reject);
    }

    calls = reject_at = 0;
    assert(journal_text_write(&start, body, sizeof(body) - 1, capture));
    assert(calls == 4);
    assert(captured[0].kind == 'I' && !strcmp(captured[0].text, "header"));
    assert(captured[1].kind == 'J' && strlen(captured[1].text) == DJ_TEXT - 1);
    assert(captured[2].kind == 'J' && !strcmp(captured[2].text, "\xe3\x81\x82"));
    assert(captured[3].kind == 'E' && !captured[3].text[0]);

    char buffer[sizeof(body)];
    JournalText pending;
    assert(journal_text_begin(&pending, &captured[0], sizeof(body) - 1, buffer, sizeof(buffer)));
    assert(journal_text_next(&pending, &captured[1]) == JOURNAL_TEXT_MORE);
    assert(journal_text_next(&pending, &captured[3]) == JOURNAL_TEXT_INVALID);
    assert(journal_text_next(&pending, &captured[2]) == JOURNAL_TEXT_MORE);
    assert(journal_text_next(&pending, &captured[3]) == JOURNAL_TEXT_COMPLETE);
    assert(pending.target == 45 && pending.actor == 13);
    assert(!memcmp(buffer, body, sizeof(body)));
}

static void invalid_fragments(void) {
    DurableRow start = {.kind = 'I', .actor = 1, .target = 2};
    char buffer[2] = "z";
    JournalText pending = {0};
    assert(!journal_text_begin(&pending, &start, 2, buffer, sizeof(buffer)));
    assert(!pending.target && !strcmp(buffer, "z"));
    assert(journal_text_begin(&pending, &start, 1, buffer, sizeof(buffer)));

    const DurableRow invalid[] = {
        {.kind = 'J', .actor = 3, .target = 2, .text = "x"},
        {.kind = 'J', .actor = 1, .target = 3, .text = "x"},
        {.kind = 'J', .actor = 1, .target = 2, .text = ""},
        {.kind = 'J', .actor = 1, .target = 2, .text = "xx"},
        {.kind = 'I', .actor = 1, .target = 2, .text = "x"},
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        assert(journal_text_next(&pending, &invalid[i]) == JOURNAL_TEXT_INVALID);
        assert(!pending.used && !buffer[0]);
    }

    DurableRow last = {.kind = 'J', .actor = 1, .target = 2, .text = "x"};
    assert(journal_text_next(&pending, &last) == JOURNAL_TEXT_MORE);
    last.kind = 'E';
    assert(journal_text_next(&pending, &last) == JOURNAL_TEXT_INVALID);
    last.text[0] = 0;
    assert(journal_text_next(&pending, &last) == JOURNAL_TEXT_COMPLETE);
    assert(pending.used == 1 && !strcmp(buffer, "x"));
}

static void empty_text(void) {
    DurableRow row = {.actor = 1, .target = 2};
    calls = reject_at = 0;
    assert(journal_text_write(&row, "", 0, capture));
    assert(calls == 2 && captured[0].kind == 'I' && captured[1].kind == 'E');
    char buffer[1];
    JournalText pending;
    assert(journal_text_begin(&pending, &captured[0], 0, buffer, sizeof(buffer)));
    assert(journal_text_next(&pending, &captured[1]) == JOURNAL_TEXT_COMPLETE);
    assert(!buffer[0]);
}

int main(void) {
    record_integrity();
    split_text();
    invalid_fragments();
    empty_text();
    puts("PASS: journal text boundaries, fragment ownership and interrupted writes");
    return 0;
}
