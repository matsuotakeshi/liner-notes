#ifndef UI_H
#define UI_H
#include <stddef.h>
#include <stdint.h>
#include "messages.h"
enum {
    UI_HOME,
    UI_BOARDS,
    UI_NOTES,
    UI_TREE,
    UI_UNREAD,
    UI_ARTICLE,
    UI_LIST,
    UI_MEMBERS,
    UI_AUDIT,
    UI_SEARCH,
    UI_FIND,
    UI_PROFILES,
    UI_FILES,
    UI_FILEAUDIT,
    UI_FILECATEGORIES,
    UI_FILEBOARDS,
    UI_NEWS
};
enum { UI_INPUT_NONE, UI_LOGIN, UI_REGISTER, UI_POST, UI_REPLY, UI_SEARCH_INPUT };
typedef struct {
    Language language;
    int enabled, view, input, file_mode;
    uint32_t next, tree, unread_root;
    uint32_t audit_article, audit_actor;
    int next_after_seen, notes_unread;
    char file_query[130];
    char board_title[81], search[81], find_query[160], profile_query[81];
} Ui;
/* Formats already authorized backend output. Does not access stores or grant access. */
typedef struct {
    uint32_t item, related, next, number, size, replies;
    const char *title, *author, *query, *date, *unread;
    int footer;
} UiReplyData;
/* The callback borrows data and its strings only for this invocation.
 * On success it writes a NUL-terminated string within the supplied capacity.
 * Returning zero stops rendering without a compatibility retry. */
typedef int (*UiReplyRenderer)(void *, MessageId, const UiReplyData *, char *, size_t);
/* Both formatters consume a complete NUL-terminated response. Return 1
 * for success (including verbatim unknown responses), 0 on output failure
 * or rejected input. On failure discard the output. Navigation state may
 * already reflect a recognized heading or a continuation cursor. */
int ui_format(Ui *ui, const char *wire, char *out, size_t size);
int ui_format_with_renderer(Ui *ui, const char *wire, char *out, size_t size, UiReplyRenderer,
                            void *context);
void ui_prompt(const Ui *ui, uint32_t board, uint32_t article, const char *name, int editing,
               int password, char *out, size_t size);
/* Borrowed output is overwritten by the next call. Missing templates and
 * role hints too large for the compatibility buffer return NULL. */
const char *ui_menu(const Ui *ui, int admin, const char *role_hints);
const char *ui_text(const Ui *ui, MessageId id);
const char *ui_vault_action_label(const Ui *, char action);
#endif
