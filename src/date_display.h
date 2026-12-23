#ifndef LINER_DATE_DISPLAY_H
#define LINER_DATE_DISPLAY_H

#include "date_filter.h"

/* The caller owns the result. Some screens accept the epoch or a
 * pre-epoch time, while others use zero as the unknown-date sentinel. */
static inline int date_display_civil(time_t at, struct tm *value) {
#ifdef _WIN32
    return localtime_s(value, &at) == 0;
#else
    return localtime_r(&at, value) != NULL;
#endif
}

/* For dialects which require a known timestamp representable by time_t.
 * Reject truncation on systems with a 32-bit clock before formatting. */
static inline int date_display_known(uint64_t timestamp, struct tm *value) {
    time_t at = (time_t)timestamp;
    return timestamp && at > 0 && (uint64_t)at == timestamp && date_display_civil(at, value);
}

/* Preserve the legacy conversion and configured date pattern. */
static inline int date_display_local(uint64_t timestamp, char *text, size_t capacity) {
    struct tm value;
    return timestamp && date_display_civil((time_t)timestamp, &value) &&
           strftime(text, capacity, date_pattern(), &value) != 0;
}

#endif
