#include "editor_view.h"
#include "reply_text.h"
#include <openssl/crypto.h>
#include <stdlib.h>

typedef enum { LIST_PLAIN, LIST_NUMBERED, LIST_DRAFT } ListingMode;

/* Drafts include the entire document, even when it has no lines. Ordinary
 * listings require a nonempty range and never include protocol framing. */
static EditorViewResult listing(const EditorDocument *d, uint32_t first, uint32_t last,
                                ListingMode mode, char *out, size_t capacity) {
    if (!capacity) {
        return EDITOR_VIEW_CAPACITY;
    }
    out[0] = 0;
    EditorInfo info;
    if (editor_inspect(d, &info) != EDITOR_OK) {
        return EDITOR_VIEW_INVALID;
    }
    if (mode == LIST_DRAFT) {
        first = 1;
        last = info.lines;
    } else if (!first || first > last || last > info.lines) {
        return EDITOR_VIEW_INVALID;
    }
    ReplyText reply = {.text = out, .capacity = capacity};
    if (mode == LIST_DRAFT) {
        reply_append(&reply, "DRAFT LINES %u\r\nTITLE %s\r\n", info.lines, d->title);
    }
    size_t cursor = 0;
    EditorSpan span;
    unsigned n = 0;
    while (!reply.failed && editor_next_line(d->body, info.bytes, &cursor, &span) == 1) {
        n++;
        if (n < first || n > last) {
            continue;
        }
        if (mode == LIST_DRAFT) {
            reply_append(&reply, "LINE %u ", n);
        } else if (mode == LIST_NUMBERED) {
            reply_append(&reply, "%u ", n);
        }
        reply_append(&reply, "%.*s\r\n", (int)span.size, span.text);
    }
    if (mode == LIST_DRAFT) {
        reply_append(&reply, "END DRAFT\r\n");
    }
    if (reply.failed) {
        out[0] = 0;
        return EDITOR_VIEW_CAPACITY;
    }
    return EDITOR_VIEW_OK;
}

EditorViewResult editor_view_draft(const EditorDocument *d, char *out, size_t capacity) {
    return listing(d, 0, 0, LIST_DRAFT, out, capacity);
}

EditorViewResult editor_view_lines(const EditorDocument *d, uint32_t first, uint32_t last,
                                   int numbers, char *out, size_t capacity) {
    return listing(d, first, last, numbers ? LIST_NUMBERED : LIST_PLAIN, out, capacity);
}

EditorViewResult editor_view_write_lines(const EditorDocument *document, uint32_t first,
                                         uint32_t last, int numbers, EditorViewWrite write,
                                         void *context) {
    if (!write) {
        return EDITOR_VIEW_INVALID;
    }
    char *out = malloc(CONTENT_DISPLAY);
    if (!out) {
        return EDITOR_VIEW_MEMORY;
    }
    EditorViewResult result =
        editor_view_lines(document, first, last, numbers, out, CONTENT_DISPLAY);
    if (result == EDITOR_VIEW_OK && !write(context, out)) {
        result = EDITOR_VIEW_OUTPUT;
    }
    OPENSSL_cleanse(out, CONTENT_DISPLAY);
    free(out);
    return result;
}

typedef struct {
    const char *query;
    int numbers;
    int ansi;
    EditorViewWrite write;
    void *context;
} SearchView;

/* Allocate only for matching lines. Count every occurrence on the current
 * line even if the complete line cannot be formatted or delivered. */
static EditorViewResult search_line(const SearchView *view, const EditorSpan *span, unsigned number,
                                    unsigned *matches) {
    size_t search = 0;
    EditorMatch hit;
    if (editor_find_next(span, view->query, &search, &hit) != 1) {
        return EDITOR_VIEW_OK;
    }
    size_t capacity = span->size * 12 + 128;
    char *out = malloc(capacity);
    if (!out) {
        return EDITOR_VIEW_MEMORY;
    }
    ReplyText reply = {.text = out, .capacity = capacity};
    if (view->numbers) {
        reply_append(&reply, "%u ", number);
    }
    size_t at = 0;
    do {
        reply_append(&reply, "%.*s%s%.*s%s", (int)(hit.offset - at), span->text + at,
                     view->ansi ? "\033[33m" : "", (int)hit.size, span->text + hit.offset,
                     view->ansi ? "\033[0m" : "");
        (*matches)++;
        at = hit.offset + hit.size;
    } while (editor_find_next(span, view->query, &search, &hit) == 1);
    reply_append(&reply, "%.*s\r\n", (int)(span->size - at), span->text + at);
    EditorViewResult result = EDITOR_VIEW_OK;
    if (reply.failed) {
        result = EDITOR_VIEW_CAPACITY;
    } else if (!view->write(view->context, out)) {
        result = EDITOR_VIEW_OUTPUT;
    }
    free(out);
    return result;
}

EditorViewResult editor_view_search(const EditorDocument *d, uint32_t first, uint32_t last,
                                    const char *query, int numbers, int ansi, EditorViewWrite write,
                                    void *context, unsigned *matches) {
    *matches = 0;
    EditorInfo info;
    if (!query || !*query || !write || editor_inspect(d, &info) != EDITOR_OK || !first ||
        first > last || last > info.lines) {
        return EDITOR_VIEW_INVALID;
    }
    const SearchView view = {query, numbers, ansi, write, context};
    size_t cursor = 0;
    unsigned n = 0;
    EditorSpan span;
    while (editor_next_line(d->body, info.bytes, &cursor, &span) == 1) {
        n++;
        if (n < first || n > last) {
            continue;
        }
        EditorViewResult result = search_line(&view, &span, n, matches);
        if (result != EDITOR_VIEW_OK) {
            return result;
        }
    }
    return EDITOR_VIEW_OK;
}
