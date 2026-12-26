#ifndef LINER_SESSION_VS_H
#define LINER_SESSION_VS_H
#include "session_mmm_internal.h"
#include "vs_input.h"
#include "vs_core.h"

typedef enum {
    VS_IDLE,
    VS_DIRECT_MENU,
    VS_POST_BOARD,
    VS_POST_PARENT,
    VS_READ_START,
    VS_MODE_MENU,
    VS_MODE_NEWS,
    VS_POINTER_MENU,
    VS_POINTER_DATE,
    VS_WITHDRAW_CONFIRM,
    VS_EDITOR_MENU,
    VS_EDITOR_REPLACE,
    VS_FINDER,
    VS_BATCH
} VsInput;
typedef enum { VS_SELECT, VS_LIST, VS_GROUP } VsPageMode;
typedef struct {
    ChatEvent events[4];
    unsigned count;
    uint32_t user, epoch;
} VsTelegramQueue;

typedef struct {
    MmmUi common;
    VsInput input;
    VsPageMode page;
    VsDirect direct;
    uint32_t current, root, selector_root, root_cursor, group_root, continuation, news_current,
        news_previous;
    uint32_t scope, boards[MMM_SCAN_MAX];
    unsigned board_at, board_count;
    uint32_t targets_next, position_board;
    uint64_t since, until;
    int related, read_related, descending, scan, automatic, await_start, page_backwards;
    int restore_mode, quiet, manual_list, posting, next_display, edit_line, filtered_list,
        scan_cancelled, mail_reading;
    char author[33];
    VsTelegramQueue telegrams;
    ChatPresence peers;
    MmmTopicCursor topic;
} VsUi;
static inline VsUi *vs(Session *s) {
    return s->ui_binding.state;
}

static inline const VsUi *vs_view(const Session *s) {
    return s->ui_binding.state;
}

static inline int vs_active(const Session *s) {
    return s->ui_binding.active == session_ui_vs();
}
/** Show the current news order without advancing the scan. */
void vs_news_order(Session *s);
/** Show the current batch in selection order without changing transfer receipts. */
void vs_batch_list(Session *s);
/** Return to the main screen, discarding in-flight navigation choices. */
void vs_home(Session *s);
/** Choose a board by ID using the same lookup for manual selection and scans. */
int vs_select_board_id(Session *s, uint32_t id);
int vs_select_board(Session *s, const char *target);
/** Submit a scoped VS setting. Only the worker can update the saved position. */
int vs_request_setting(Session *s, VsCoreAction action, uint32_t id, int scope, uint32_t cursor,
                       uint64_t stamp);
/** Read one visible article or request a page, preserving state on submission failure. */
void vs_read_body(Session *s, uint32_t id);
void vs_request_page(Session *s, VsPageMode mode, uint32_t root, uint32_t cursor, int backwards,
                     int filter);
/** Continue a scan within the current window or move to its next board. */
void vs_next_article(Session *s);
void vs_next_board(Session *s);
void vs_enter(Session *);
int vs_prompt(Session *);
void vs_menu(Session *, int);
void vs_help(Session *, const char *);
void vs_line(Session *, char *);
/** Consume one mutable VS editor line. Zero delegates it to shared input.
 * The replacement prompt treats even slash commands as literal text. */
int vs_editor(Session *s, char *line);
int vs_ready(const Session *);
/** Handle /W and /T in chat and at ordinary prompts. The argument is mutable. */
int vs_telegram_command(Session *s, VsCommand command);
int vs_chat_busy(const Session *);
void vs_board(Session *);
void vs_result(Session *, MmmJob, const OperationResult *, SessionResultView);
/** Copy an incoming telegram for the current recipient, or refuse a full queue. */
int vs_defer_telegram(Session *s, const ChatEvent *event);
/** Called from the idle tick after pending work and scan continuation. */
void vs_flush_telegrams(Session *s);
void vs_tick(Session *);
int vs_automatic(const Session *);
int vs_scan_cancelled(Session *);
void vs_scan_stop(Session *);
#endif
