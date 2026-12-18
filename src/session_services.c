#define _POSIX_C_SOURCE 200809L
#include "editor_core.h"
#include "batch_protocol.h"
#include "list_navigation_protocol.h"
#include "traversal_protocol.h"
#include "editor_commands.h"
#include "editor_view.h"
#include "classic_input.h"
#include "terminal_pager.h"
#include "connector_protocol.h"
#include "runtime_limits.h"
#include "app_limits.h"
#include "activity_core.h"
#include "session_internal.h"
#include "session_display.h"
#include "menu.h"
#include "chat.h"
#include "date_filter.h"
#include "vault_commands.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <openssl/crypto.h>

static void gather_notice(Session *s, GatherEffect effect) {
    if (session_rtbbs_display_available(s)) {
        session_display_menu_or_notice(s,
                                       effect == GATHER_EDIT ? DISPLAY_GUIDE_RT_GATHER_EDIT
                                                             : DISPLAY_GUIDE_RT_GATHER_INVALID,
                                       NULL);
    } else {
        MessageId id = effect == GATHER_EDIT ? MSG_GATHER_EDIT : MSG_GATHER_INVALID;
        session_impl_queue_text(s, ui_text(&rtbbs(s)->presentation.ui, id));
    }
}

static void gather_result(Session *s, const BoardResult *completion) {
    GatherResponse response = GATHER_RESPONSE_OTHER;
    if (completion->service_action == 'G') {
        response = GATHER_RESPONSE_PAGE;
    } else if (completion->service_action == 'g') {
        response = GATHER_RESPONSE_SAVED;
    }
    GatherEffect effect =
        gather_flow_complete(&rtbbs(s)->conversation.gather, response, completion->service_next);
    if (response == GATHER_RESPONSE_PAGE) {
        session_impl_queue_text(s, completion->text);
    }
    if (effect == GATHER_EDIT || effect == GATHER_SAVED) {
        memset(&rtbbs(s)->editor.draft, 0, sizeof(rtbbs(s)->editor.draft));
    }
    if (effect == GATHER_EDIT) {
        gather_notice(s, GATHER_EDIT);
    } else if (effect == GATHER_SAVED) {
        session_impl_queue_text(s, completion->text);
    } else if (effect == GATHER_FAILED) {
        session_impl_emit(s, completion->text);
    }
}

static void sysop_mail_result(Session *s, const BoardResult *completion, uint64_t now) {
    SysopMailEffect effect = sysop_mail_complete(&rtbbs(s)->conversation.sysop_mail,
                                                 completion->service_action == 'M', now);
    if (effect == SYSOP_MAIL_SENT) {
        rtbbs(s)->editor.editing = 0;
        rtbbs(s)->editor.editor_upload = rtbbs(s)->editor.editor_confirm =
            rtbbs(s)->editor.editor_upload_question = 0;
        memset(&rtbbs(s)->editor.draft, 0, sizeof(rtbbs(s)->editor.draft));
        session_rtbbs_simple_notice(s, DISPLAY_GUIDE_RT_SYSOP_MAIL_SENT, MSG_SYSOP_MAIL_SENT);
    } else {
        rtbbs(s)->editor.editing = 1;
        session_impl_emit(s, completion->text);
    }
}

int session_impl_message_result(Session *s, const BoardResult *completion, uint64_t now) {
    SessionConversation *chat = &rtbbs(s)->conversation;
    if (chat->gather.pending) {
        gather_result(s, completion);
    } else if (chat->sysop_mail.pending) {
        sysop_mail_result(s, completion, now);
    } else {
        return 0;
    }
    session_impl_prompt(s);
    return 1;
}

enum {
    FILE_BOARD_PATH_BYTES = 48,
    FILE_BOARD_SETTING_BYTES = 255,
    BOARD_SETTING_BYTES = 1023,
    SHUTDOWN_MAX_SECONDS = 86400
};

typedef enum {
    SERVICE_UNHANDLED,
    SERVICE_INVALID,
    SERVICE_HANDLED,
    SERVICE_SUBMIT,
    SERVICE_DISPLAY
} ServiceRoute;

static int service_scope(const Session *s) {
    const Ui *ui = &rtbbs_const(s)->presentation.ui;
    return ui->enabled ? (int)ui->language + 1 : 0;
}

static void sysop_mail_begin(Session *s, const char *title) {
    if (!sysop_mail_ready(&rtbbs(s)->conversation.sysop_mail, s->core.now)) {
        session_rtbbs_simple_notice(s, DISPLAY_GUIDE_RT_SYSOP_MAIL_RATE, MSG_SYSOP_MAIL_RATE);
        return;
    }
    if (!board_feature_enabled("mail")) {
        session_impl_emit(s, "ERR feature disabled\r\n");
        return;
    }
    if (!sysop_mail_title_valid(title)) {
        session_impl_emit(s, "ERR title 1..80 bytes, no controls\r\n");
        return;
    }
    memset(&rtbbs(s)->editor.draft, 0, sizeof(rtbbs(s)->editor.draft));
    rtbbs(s)->editor.draft.op = '?';
    rtbbs(s)->editor.draft.action = 'M';
    strcpy(rtbbs(s)->editor.draft.title, title);
    rtbbs(s)->editor.editing = 1;
    session_impl_undo_clear(s);
    session_rtbbs_simple_notice(s, DISPLAY_GUIDE_RT_SYSOP_MAIL_EDIT, MSG_SYSOP_MAIL_EDIT);
}

static ServiceRoute board_label_request(BoardRequest *q, const char *arg) {
    const char *tail;
    if (!session_impl_number_arg(arg, &q->number, &tail) || (*tail && *tail != ' ')) {
        return SERVICE_INVALID;
    }
    while (*tail == ' ') {
        tail++;
    }
    if (strlen(tail) > MMM_LABEL_MAX || (*tail && !session_impl_safe_text(tail))) {
        return SERVICE_INVALID;
    }
    q->op = BOARD_NOTE_VIEW;
    q->action = 'L';
    q->scope = *tail != 0;
    strcpy(q->title, tail);
    return SERVICE_SUBMIT;
}

static ServiceRoute setting_request(BoardRequest *q, const char *text, size_t limit) {
    if (strlen(text) > limit || !session_impl_safe_text(text)) {
        return SERVICE_INVALID;
    }
    strcpy(q->body, text);
    return SERVICE_SUBMIT;
}

/* arg begins at the separator. Omission and explicit ALL have distinct user scopes. */
static int report_arguments(const char *arg, BoardRequest *q, int allow_cursor, int *all) {
    if (!*arg) {
        return 1;
    }
    const char *tail;
    arg++;
    if (!strncmp(arg, "ALL", 3) && (!arg[3] || arg[3] == ' ')) {
        *all = 1;
        tail = arg + 3;
    } else if (!session_impl_number_arg(arg, &q->number, &tail)) {
        return 0;
    }
    if (!*tail) {
        return 1;
    }
    return allow_cursor && *tail == ' ' && session_impl_number_arg(tail + 1, &q->cursor, &tail) &&
           !*tail;
}

static ServiceRoute file_service(BoardRequest *q, const char *line) {
    q->op = 'Y';
    if (!strncmp(line, "FILEBOARDINFO ", 14)) {
        const char *path = line + 14;
        if (strlen(path) > FILE_BOARD_PATH_BYTES || !session_impl_safe_text(path)) {
            return SERVICE_INVALID;
        }
        q->action = VAULT_CMD_BOARDINFO;
        strcpy(q->title, path);
        return SERVICE_DISPLAY;
    }
    if (!strncmp(line, "FILEBOARDSET ", 13)) {
        q->action = VAULT_CMD_BOARDSET;
        return setting_request(q, line + 13, FILE_BOARD_SETTING_BYTES);
    }
    const char *arg;
    if (!strcmp(line, "FILEHISTORY") || !strncmp(line, "FILEHISTORY ", 12)) {
        q->action = VAULT_CMD_HISTORY;
        arg = line + 11;
    } else if (!strcmp(line, "FILESTATS") || !strncmp(line, "FILESTATS ", 10)) {
        q->action = VAULT_CMD_STATS;
        arg = line + 9;
    } else {
        return SERVICE_UNHANDLED;
    }
    /* The vault uses number 0 for both omitted and explicit ALL. */
    int all = 0;
    if (!report_arguments(arg, q, 1, &all)) {
        return SERVICE_INVALID;
    }
    snprintf(q->title, sizeof(q->title), "%u", q->cursor);
    return SERVICE_DISPLAY;
}

static ServiceRoute user_report(BoardRequest *q, const char *line) {
    const char *arg;
    if (!strcmp(line, "USERLOG") || !strncmp(line, "USERLOG ", 8)) {
        q->action = 'U';
        arg = line + 7;
    } else if (!strcmp(line, "USERTABLE") || !strncmp(line, "USERTABLE ", 10)) {
        q->action = 'u';
        arg = line + 9;
    } else if (!strcmp(line, "USERSTATS") || !strncmp(line, "USERSTATS ", 10)) {
        q->action = 'V';
        arg = line + 9;
    } else {
        return SERVICE_UNHANDLED;
    }
    if (!report_arguments(arg, q, q->action != 'V', &q->notes_unread)) {
        return SERVICE_INVALID;
    }
    return SERVICE_DISPLAY;
}

static ServiceRoute board_service(BoardRequest *q, const char *line) {
    const char *tail;
    if (!strncmp(line, "BOARDLABEL ", 11)) {
        return board_label_request(q, line + 11);
    }
    if (!strncmp(line, "BOARDSET ", 9)) {
        q->action = 'b';
        return setting_request(q, line + 9, BOARD_SETTING_BYTES);
    }
    if (!strncmp(line, "BOARDINFO ", 10)) {
        q->action = 'i';
        if (!session_impl_number_arg(line + 10, &q->number, &tail) || *tail) {
            return SERVICE_INVALID;
        }
    } else if (!strcmp(line, "BOARDLOG") || !strncmp(line, "BOARDLOG ", 9)) {
        q->action = 'j';
        if (line[8] && (!session_impl_number_arg(line + 9, &q->cursor, &tail) || *tail)) {
            return SERVICE_INVALID;
        }
    } else if (!strcmp(line, "SIGOPS")) {
        q->action = 'v';
    } else if (!strncmp(line, "SIGOP ", 6)) {
        q->action = 's';
        if (!session_impl_number_arg(line + 6, &q->number, &tail) || *tail != ' ') {
            return SERVICE_INVALID;
        }
        if (strcmp(tail + 1, "NONE") &&
            (!session_impl_number_arg(tail + 1, &q->cursor, &tail) || *tail)) {
            return SERVICE_INVALID;
        }
        return SERVICE_SUBMIT;
    } else {
        return SERVICE_UNHANDLED;
    }
    return SERVICE_DISPLAY;
}

static ServiceRoute connection_service(Session *s, BoardRequest *q, const char *line) {
    if (!strcmp(line, "CONNECTIONS")) {
        q->action = 'L';
        return SERVICE_DISPLAY;
    }
    if (!strncmp(line, "ANNOUNCE ", 9)) {
        q->action = 'A';
        if (!chat_text_valid(line + 9)) {
            return SERVICE_INVALID;
        }
        strcpy(q->body, line + 9);
        return SERVICE_SUBMIT;
    }
    if (!strncmp(line, "DISCONNECT ", 11)) {
        const char *tail;
        q->action = 'K';
        if (!session_impl_number_arg(line + 11, &q->number, &tail)) {
            return SERVICE_INVALID;
        }
        if (!*tail && session_rtbbs_display_available(s) &&
            session_display_emit_menu(s, DISPLAY_DISCONNECT_CONFIRM,
                                      &(DisplayMenuView){.admin_target = q->number})) {
            return SERVICE_HANDLED;
        }
        return !strcmp(tail, " CONFIRM") ? SERVICE_SUBMIT : SERVICE_INVALID;
    }
    if (!strcmp(line, "SHUTDOWN NOW")) {
        if (session_rtbbs_display_available(s) &&
            session_display_emit(s, DISPLAY_SHUTDOWN_CONFIRM)) {
            return SERVICE_HANDLED;
        }
        return SERVICE_INVALID;
    }
    if (!strcmp(line, "SHUTDOWN CANCEL")) {
        q->action = 'C';
    } else if (!strcmp(line, "SHUTDOWN NOW CONFIRM")) {
        q->action = 'S';
    } else if (!strncmp(line, "SHUTDOWN ", 9)) {
        const char *tail;
        q->action = 'S';
        if (!session_impl_number_arg(line + 9, &q->number, &tail) ||
            q->number > SHUTDOWN_MAX_SECONDS || *tail != ' ' || !chat_text_valid(tail + 1)) {
            return SERVICE_INVALID;
        }
        strcpy(q->body, tail + 1);
    } else {
        return SERVICE_UNHANDLED;
    }
    return SERVICE_SUBMIT;
}

static void begin_service_report(Session *s, const BoardRequest *q) {
    ReportNavigation *report = &rtbbs(s)->reading.report;
    ReportKind kind;
    if (q->op == 'Y') {
        if (q->action == VAULT_CMD_HISTORY || q->action == VAULT_CMD_STATS) {
            kind = q->action == VAULT_CMD_HISTORY ? REPORT_FILEHISTORY : REPORT_FILESTATS;
            report_navigation_begin(report, kind, q->number, !q->number);
        }
        return;
    }
    switch (q->action) {
    case 'j':
        kind = REPORT_BOARDLOG;
        break;
    case 'u':
        kind = REPORT_USERTABLE;
        break;
    case 'U':
        kind = REPORT_USERLOG;
        break;
    case 'V':
        kind = REPORT_NONE;
        break;
    default:
        return;
    }
    report_navigation_begin(report, kind, q->number ? q->number : s->core.user, q->notes_unread);
}

static ServiceRoute service_request(Session *s, BoardRequest *q, const char *line) {
    if (!strncmp(line, "FILE", 4)) {
        return file_service(q, line);
    }
    if (!strncmp(line, "USER", 4)) {
        return user_report(q, line);
    }
    if (!strncmp(line, "BOARD", 5) || !strncmp(line, "SIGOP", 5)) {
        return board_service(q, line);
    }
    return connection_service(s, q, line);
}

int session_impl_service_command(Session *s, char *line) {
    if (!strncmp(line, "SYSOPMAIL ", 10)) {
        sysop_mail_begin(s, line + 10);
        return 1;
    }
    BoardRequest q = {0};
    q.op = '!';
    q.scope = service_scope(s);
    if (!strcmp(line, "GATHER") || !strcmp(line, "GATHER READ")) {
        q.action = 'G';
        session_impl_submit(s, &q);
        gather_flow_read_submitted(&rtbbs(s)->conversation.gather, !strcmp(line, "GATHER READ"),
                                   s->core.pending);
        return 1;
    }
    switch (service_request(s, &q, line)) {
    case SERVICE_UNHANDLED:
        return 0;
    case SERVICE_INVALID:
        session_impl_emit(s, "ERR command\r\n");
        break;
    case SERVICE_HANDLED:
        break;
    case SERVICE_SUBMIT:
        session_impl_submit(s, &q);
        break;
    case SERVICE_DISPLAY:
        if (q.op == 'Y' || !strcmp(session_ui_name(s), "rtbbs")) {
            session_rtbbs_submit_display(s, &q);
        } else {
            session_impl_submit(s, &q);
        }
        if (s->core.pending) {
            begin_service_report(s, &q);
        }
        break;
    }
    return 1;
}

static GatherInput gather_input_kind(const char *line) {
    if (!strcmp(line, "/CANCEL")) {
        return GATHER_INPUT_CANCEL;
    }
    if (!strcmp(line, "//")) {
        return GATHER_INPUT_FINISH;
    }
    if (!strcmp(line, "Q")) {
        return GATHER_INPUT_QUIT;
    }
    return !*line || !strcmp(line, "+") ? GATHER_INPUT_NEXT : GATHER_INPUT_TEXT;
}

void session_impl_gather_input(Session *s, const char *line) {
    GatherInput input = gather_input_kind(line);
    GatherEffect effect =
        gather_flow_input(&rtbbs(s)->conversation.gather, input, line, gather_line_valid(line),
                          rtbbs(s)->editor.draft.body, sizeof(rtbbs(s)->editor.draft.body));
    switch (effect) {
    case GATHER_ABORTED:
        memset(&rtbbs(s)->editor.draft, 0, sizeof(rtbbs(s)->editor.draft));
        session_impl_emit(s, "CANCELLED\r\n");
        break;
    case GATHER_EMPTY:
        session_impl_emit(s, "CANCELLED\r\n");
        break;
    case GATHER_EDIT:
        memset(&rtbbs(s)->editor.draft, 0, sizeof(rtbbs(s)->editor.draft));
        gather_notice(s, GATHER_EDIT);
        break;
    case GATHER_INVALID:
        gather_notice(s, GATHER_INVALID);
        break;
    case GATHER_NEXT_PAGE: {
        BoardRequest q = {0};
        q.op = '!';
        q.action = 'G';
        q.cursor = rtbbs(s)->conversation.gather.cursor;
        session_impl_submit(s, &q);
        gather_flow_read_submitted(&rtbbs(s)->conversation.gather,
                                   rtbbs(s)->conversation.gather.mode == 2, s->core.pending);
        break;
    }
    case GATHER_POST:
        rtbbs(s)->editor.draft.op = '!';
        rtbbs(s)->editor.draft.action = 'g';
        rtbbs(s)->editor.draft.scope = service_scope(s);
        session_impl_submit(s, &rtbbs(s)->editor.draft);
        gather_flow_post_submitted(&rtbbs(s)->conversation.gather, s->core.pending);
        break;
    default:
        break;
    }
}
