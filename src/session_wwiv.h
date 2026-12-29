#ifndef LINER_SESSION_WWIV_H
#define LINER_SESSION_WWIV_H
#include "session_mmm_internal.h"
#include "wwiv_input.h"
#include "wwiv_core.h"
#include "vault_types.h"
#include <string.h>

typedef enum { WWIV_IDLE, WWIV_SCAN_ALL, WWIV_SCAN_BOARD } WwivScan;
typedef enum {
    WWIV_NO_QUESTION,
    WWIV_SEARCH,
    WWIV_RECIPIENT,
    WWIV_WITHDRAW,
    WWIV_DELETE_MAIL,
    WWIV_RETRACT_MAIL,
    WWIV_FILE_ID,
    WWIV_PROTOCOL,
    WWIV_FILE_DATE,
    WWIV_FILE_DELETE,
    WWIV_PAGE_MORE
} WwivQuestion;

typedef struct {
    MmmUi common;
    WwivScan scan;
    WwivQuestion question;
    uint32_t reading_board, cursor, title_next, board_next, scan_page_next;
    uint32_t mail_id, target_id, log_next;
    uint32_t seen_article, seen_board; /* Last body awaiting transport drain. */
    char password;
    MmmPasswordChange change;
    int restore, quiet, ansi, title_list, mail_sent, sysop_mail, reading, all_pending;
    char article_page[CONTENT_BODY + 3];
    size_t page_offset;
    int scan_selected, scan_custom;
    char author[33], filter[81];
    uint32_t scan_boards[MMM_SCAN_MAX];
    unsigned scan_count, scan_index;
    int pds_batch, file_upload, file_next_is_dirs;
    uint32_t dir_base, dir_selected, dir_next, file_next;
    unsigned dir_count;
    uint32_t file_delete;
    char dirs[VAULT_PAGE_ENTRIES][VAULT_CATEGORY_BYTES + 1];
    char labels[VAULT_PAGE_ENTRIES][VAULT_BOARD_DISPLAY_BYTES + 1];
    char dir_label[VAULT_BOARD_DISPLAY_BYTES + 1], pending_label[VAULT_BOARD_DISPLAY_BYTES + 1];
    uint64_t file_since;
    uint32_t dir_pending;
    char upload_text[MMM_FILE_UPLOAD_MAX + 1];
} WwivUi;

static inline int wwiv_active(const Session *s) {
    return s->ui_binding.active == session_ui_wwiv();
}
static inline WwivUi *wwiv_state(Session *s) {
    return s->ui_binding.state;
}
static inline const WwivUi *wwiv_view(const Session *s) {
    return s->ui_binding.state;
}
static inline int wwiv_key(WwivCommand c, const char *key) {
    return !strcmp(c.key, key);
}

int wwiv_setting(Session *, WwivCoreAction, const char *, unsigned);
void wwiv_enter(Session *s);
void wwiv_tick(Session *s);
int wwiv_secret(const Session *);
int wwiv_receipt_pending(const Session *);
void wwiv_password(Session *, char *);
int wwiv_ready(const Session *s);
int wwiv_prompt(Session *s);
void wwiv_menu(Session *s, int requested);
/** Render editor help using the current attachment state. */
void wwiv_editor_menu(Session *s);
void wwiv_help(Session *s, const char *topic);
void wwiv_line(Session *s, char *text);
int wwiv_editor(Session *s, char *text);
void wwiv_result(Session *, MmmJob, const OperationResult *, SessionResultView);
void wwiv_board(Session *);
void wwiv_refresh(Session *);
int wwiv_keep_board(const Session *);

/** Return nonzero when the BBS command selects a read, scan, post or withdrawal. */
int wwiv_reader_command(Session *s, WwivCommand command);
/** Handle a line on an active title, article or news screen. */
void wwiv_reading_line(Session *s, WwivCommand command);
/** Answer WWIV_PAGE_MORE or WWIV_SEARCH using the original, borrowed search text. */
void wwiv_reader_answer(Session *s, WwivCommand command, const char *line);
/** Use the borrowed list to start a pending scan or display the member's choices. */
void wwiv_scan_targets(Session *s, const MmmScanList *list);
/** Consume reader completions, including errors. Return zero for unrelated jobs.
 * The result is borrowed for this call only. */
int wwiv_reader_result(Session *s, MmmJob job, SessionResultView result);

void wwiv_pds_line(Session *, WwivCommand);
void wwiv_pds_menu(Session *);
void wwiv_pds_result(Session *, MmmJob, const OperationResult *, SessionResultView);
int wwiv_pds_question(Session *, WwivCommand, char *);
void wwiv_home(Session *);
#endif
