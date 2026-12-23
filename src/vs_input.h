#ifndef LINER_VS_INPUT_H
#define LINER_VS_INPUT_H
#include <stdint.h>

/* Only command tokens are folded. The remaining line is caller-owned text. */
typedef struct {
    char key[16];
    char *argument;
} VsCommand;
typedef enum { VS_DIRECT_INVALID, VS_DIRECT_BASE, VS_DIRECT_REPLY, VS_DIRECT_JUMP } VsDirectKind;
typedef struct {
    VsDirectKind kind;
    char board[81], title[81];
    uint32_t parent;
} VsDirect;
typedef enum {
    VS_EDIT_TEXT,
    VS_EDIT_INVALID,
    VS_EDIT_MENU,
    VS_EDIT_HELP,
    VS_EDIT_SAVE,
    VS_EDIT_CANCEL,
    VS_EDIT_APPEND,
    VS_EDIT_TITLE,
    VS_EDIT_CLEAR,
    VS_EDIT_LIST,
    VS_EDIT_NUMBERED,
    VS_EDIT_INSERT,
    VS_EDIT_REPLACE,
    VS_EDIT_DELETE
} VsEditAction;
typedef struct {
    VsEditAction action;
    const char *parameter;
} VsEditInput;

VsCommand vs_command(char *);
/* The confirmation menu has its own keys. In body mode the first colon of a
 * slash command becomes NUL. The returned parameter borrows the caller's line. */
VsEditInput vs_edit_parse(char *line, int confirming);
VsDirect vs_direct(const char *);
#endif
