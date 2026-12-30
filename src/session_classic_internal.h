#ifndef LINER_SESSION_CLASSIC_INTERNAL_H
#define LINER_SESSION_CLASSIC_INTERNAL_H

/** @file
 * @brief Internal helpers shared by RTBBS classic command and file dialogs.
 */
#include "session_internal.h"
#include "app_limits.h"
#include <stdio.h>
#include <string.h>

/* The command parser needs writable text, including for literal shortcuts. */
static inline void classic_run(Session *s, const char *text) {
    char line[INPUT_LINE_MAX + 128];
    snprintf(line, sizeof(line), "%s", text);
    session_impl_command(s, line);
}

/* Only paging and file size admit a literal zero. IDs stay strictly positive. */
static inline int classic_count(const char *line, uint32_t *value) {
    if (!strcmp(line, "0")) {
        *value = 0;
        return 1;
    }
    const char *tail;
    return session_impl_number_arg(line, value, &tail) && !*tail;
}

/** @brief Handle file selection, batch and upload prompts after common cancellation.
 * @param[in,out] s Active RTBBS session with the pending input mode already consumed.
 * @param[in] mode Saved input mode before clearing it in the common dispatcher.
 * @param[in] line Borrowed user input. Preserve case in paths, names and descriptions.
 * @retval 1 Handled, including retry prompts and cancellation within the file menu.
 * @retval 0 Not a file transfer prompt. The caller handles the input unchanged.
 */
int session_classic_transfer_input(Session *s, int mode, const char *line);

#endif
