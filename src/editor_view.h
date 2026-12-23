#ifndef LINER_EDITOR_VIEW_H
#define LINER_EDITOR_VIEW_H
#include "editor_core.h"
typedef enum {
    EDITOR_VIEW_OK,
    EDITOR_VIEW_INVALID,
    EDITOR_VIEW_CAPACITY,
    EDITOR_VIEW_MEMORY,
    EDITOR_VIEW_OUTPUT
} EditorViewResult;
/* Read-only presentation over Editor Core. Output is NUL-terminated or empty
 * on failure. Document must not overlap output or mutate during the call. */
EditorViewResult editor_view_draft(const EditorDocument *, char *, size_t);
EditorViewResult editor_view_lines(const EditorDocument *, uint32_t, uint32_t, int, char *, size_t);
/** Write borrowed, NUL-terminated text synchronously. Zero stops output. */
typedef int (*EditorViewWrite)(void *, const char *);
/**
 * @brief Deliver the complete selected range in one write, then wipe the buffer.
 * @param document Borrowed draft, unchanged throughout the call.
 * @param first First line, starting at one.
 * @param last Last line, inclusive.
 * @param numbers Include line numbers when nonzero.
 * @param write Synchronous recipient. Invalid ranges produce no output.
 * @param context Caller-owned writer state.
 * @return Rendering status, EDITOR_VIEW_MEMORY on allocation failure or
 *         EDITOR_VIEW_OUTPUT if the writer rejects the listing.
 */
EditorViewResult editor_view_write_lines(const EditorDocument *document, uint32_t first,
                                         uint32_t last, int numbers, EditorViewWrite write,
                                         void *context);
/* Search delivers one complete matching line, borrowed only for the call;
 * return 0 to stop after transport failure. Search counts occurrences, not lines.
 * No matching bytes or title are sent until the whole document/range is valid.
 * No paging, language, Session, authentication, persistence or UI state here. */
EditorViewResult editor_view_search(const EditorDocument *, uint32_t, uint32_t, const char *, int,
                                    int, EditorViewWrite, void *, unsigned *);
#endif
