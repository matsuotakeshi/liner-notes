#ifndef LINER_DOWNLOAD_LINE_H
#define LINER_DOWNLOAD_LINE_H

#include "command_word.h"

typedef enum {
    DOWNLOAD_OTHER,
    DOWNLOAD_OPEN,
    DOWNLOAD_FETCH,
    DOWNLOAD_FETCH_BLOCK,
    DOWNLOAD_DONE,
    DOWNLOAD_ABORT
} DownloadVerb;

typedef struct {
    DownloadVerb verb;
    const char *arguments;
} DownloadLine;

/** The router accepts a bare verb. Only a space hands the line to the ticket
 * handler, even when the argument after that space is empty. Borrow the rest
 * unchanged so access checks still precede argument validation. */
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
