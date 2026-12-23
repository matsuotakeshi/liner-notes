#ifndef LINER_DISPLAY_LINE_H
#define LINER_DISPLAY_LINE_H

#include <string.h>

/** Byte counts for one display line in borrowed, NUL-terminated text.
 * A CRLF pair is one ending. Lone CR and LF each end a line. At the final
 * NUL both counts are zero. Only the renderer decides whether to emit a break.
 * Do not use this for protocol fields that require a strict CRLF delimiter. */
typedef struct {
    size_t length;
    size_t ending;
} DisplayLine;

static inline DisplayLine display_line_span(const char *text) {
    size_t length = strcspn(text, "\r\n");
    const char *end = text + length;
    size_t ending = end[0] == '\r' && end[1] == '\n' ? 2 : (end[0] != 0);
    return (DisplayLine){.length = length, .ending = ending};
}

#endif
