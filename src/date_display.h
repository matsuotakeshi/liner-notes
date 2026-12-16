#ifndef LINER_DATE_DISPLAY_H
#define LINER_DATE_DISPLAY_H

#include "date_filter.h"

/* A zero timestamp denotes an unknown date in legacy records. Workers may
 * format dates concurrently, so the civil time lives in caller-local memory. */
static inline int date_display_local(uint64_t timestamp, char *text, size_t capacity) {
    if (!timestamp)
        return 0;
    time_t at = (time_t)timestamp;
    struct tm value;
#ifdef _WIN32
    if (localtime_s(&value, &at))
        return 0;
#else
    if (!localtime_r(&at, &value))
        return 0;
#endif
    return strftime(text, capacity, date_pattern(), &value) != 0;
}

#endif
