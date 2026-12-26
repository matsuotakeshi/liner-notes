#ifndef LINER_APPLICATION_INPUT_H
#define LINER_APPLICATION_INPUT_H

#include "form_flow_core.h"
#include <string.h>

/**
 * @brief Decode a whole terminal line without changing field data.
 * @param line Borrowed, terminated text after any adapter-specific case handling.
 * @return A key for the form core. Only the review step acts on Y and E.
 */
static inline ApplicationInput application_input_key(const char *line) {
    if (!strcmp(line, "/CANCEL")) {
        return APPLICATION_CANCEL;
    }
    if (!strcmp(line, "Y") || !strcmp(line, "y")) {
        return APPLICATION_CONFIRM;
    }
    if (!strcmp(line, "E") || !strcmp(line, "e")) {
        return APPLICATION_RESTART;
    }
    return APPLICATION_VALUE;
}

#endif
