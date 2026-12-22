#ifndef LINER_CONFIG_ENTRY_H
#define LINER_CONFIG_ENTRY_H

#include <stdio.h>
#include <string.h>

/**
 * @brief Read the next nonempty configuration line, skipping column-one comments.
 * @param[in] file Stream opened by the caller with the store's existing policy.
 * @param[out] line Buffer for a single entry, without its CR or LF terminator.
 * @param[in] capacity Size of the buffer, including space for the terminating NUL.
 * @param[in,out] ok Cleared on an incomplete line or read error. Initialize to one.
 * @return One for an entry, zero at EOF or on error.
 *
 * Check the length before skipping comments. A short final line may omit LF.
 * Keep leading spaces and leave all field validation to the individual parsers.
 */
static inline int config_next_entry(FILE *file, char *line, int capacity, int *ok) {
    while (fgets(line, capacity, file)) {
        if (!strchr(line, '\n') && !feof(file)) {
            *ok = 0;
            return 0;
        }
        line[strcspn(line, "\r\n")] = 0;
        if (*line && *line != '#') {
            return 1;
        }
    }
    if (ferror(file)) {
        *ok = 0;
    }
    return 0;
}

#endif
