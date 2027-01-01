/** @file
 * @brief Framing shared by profile fields and board information journals.
 */
#ifndef LINER_JOURNAL_TEXT_H
#define LINER_JOURNAL_TEXT_H

#include "durable.h"
#include "utf8_scalar.h"

/** @brief Scratch state for one change being replayed by the owning store. */
typedef struct {
    uint32_t target; /**< Store key. Zero means there is no pending change. */
    uint32_t actor;  /**< Actor required on each subsequent row. */
    size_t expected; /**< Declared body size in bytes, excluding NUL. */
    size_t used;     /**< Bytes assembled so far. */
    char *text;      /**< Borrowed, NUL-terminated scratch buffer. */
} JournalText;

/** @brief Result of consuming a row after a text header. */
typedef enum {
    JOURNAL_TEXT_INVALID, /**< Reject the row without appending any bytes. */
    JOURNAL_TEXT_MORE,    /**< A fragment was accepted. A terminator is still required. */
    JOURNAL_TEXT_COMPLETE /**< The store can now validate and apply the assembled text. */
} JournalTextStatus;

/** @brief Start a change from an I record already validated by the store.
 * @param[out] pending Receives new scratch state only on success.
 * @param[in] row Borrowed header with the actor and a nonzero target.
 * @param expected Declared byte count without the terminator.
 * @param[out] buffer Store-owned scratch space kept alive through completion or close.
 * @param capacity Writable buffer size including the final NUL.
 * @return Zero if the complete text and terminator would not fit.
 */
static inline int journal_text_begin(JournalText *pending, const DurableRow *row, size_t expected,
                                     char *buffer, size_t capacity) {
    if (expected >= capacity) {
        return 0;
    }
    *pending = (JournalText){row->target, row->actor, expected, 0, buffer};
    buffer[0] = 0;
    return 1;
}

/** @brief Consume a J fragment or check an E marker without publishing anything.
 * @param[in,out] pending State initialized by journal_text_begin. The store clears
 *        the target only after applying a complete change.
 * @param[in] row Borrowed decoded row with NUL-terminated text.
 * @return JOURNAL_TEXT_MORE for a fragment, JOURNAL_TEXT_COMPLETE for a matching
 *         end marker at the declared length, otherwise JOURNAL_TEXT_INVALID.
 * A nonzero target at EOF identifies an incomplete change.
 */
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

/** @brief Append a complete change using the store's own per-row write and replay rules.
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
