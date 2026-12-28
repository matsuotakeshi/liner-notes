#ifndef MAIL_QUERY_H
#define MAIL_QUERY_H
#include "bounded_text.h"

/* Shared listing modes; their numeric values are part of the worker protocol. */
typedef enum {
    MAIL_LIST_ALL,
    MAIL_LIST_SENT,
    MAIL_LIST_UNREAD,
    MAIL_LIST_INBOX,
    MAIL_LIST_SEARCH,
    MAIL_LIST_NEWS
} MailListMode;

enum { MAIL_FILTER_BYTES = 80 };

/** Search terms and the session's unparsed NEWS date occupy one line.
 * This is a byte limit. NEWS syntax and parsed timestamps belong to the caller.
 */
static inline int mail_filter_text_valid(const char *text) {
    return bounded_text_line(text, MAIL_FILTER_BYTES) && *text;
}
#endif
