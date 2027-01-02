#ifndef LINER_DOWNLOAD_LINE_H
#define LINER_DOWNLOAD_LINE_H

#include "command_word.h"

/** @file
 * @brief Exact line-v1 verb recognition shared with the transfer router.
 */

/** Ticket commands, separate from other line-v1 file operations. */
typedef enum {
    DOWNLOAD_OTHER,
    DOWNLOAD_OPEN,
    DOWNLOAD_FETCH,
    DOWNLOAD_FETCH_BLOCK,
    DOWNLOAD_DONE,
    DOWNLOAD_ABORT
} DownloadVerb;

/** Parsed command with a borrowed view into the original line. */
typedef struct {
    DownloadVerb verb;     /**< Recognized command or DOWNLOAD_OTHER. */
    const char *arguments; /**< Suffix after the first space, otherwise NULL. */
} DownloadLine;

/** @brief Recognize a bare verb or a verb followed by one literal space.
 * @param[in] line Borrowed, NUL-terminated input without the line ending.
 * @return Case-sensitive verb or DOWNLOAD_OTHER. Only a matched separator
 * produces a non-null argument, borrowed from line even if empty. The ticket
 * handler checks access before validating that argument.
 */
static inline DownloadLine download_line_match(const char *line) {
    static const struct {
        const char *name;
        DownloadVerb verb;
    } commands[] = {{"FILEOPEN", DOWNLOAD_OPEN},
                    {"FILEFETCH", DOWNLOAD_FETCH},
                    {"FILEFETCHBLOCK", DOWNLOAD_FETCH_BLOCK},
                    {"FILEDONE", DOWNLOAD_DONE},
                    {"FILEABORT", DOWNLOAD_ABORT}};
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
        const char *argument;
        if (command_exact_argument(line, commands[i].name, &argument)) {
            return (DownloadLine){commands[i].verb, argument};
        }
    }
    return (DownloadLine){DOWNLOAD_OTHER, NULL};
}
#endif
