#ifndef MAIL_QUERY_H
#define MAIL_QUERY_H
#include "bounded_text.h"

/** @file
 * @brief Shared mailbox listing modes and bounds for a session's filter text.
 */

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

/**
 * @brief Identify listing modes that carry filter text between pages.
 * @param[in] mode Requested mailbox view.
 * @return One for a search term or NEWS date, zero for a plain list.
 */
static inline int mail_list_uses_filter(MailListMode mode) {
    return mode == MAIL_LIST_SEARCH || mode == MAIL_LIST_NEWS;
}

/** Search terms and the session's unparsed NEWS date occupy one line.
 * This is a byte limit. NEWS syntax and parsed timestamps belong to the caller.
 */
static inline int mail_filter_text_valid(const char *text) {
    return bounded_text_line(text, MAIL_FILTER_BYTES) && *text;
}
#endif
