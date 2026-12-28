#ifndef LINER_SESSION_NET_COCK_H
#define LINER_SESSION_NET_COCK_H

#include "session_mmm_internal.h"
#include "net_cock_input.h"
#include "net_cock_core.h"

typedef enum {
    NC_IDLE,
    NC_BOARD_SELECT,
    NC_TITLE_EDIT,
    NC_BODY_EDIT,
    NC_DELETE,
    NC_BATCH_SELECT,
    NC_SUBSCRIPTION,
    NC_PASSWORD_OLD,
    NC_PASSWORD_NEW,
    NC_PASSWORD_CONFIRM,
    NC_MAIL_TO,
    NC_VAULT_UPLOAD
} NetCockInput;
typedef enum { NC_HEADERS, NC_LIST_NAMES, NC_LIST_IDS, NC_HEADER_BODY } NetCockPage;

enum { NC_HISTORY_LIMIT = 10 };
typedef enum {
    NC_HISTORY_RETURN = -1,
    NC_HISTORY_NONE = 0,
    NC_HISTORY_PARENT = 1
} NetCockHistoryAction;

typedef struct {
    MmmUi common;
    NetMenu menu;
    NetCockInput input;
    NetCockPage page;
    uint32_t selected, parent, last_read, history[NC_HISTORY_LIMIT], list_cursor;
    unsigned history_count;
    uint32_t scan_boards[MMM_SCAN_MAX], scan_cursor;
    unsigned scan_count, scan_index;
    uint64_t since, until;
    int mode, write_board, scanning, continuous, in_batch, restore_mode;
    NetCockHistoryAction back_action;
    int direction;
    uint32_t pending_history, subscription_board;
    MmmTopicCursor topic;
    MmmPasswordChange change;
    char upload_description[MMM_FILE_UPLOAD_MAX + 1];
    ChatPresence peers;
} NetCockUi;

static inline NetCockUi *nc(Session *s) {
    return s->ui_binding.state;
}

static inline const NetCockUi *nc_view(const Session *s) {
    return s->ui_binding.state;
}

static inline int net_cock_active(const Session *s) {
    return s->ui_binding.active == session_ui_net_cock();
}
/** Render borrowed data synchronously. The caller owns navigation, history
 * and the decision whether to request the body after displaying a header. */
void net_cock_login_detail(Session *, const OperationResult *);
void net_cock_article_header(Session *, const OperationContent *);
void net_cock_article_list(Session *, const ArticlePage *);
void net_cock_enter(Session *);
int net_cock_prompt(Session *);
void net_cock_help(Session *, const char *);
void net_cock_menu(Session *, int);
/** Display the current selection followed by the requested batch menu. */
void net_cock_batch_list(Session *);
/** Dispatch mailbox entry and notification commands from the top-level menu. */
int net_cock_mail_command(Session *s, NetCommand cmd, char *arg);
/** Handle a mailbox line after the shared back and reply keys. */
void net_cock_mail_line(Session *s, NetInput command);
/** Close the address prompt before trying the supplied recipient. */
void net_cock_mail_recipient(Session *s, const char *line);
void net_cock_line(Session *, char *);
int net_cock_secret(const Session *);
int net_cock_ready(const Session *);
int net_cock_editor(Session *, char *);
void net_cock_write_menu(Session *);
/** Submit a typed service action. Only a queued header can stage a history change. */
int net_cock_operation(Session *s, NetCockOperation action, uint32_t id, int scope);
/** Share explicit Y/N subscription answers across BSET, its prompt and the reader. */
void net_cock_subscription(Session *s, uint32_t board, const char *answer);
/** Reset the active service and render the main menu, including at scan end. */
void net_cock_home(Session *s);
/** Use the normal board selector for both a menu choice and a scan step. */
void net_cock_choose_board_id(Session *s, uint32_t id);

/** Copy a borrowed scan window before advancing to its first board. */
void net_cock_scan_window(Session *s, const MmmScanList *list, uint64_t since, uint64_t until);
/** Continue from the current selection; the caller controls receipt and drain timing. */
void net_cock_next_article(Session *s);
/** Interpret reader keys after the shared exit, reply, search and draft routes. */
void net_cock_read_line(Session *s, NetInput command);
/** Consume borrowed results synchronously. Failed jobs are handled by the dispatcher. */
void net_cock_reader_page(Session *s, const OperationPage *result, int search);
void net_cock_reader_header(Session *s, const OperationContent *content);
void net_cock_reader_body(Session *s, SessionResultView result);
void net_cock_board(Session *);
void net_cock_result(Session *, MmmJob, const OperationResult *, SessionResultView);
void net_cock_login(Session *, const OperationResult *);
void net_cock_tick(Session *);
int net_cock_keys(const Session *);
void net_cock_key(Session *, unsigned char);
#endif
