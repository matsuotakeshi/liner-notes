#ifndef LINER_EDITOR_COMMANDS_H
#define LINER_EDITOR_COMMANDS_H
#include "editor_core.h"
/* Parsing only. Caller normalizes command words, preserves content case and
 * enforces editing/authentication state. text borrows the terminated input. */
typedef enum { DRAFT_UNHANDLED, DRAFT_INVALID, DRAFT_LINES, DRAFT_MUTATION } DraftCommandKind;
typedef struct {
    DraftCommandKind kind;
    EditorOperation operation;
    uint32_t line;
    const char *text;
} DraftCommand;
int editor_command_word(const char *, const char *);
DraftCommand editor_draft_command(const char *);
typedef enum {
    LINE_INVALID,
    LINE_HELP,
    LINE_SELECT,
    LINE_NEW,
    LINE_UPLOAD,
    LINE_APPEND,
    LINE_SEARCH,
    LINE_LIST,
    LINE_EDIT,
    LINE_INSERT,
    LINE_DELETE,
    LINE_QUOTE
} LineCommandKind;
typedef struct {
    LineCommandKind kind;
    uint32_t first, last;
    const char *query;
} LineCommand;
/**
 * @brief Validate the same inclusive range for inline and prompted searches.
 * @param count Current number of lines, rechecked when answering a prompt.
 * @param first First line, numbered from one.
 * @param last Last line, numbered from one.
 * @param query Borrowed NUL-terminated text, or NULL for invalid input.
 * @return LINE_SEARCH with a borrowed query after leading spaces, or LINE_INVALID.
 *         An empty search string asks the caller to prompt for a query.
 */
LineCommand editor_search_command(uint32_t count, uint32_t first, uint32_t last, const char *query);
/**
 * @brief Parse an idle line after confirmation, slash commands and input modes are handled.
 * @param line Borrowed NUL-terminated input. Only the command letter is case insensitive.
 * @param count Line count from editor_inspect().
 * @param current One-based editing position, including the slot after the last line.
 * @return Parsed command with a query borrowed from line for searches. Unknown commands
 *         request help. Malformed numbers or ranges return LINE_INVALID.
 */
LineCommand editor_line_command(const char *line, uint32_t count, uint32_t current);
#endif
