/** @file
 * @brief Framing shared by profile fields and board information journals.
 */
#ifndef LINER_JOURNAL_TEXT_H
#define LINER_JOURNAL_TEXT_H

#include "decimal_input.h"
#include "durable.h"
#include "utf8_scalar.h"

typedef struct {
    uint32_t target;
    uint32_t actor;
    size_t expected;
    size_t used;
    char *text;
} JournalText;

typedef enum { JOURNAL_TEXT_INVALID, JOURNAL_TEXT_MORE, JOURNAL_TEXT_COMPLETE } JournalTextStatus;

/** Read a canonical decimal component of an I or V record. Journal fields
 * have no sign, leading zeroes, or whitespace beyond the exact separator.
 * Return a pointer to the separator on success, otherwise leave out untouched. */
static inline const char *journal_text_number(const char *text, uint32_t limit, char separator,
                                              uint32_t *out) {
    uint32_t value;
    const char *end = decimal_prefix(text, 0, limit, &value);
    if (!end || *end != separator || (*text == '0' && end != text + 1)) {
        return NULL;
    }
    *out = value;
    return end;
}

/** Start an already identified I record. The store owns the scratch buffer
 * (including space for NUL) and keeps it alive until completion or close. */
static inline int journal_text_begin(JournalText *pending, const DurableRow *row, size_t expected,
                                     char *buffer, size_t capacity) {
    if (expected >= capacity) {
        return 0;
    }
    *pending = (JournalText){row->target, row->actor, expected, 0, buffer};
    buffer[0] = 0;
    return 1;
}

/** Consume a J fragment or check the terminal E without publishing anything.
 * The store validates the complete text and clears target only after applying it.
 * A nonzero target at EOF identifies an incomplete change. */
static inline JournalTextStatus journal_text_next(JournalText *pending, const DurableRow *row) {
    if (!pending->target || row->target != pending->target || row->actor != pending->actor) {
        return JOURNAL_TEXT_INVALID;
    }
    if (row->kind == 'E' && !*row->text && pending->used == pending->expected) {
        return JOURNAL_TEXT_COMPLETE;
    }
    size_t bytes = strlen(row->text);
    if (row->kind != 'J' || !bytes || bytes > pending->expected - pending->used) {
        return JOURNAL_TEXT_INVALID;
    }
    memcpy(pending->text + pending->used, row->text, bytes + 1);
    pending->used += bytes;
    return JOURNAL_TEXT_MORE;
}

/** Append a complete change using the store's own per-row write and replay rules.
 * @param row Reusable record with actor, target and store-specific header text.
 * @param body Borrowed, validated text, available through the last append.
 * @param bytes Body size in bytes excluding the terminator.
 * @param append Synchronous store callback. It must not retain the record.
 * @return Zero at the first failed row. Never send E after an earlier failure.
 */
static inline int journal_text_write(DurableRow *row, const char *body, size_t bytes,
                                     int (*append)(DurableRow *)) {
    row->kind = 'I';
    if (!append(row)) {
        return 0;
    }
    for (size_t offset = 0; offset < bytes;) {
        row->kind = 'J';
        size_t used = utf8_copy_chunk(row->text, sizeof(row->text), body + offset, bytes - offset);
        if (!used || !append(row)) {
            return 0;
        }
        offset += used;
    }
    row->kind = 'E';
    row->text[0] = 0;
    return append(row);
}

#endif
