#ifndef LINER_SESSION_ERIKA_K_H
#define LINER_SESSION_ERIKA_K_H

#include "session_mmm_internal.h"
#include "erika_k_core.h"
#include "erika_k_input.h"

typedef enum {
    ERIKA_IDLE,
    ERIKA_CALL_SCREEN,
    ERIKA_TELEGRAM,
    ERIKA_CHAT_PICK,
    ERIKA_BODY_MORE,
    ERIKA_THREAD_MORE,
    ERIKA_PASS_OLD,
    ERIKA_PASS_NEW,
    ERIKA_PASS_REPEAT,
    ERIKA_MAIL_TO,
    ERIKA_DELETE_ARTICLE,
    ERIKA_DELETE_MAIL,
    ERIKA_DELETE_FILE,
    ERIKA_REGISTER_ID
} ErikaPrompt;
typedef enum { ERIKA_READING_NONE, ERIKA_READING_ONE, ERIKA_READING_SCAN } ErikaReading;
typedef enum {
    ERIKA_ADVANCE_NONE,
    ERIKA_ADVANCE_BODY,
    ERIKA_ADVANCE_SEEN,
    ERIKA_ADVANCE_NEXT
} ErikaAdvance;
typedef struct {
    MmmUi shared;
    ErikaPrompt prompt;
    ErikaReading reading;
    ErikaAdvance advance;
    unsigned flags;
    int map, unread, sysop_mail, scan_setting, thread_displayed, restore_settings;
    MmmScreen call_return;
    uint32_t index_next, thread_board, thread_id, thread_next, delivered_id, target, activity_next;
    uint32_t thread_rows[8];
    unsigned thread_at, thread_count;
    size_t body_offset;
    char body[CONTENT_BODY + 3];
    unsigned scan_at, scan_count;
    uint32_t scan_boards[MMM_SCAN_MAX], scan_catalog_next, scan_index_next;
    char old_password[129], new_password[129];
    ChatPresence connections;
    unsigned long peer;
    uint64_t peer_generation;
} ErikaUi;

static inline int erika_active(const Session *s) {
    return s->ui_binding.active == session_ui_erika_k();
}
static inline ErikaUi *erika_state(Session *s) {
    return s->ui_binding.state;
}
static inline const ErikaUi *erika_view(const Session *s) {
    return s->ui_binding.state;
}

void erika_menu(Session *, int);
void erika_help(Session *, const char *);
void erika_editor_help(Session *);
int erika_prompt(Session *);
void erika_enter(Session *, const OperationResult *);
void erika_restore_settings(Session *);
void erika_line(Session *, char *);
int erika_secret(const Session *);
int erika_ready(const Session *);
void erika_password(Session *, char *);
int erika_sysop_editor_send(Session *);
int erika_automatic(const Session *);
void erika_stop(Session *);
void erika_tick(Session *);
void erika_result(Session *, MmmJob, const OperationResult *, SessionResultView);
int erika_chat_notice(Session *, const ChatEvent *);
void erika_telegram_result(Session *, int);
const char *erika_date(uint64_t, char out[32]);

int erika_board_line(Session *, ErikaCommand);
void erika_boards(Session *, const ArticleBoardsPage *);
void erika_board_ready(Session *);
int erika_board_result(Session *, MmmJob, const OperationResult *, SessionResultView);
int erika_bookmark_line(Session *, ErikaCommand);

#endif
