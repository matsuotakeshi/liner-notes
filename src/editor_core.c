#include "editor_core.h"
#include <stdlib.h>
#include <string.h>
#include <openssl/crypto.h>

static int has_storage(const EditorDocument *document) {
    return document && document->title && document->body && document->undo_title &&
           document->undo_body && document->undo_available;
}

static int is_single_line_text(const char *text) {
    if (!text) {
        return 0;
    }
    for (const unsigned char *byte = (const unsigned char *)text; *byte; byte++) {
        if (*byte < 32 || *byte == 127) {
            return 0;
        }
    }
    return 1;
}

int editor_next_line(const char *body, size_t bytes, size_t *cursor, EditorSpan *out) {
    if (!out) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    if (!body || !cursor || bytes > CONTENT_BODY || *cursor > bytes) {
        return -1;
    }
    if (*cursor == bytes) {
        return 0;
    }
    const size_t begin = *cursor;
    for (size_t i = begin; i < bytes; i++) {
        if (body[i] != '\r' && body[i] != '\n') {
            continue;
        }
        if (body[i] != '\r' || i + 1 >= bytes || body[i + 1] != '\n') {
            return -1;
        }
        *out = (EditorSpan){body + begin, i - begin, begin};
        *cursor = i + 2;
        return 1;
    }
    return -1;
}

/**
 * @brief Validate the same CRLF framing for stored bodies and imported blocks.
 * @param[in] body Borrowed bytes, possibly empty.
 * @param[in] bytes Length excluding the terminator, bounded by CONTENT_BODY.
 * @param[out] lines Receives the complete count on success only.
 * @return EDITOR_OK or EDITOR_INVALID for a malformed line.
 */
static EditorOutcome count_lines(const char *body, size_t bytes, uint32_t *lines) {
    size_t cursor = 0;
    uint32_t count = 0;
    while (cursor < bytes) {
        EditorSpan line;
        if (editor_next_line(body, bytes, &cursor, &line) != 1) {
            return EDITOR_INVALID;
        }
        count++;
    }
    *lines = count;
    return EDITOR_OK;
}

EditorOutcome editor_inspect_text(const char *title, const char *body, EditorInfo *out) {
    if (!out) {
        return EDITOR_INVALID;
    }
    memset(out, 0, sizeof(*out));
    if (!title || !body) {
        return EDITOR_INVALID;
    }
    const char *end = memchr(body, 0, CONTENT_BODY + 1);
    if (!end || !memchr(title, 0, EDITOR_TITLE + 1)) {
        return EDITOR_INVALID;
    }
    const size_t bytes = (size_t)(end - body);
    uint32_t lines;
    if (count_lines(body, bytes, &lines) != EDITOR_OK) {
        return EDITOR_INVALID;
    }
    *out = (EditorInfo){bytes, lines};
    return EDITOR_OK;
}

EditorOutcome editor_inspect(const EditorDocument *document, EditorInfo *out) {
    if (!out) {
        return EDITOR_INVALID;
    }
    if (!has_storage(document)) {
        memset(out, 0, sizeof(*out));
        return EDITOR_INVALID;
    }
    return editor_inspect_text(document->title, document->body, out);
}

static int valid_line_range(uint32_t first, uint32_t last, uint32_t lines) {
    return first && first <= last && last <= lines;
}

/**
 * @brief Resolve an inclusive range without a second document inspection.
 * @pre info describes this unchanged body. Its CRLF framing was already checked.
 * @return EDITOR_OK with a borrowed span, or EDITOR_LINE without changing out.
 */
static EditorOutcome inspected_range(const char *body, EditorInfo info, uint32_t first,
                                     uint32_t last, EditorSpan *out) {
    if (!valid_line_range(first, last, info.lines)) {
        return EDITOR_LINE;
    }
    size_t cursor = 0;
    size_t begin = 0;
    for (uint32_t number = 1; number <= last; number++) {
        if (number == first) {
            begin = cursor;
        }
        EditorSpan line;
        editor_next_line(body, info.bytes, &cursor, &line);
    }
    *out = (EditorSpan){body + begin, cursor - begin, begin};
    return EDITOR_OK;
}

EditorOutcome editor_range(const EditorDocument *document, uint32_t first, uint32_t last,
                           EditorSpan *out) {
    if (!out) {
        return EDITOR_INVALID;
    }
    memset(out, 0, sizeof(*out));
    EditorInfo info;
    EditorOutcome result = editor_inspect(document, &info);
    if (result != EDITOR_OK) {
        return result;
    }
    return inspected_range(document->body, info, first, last, out);
}

int editor_find_next(const EditorSpan *line, const char *query, size_t *cursor, EditorMatch *out) {
    if (!out) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    if (!line || !line->text || !query || !*query || !cursor || *cursor > line->size) {
        return -1;
    }
    const size_t query_bytes = strlen(query);
    if (query_bytes <= line->size) {
        for (size_t i = *cursor; i <= line->size - query_bytes; i++) {
            if (!memcmp(line->text + i, query, query_bytes)) {
                *out = (EditorMatch){i, query_bytes};
                *cursor = i + query_bytes;
                return 1;
            }
        }
    }
    *cursor = line->size;
    return 0;
}

void editor_discard_undo(EditorDocument *document) {
    if (!has_storage(document)) {
        return;
    }
    *document->undo_available = 0;
    OPENSSL_cleanse(document->undo_title, EDITOR_TITLE + 1);
    OPENSSL_cleanse(document->undo_body, CONTENT_BODY + 1);
}

/** @brief Replace the sole undo snapshot only after all fallible edit checks. */
static void save_undo(EditorDocument *document) {
    memcpy(document->undo_title, document->title, EDITOR_TITLE + 1);
    memcpy(document->undo_body, document->body, CONTENT_BODY + 1);
    *document->undo_available = 1;
}

static void clear_tail(EditorDocument *document, size_t bytes) {
    OPENSSL_cleanse(document->body + bytes, CONTENT_BODY + 1 - bytes);
}

/**
 * @brief Restore a validated snapshot even if the live text is malformed.
 * @pre All storage is present. Neither copy changes if the snapshot is absent or invalid.
 */
static EditorOutcome restore_undo(EditorDocument *document) {
    if (!*document->undo_available) {
        return EDITOR_NO_UNDO;
    }
    EditorInfo check;
    if (editor_inspect_text(document->undo_title, document->undo_body, &check) != EDITOR_OK) {
        return EDITOR_INVALID;
    }
    memcpy(document->title, document->undo_title, EDITOR_TITLE + 1);
    memcpy(document->body, document->undo_body, CONTENT_BODY + 1);
    editor_discard_undo(document);
    return EDITOR_OK;
}

static EditorOutcome set_title(EditorDocument *document, const char *text) {
    if (!text || !*text || strlen(text) > EDITOR_TITLE || !is_single_line_text(text)) {
        return EDITOR_TITLE_INVALID;
    }
    if (strcmp(document->title, text)) {
        save_undo(document);
        memcpy(document->title, text, strlen(text) + 1);
    }
    return EDITOR_OK;
}

/** @brief Check capacity before framing. Even an empty import takes an undo snapshot. */
static EditorOutcome append_block(EditorDocument *document, size_t body_bytes, const char *text) {
    if (!text) {
        return EDITOR_INVALID;
    }
    const size_t block_bytes = strlen(text);
    if (block_bytes > CONTENT_BODY - body_bytes) {
        return EDITOR_LIMIT;
    }
    uint32_t lines;
    if (count_lines(text, block_bytes, &lines) != EDITOR_OK) {
        return EDITOR_INVALID;
    }
    save_undo(document);
    memcpy(document->body + body_bytes, text, block_bytes + 1);
    clear_tail(document, body_bytes + block_bytes);
    return EDITOR_OK;
}

/**
 * @brief Expand complete lines from the undo copy so writes cannot overlap unread input.
 * @pre range and line_count describe the same inspected selection.
 * @return EDITOR_LIMIT before saving if the prefixes do not fit, otherwise EDITOR_OK.
 */
static EditorOutcome quote_lines(EditorDocument *document, size_t body_bytes, EditorSpan range,
                                 uint32_t line_count) {
    static const char prefix[] = "> ";
    const size_t prefix_bytes = sizeof(prefix) - 1;
    if (line_count > (CONTENT_BODY - body_bytes) / prefix_bytes) {
        return EDITOR_LIMIT;
    }
    save_undo(document);
    const size_t end = range.offset + range.size;
    size_t cursor = range.offset;
    size_t used = range.offset;
    while (cursor < end) {
        EditorSpan line;
        editor_next_line(document->undo_body, body_bytes, &cursor, &line);
        memcpy(document->body + used, prefix, prefix_bytes);
        used += prefix_bytes;
        memcpy(document->body + used, line.text, line.size + 2);
        used += line.size + 2;
    }
    memcpy(document->body + used, document->undo_body + end, body_bytes - end + 1);
    clear_tail(document, body_bytes + prefix_bytes * line_count);
    return EDITOR_OK;
}

/**
 * @brief Replace a checked byte range with one CRLF line or delete it.
 * @pre An insert uses a zero-length range. Only deletion ignores text.
 * @note Replacing a line with itself leaves the previous undo snapshot intact.
 */
static EditorOutcome splice_lines(EditorDocument *document, size_t body_bytes, EditorSpan range,
                                  EditorOperation operation, const char *text) {
    size_t text_bytes = 0;
    size_t added_bytes = 0;
    if (operation != EDITOR_DELETE) {
        if (!is_single_line_text(text)) {
            return EDITOR_CONTROL;
        }
        text_bytes = strlen(text);
        if (text_bytes > CONTENT_BODY - 2) {
            return EDITOR_LIMIT;
        }
        added_bytes = text_bytes + 2;
    }
    const size_t retained_bytes = body_bytes - range.size;
    if (added_bytes > CONTENT_BODY - retained_bytes) {
        return EDITOR_LIMIT;
    }
    char *begin = document->body + range.offset;
    if (operation == EDITOR_REPLACE && range.size == added_bytes &&
        !memcmp(begin, text, text_bytes)) {
        return EDITOR_OK;
    }
    save_undo(document);
    memmove(begin + added_bytes, begin + range.size, retained_bytes - range.offset + 1);
    if (operation != EDITOR_DELETE) {
        memcpy(begin, text, text_bytes);
        memcpy(begin + text_bytes, "\r\n", 2);
    }
    clear_tail(document, retained_bytes + added_bytes);
    return EDITOR_OK;
}

EditorOutcome editor_apply(EditorDocument *document, EditorOperation operation, uint32_t first,
                           uint32_t last, const char *text) {
    if (!has_storage(document)) {
        return EDITOR_INVALID;
    }
    if (operation == EDITOR_UNDO) {
        return restore_undo(document);
    }
    EditorInfo info;
    EditorOutcome result = editor_inspect(document, &info);
    if (result != EDITOR_OK) {
        return result;
    }

    EditorSpan range = {0};
    switch (operation) {
    case EDITOR_SET_TITLE:
        return set_title(document, text);
    case EDITOR_CLEAR:
        save_undo(document);
        clear_tail(document, 0);
        return EDITOR_OK;
    case EDITOR_APPEND_BLOCK:
        return append_block(document, info.bytes, text);
    case EDITOR_APPEND_LINE:
    case EDITOR_INSERT:
        if (operation == EDITOR_APPEND_LINE || first == info.lines + 1) {
            range.offset = info.bytes;
        } else {
            result = inspected_range(document->body, info, first, first, &range);
            if (result != EDITOR_OK) {
                return result;
            }
            range.size = 0;
        }
        return splice_lines(document, info.bytes, range, EDITOR_INSERT, text);
    case EDITOR_REPLACE:
    case EDITOR_DELETE:
    case EDITOR_QUOTE:
        if (operation == EDITOR_REPLACE) {
            last = first;
        }
        result = inspected_range(document->body, info, first, last, &range);
        if (result != EDITOR_OK) {
            return result;
        }
        if (operation == EDITOR_QUOTE) {
            return quote_lines(document, info.bytes, range, last - first + 1);
        }
        return splice_lines(document, info.bytes, range, operation, text);
    default:
        return EDITOR_INVALID;
    }
}

EditorOutcome editor_remove_blank_lines(EditorDocument *document) {
    EditorInfo info;
    EditorOutcome result = editor_inspect(document, &info);
    if (result != EDITOR_OK) {
        return result;
    }
    size_t cursor = 0;
    size_t used = 0;
    EditorSpan line;
    while (editor_next_line(document->body, info.bytes, &cursor, &line) > 0) {
        if (line.size) {
            used += line.size + 2;
        }
    }
    if (used == info.bytes) {
        return EDITOR_OK;
    }
    save_undo(document);
    cursor = 0;
    used = 0;
    while (editor_next_line(document->undo_body, info.bytes, &cursor, &line) > 0) {
        if (!line.size) {
            continue;
        }
        memcpy(document->body + used, line.text, line.size + 2);
        used += line.size + 2;
    }
    clear_tail(document, used);
    return EDITOR_OK;
}

static int append_text(char *out, size_t *used, const char *text, size_t size) {
    if (size > CONTENT_BODY - *used) {
        return 0;
    }
    memcpy(out + *used, text, size);
    *used += size;
    return 1;
}

/**
 * @brief Stage one inspected line, including CRLF, without touching the live document.
 * @pre A selected line with no needle is omitted. A selected search has a valid replacement.
 * @return 1 on success. On 0 the caller must cleanse the partial output counted in used.
 */
static int stage_line(char *staged, size_t *used, EditorSpan line, int selected, const char *needle,
                      const char *replacement) {
    if (selected && !needle) {
        return 1;
    }
    size_t start = 0;
    size_t search = 0;
    EditorMatch match;
    while (selected && editor_find_next(&line, needle, &search, &match) > 0) {
        if (!append_text(staged, used, line.text + start, match.offset - start) ||
            !append_text(staged, used, replacement, strlen(replacement))) {
            return 0;
        }
        start = match.offset + match.size;
    }
    return append_text(staged, used, line.text + start, line.size + 2 - start);
}

EditorOutcome editor_transform(EditorDocument *document, uint32_t first, uint32_t last,
                               int complement, const char *needle, const char *replacement) {
    EditorInfo info;
    EditorOutcome result = editor_inspect(document, &info);
    if (result != EDITOR_OK) {
        return result;
    }
    if (!valid_line_range(first, last, info.lines)) {
        return EDITOR_LINE;
    }
    if (needle && (!*needle || !is_single_line_text(needle) || !is_single_line_text(replacement))) {
        return EDITOR_CONTROL;
    }
    char *staged = malloc(CONTENT_BODY + 1);
    if (!staged) {
        return EDITOR_LIMIT;
    }
    size_t cursor = 0;
    size_t used = 0;
    for (uint32_t number = 1; number <= info.lines; number++) {
        EditorSpan line;
        editor_next_line(document->body, info.bytes, &cursor, &line);
        const int in_range = number >= first && number <= last;
        const int selected = complement ? !in_range : in_range;
        if (!stage_line(staged, &used, line, selected, needle, replacement)) {
            result = EDITOR_LIMIT;
            goto cleanup;
        }
    }
    if (used != info.bytes || memcmp(staged, document->body, used)) {
        save_undo(document);
        memcpy(document->body, staged, used);
        clear_tail(document, used);
    }
cleanup:
    OPENSSL_cleanse(staged, used);
    free(staged);
    return result;
}
