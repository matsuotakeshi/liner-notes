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

int session_impl_message_result(Session *s, const BoardResult *completion, uint64_t now) {
    (void)now;
    if (rtbbs(s)->conversation.gather.pending) {
        GatherResponse response = completion->service_action == 'G'   ? GATHER_RESPONSE_PAGE
                                  : completion->service_action == 'g' ? GATHER_RESPONSE_SAVED
                                                                      : GATHER_RESPONSE_OTHER;
        GatherEffect effect = gather_flow_complete(&rtbbs(s)->conversation.gather, response,
                                                   completion->service_next);
        if (response == GATHER_RESPONSE_PAGE)
            session_impl_queue_text(s, completion->text);
        if (effect == GATHER_EDIT || effect == GATHER_SAVED)
            memset(&rtbbs(s)->editor.draft, 0, sizeof(rtbbs(s)->editor.draft));
        if (effect == GATHER_EDIT)
            gather_notice(s, GATHER_EDIT);
        else if (effect == GATHER_SAVED)
            session_impl_queue_text(s, completion->text);
        else if (effect == GATHER_FAILED)
            session_impl_emit(s, completion->text);
        session_impl_prompt(s);
        return 1;
    }
    if (rtbbs(s)->conversation.sysop_mail.pending) {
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
        session_impl_prompt(s);
        return 1;
    }

    return 0;
}

int session_impl_service_command(Session *s, char *line) {
    BoardRequest q = {0};
    q.op = '!';
    q.scope = rtbbs(s)->presentation.ui.enabled ? (int)rtbbs(s)->presentation.ui.language + 1 : 0;
    if (!strncmp(line, "BOARDLABEL ", 11)) {
        const char *tail;
        if (!session_impl_number_arg(line + 11, &q.number, &tail) || (*tail && *tail != ' '))
            goto invalid;
        while (*tail == ' ')
            tail++;
        if (strlen(tail) > MMM_LABEL_MAX || (*tail && !session_impl_safe_text(tail)))
            goto invalid;
        q.op = BOARD_NOTE_VIEW;
        q.action = 'L';
        q.scope = *tail != 0;
        strcpy(q.title, tail);
        session_impl_submit(s, &q);
        return 1;
    }
    if (!strcmp(line, "GATHER") || !strcmp(line, "GATHER READ")) {
        q.action = 'G';
        session_impl_submit(s, &q);
        gather_flow_read_submitted(&rtbbs(s)->conversation.gather, !strcmp(line, "GATHER READ"),
                                   s->core.pending);
        return 1;
    }
    if (!strncmp(line, "SYSOPMAIL ", 10)) {
        const char *title = line + 10;
        if (!sysop_mail_ready(&rtbbs(s)->conversation.sysop_mail, s->core.now)) {
            session_rtbbs_simple_notice(s, DISPLAY_GUIDE_RT_SYSOP_MAIL_RATE, MSG_SYSOP_MAIL_RATE);
            return 1;
        }
        if (!board_feature_enabled("mail")) {
            session_impl_emit(s, "ERR feature disabled\r\n");
            return 1;
        }
        if (!sysop_mail_title_valid(title)) {
            session_impl_emit(s, "ERR title 1..80 bytes, no controls\r\n");
            return 1;
        }
        memset(&rtbbs(s)->editor.draft, 0, sizeof(rtbbs(s)->editor.draft));
        rtbbs(s)->editor.draft.op = '?';
        rtbbs(s)->editor.draft.action = 'M';
        strcpy(rtbbs(s)->editor.draft.title, title);
        rtbbs(s)->editor.editing = 1;
        session_impl_undo_clear(s);
        session_rtbbs_simple_notice(s, DISPLAY_GUIDE_RT_SYSOP_MAIL_EDIT, MSG_SYSOP_MAIL_EDIT);
        return 1;
    }
    if (!strncmp(line, "FILEBOARDINFO ", 14)) {
        q.op = 'Y';
        q.action = VAULT_CMD_BOARDINFO;
        if (strlen(line + 14) > 48 || !session_impl_safe_text(line + 14))
            goto invalid;
        strcpy(q.title, line + 14);
        session_rtbbs_submit_display(s, &q);
        return 1;
    }
    if (!strncmp(line, "FILEBOARDSET ", 13) || !strcmp(line, "FILESTATS") ||
        !strncmp(line, "FILESTATS ", 10) || !strcmp(line, "FILEHISTORY") ||
        !strncmp(line, "FILEHISTORY ", 12)) {
        q.op = 'Y';
        if (!strncmp(line, "FILEBOARDSET ", 13)) {
            q.action = VAULT_CMD_BOARDSET;
            if (strlen(line + 13) >= 256 || !session_impl_safe_text(line + 13))
                goto invalid;
            strcpy(q.body, line + 13);
        } else {
            int history = !strncmp(line, "FILEHISTORY", 11);
            q.action = history ? VAULT_CMD_HISTORY : VAULT_CMD_STATS;
            const char *arg = line + (history ? 11 : 9), *tail;
            if (*arg) {
                if (!strncmp(arg + 1, "ALL", 3) && (!arg[4] || arg[4] == ' '))
                    tail = arg + 4;
                else if (!session_impl_number_arg(arg + 1, &q.number, &tail))
                    goto invalid;
                if (*tail &&
                    (*tail != ' ' || !session_impl_number_arg(tail + 1, &q.cursor, &tail) || *tail))
                    goto invalid;
            }
            snprintf(q.title, sizeof(q.title), "%u", q.cursor);
        }
        if (q.action == VAULT_CMD_BOARDSET)
            session_impl_submit(s, &q);
        else
            session_rtbbs_submit_display(s, &q);
        if (q.action != VAULT_CMD_BOARDSET && s->core.pending) {
            report_navigation_begin(&rtbbs(s)->reading.report,
                                    q.action == VAULT_CMD_HISTORY ? REPORT_FILEHISTORY
                                                                  : REPORT_FILESTATS,
                                    q.number, !q.number);
        }
        return 1;
    }
    if (!strcmp(line, "SIGOPS"))
        q.action = 'v';
    else if (!strncmp(line, "SIGOP ", 6)) {
        const char *tail;
        q.action = 's';
        if (!session_impl_number_arg(line + 6, &q.number, &tail) || *tail != ' ')
            goto invalid;
        if (!strcmp(tail + 1, "NONE"))
            q.cursor = 0;
        else if (!session_impl_number_arg(tail + 1, &q.cursor, &tail) || *tail)
            goto invalid;
    } else if (!strncmp(line, "BOARDSET ", 9)) {
        if (strlen(line + 9) >= 1024 || !session_impl_safe_text(line + 9))
            goto invalid;
        q.action = 'b';
        strcpy(q.body, line + 9);
    } else if (!strncmp(line, "BOARDINFO ", 10)) {
        const char *tail;
        q.action = 'i';
        if (!session_impl_number_arg(line + 10, &q.number, &tail) || *tail)
            goto invalid;
    } else if (!strcmp(line, "BOARDLOG") || !strncmp(line, "BOARDLOG ", 9)) {
        const char *tail;
        q.action = 'j';
        if (line[8] && (!session_impl_number_arg(line + 9, &q.cursor, &tail) || *tail))
            goto invalid;
    } else if (!strcmp(line, "USERTABLE") || !strncmp(line, "USERTABLE ", 10) ||
               !strcmp(line, "USERLOG") || !strncmp(line, "USERLOG ", 8) ||
               !strcmp(line, "USERSTATS") || !strncmp(line, "USERSTATS ", 10)) {
        int stats = !strncmp(line, "USERSTATS", 9), table = !strncmp(line, "USERTABLE", 9);
        q.action = stats ? 'V' : table ? 'u' : 'U';
        const char *arg = line + (stats || table ? 9 : 7), *tail;
        if (*arg) {
            arg++;
            if (!strncmp(arg, "ALL", 3) && (!arg[3] || arg[3] == ' ')) {
                q.notes_unread = 1;
                tail = arg + 3;
            } else if (!session_impl_number_arg(arg, &q.number, &tail))
                goto invalid;
            if (*tail && (stats || *tail != ' ' ||
                          !session_impl_number_arg(tail + 1, &q.cursor, &tail) || *tail))
                goto invalid;
        }
    } else if (!strcmp(line, "CONNECTIONS"))
        q.action = 'L';
    else if (!strncmp(line, "ANNOUNCE ", 9)) {
        q.action = 'A';
        if (!chat_text_valid(line + 9))
            goto invalid;
        strcpy(q.body, line + 9);
    } else if (!strncmp(line, "DISCONNECT ", 11)) {
        const char *tail;
        q.action = 'K';
        if (!session_impl_number_arg(line + 11, &q.number, &tail))
            goto invalid;
        if (!*tail && session_rtbbs_display_available(s) &&
            session_display_emit_menu(s, DISPLAY_DISCONNECT_CONFIRM,
                                      &(DisplayMenuView){.admin_target = q.number}))
            return 1;
        if (strcmp(tail, " CONFIRM"))
            goto invalid;
    } else if (!strcmp(line, "SHUTDOWN NOW") && session_rtbbs_display_available(s) &&
               session_display_emit(s, DISPLAY_SHUTDOWN_CONFIRM))
        return 1;
    else if (!strcmp(line, "SHUTDOWN CANCEL"))
        q.action = 'C';
    else if (!strcmp(line, "SHUTDOWN NOW CONFIRM"))
        q.action = 'S';
    else if (!strncmp(line, "SHUTDOWN ", 9)) {
        const char *tail;
        q.action = 'S';
        if (!session_impl_number_arg(line + 9, &q.number, &tail) || !q.number || q.number > 86400 ||
            *tail != ' ' || !chat_text_valid(tail + 1))
            goto invalid;
        strcpy(q.body, tail + 1);
    } else
        return 0;
    if (strchr("LijuvUV", q.action) && !strcmp(session_ui_name(s), "rtbbs"))
        session_rtbbs_submit_display(s, &q);
    else
        session_impl_submit(s, &q);
    if (s->core.pending &&
        (q.action == 'j' || q.action == 'U' || q.action == 'u' || q.action == 'V')) {
        ReportKind kind = q.action == 'j'   ? REPORT_BOARDLOG
                          : q.action == 'u' ? REPORT_USERTABLE
                          : q.action == 'U' ? REPORT_USERLOG
                                            : REPORT_NONE;
        report_navigation_begin(&rtbbs(s)->reading.report, kind, q.number ? q.number : s->core.user,
                                q.notes_unread);
    }
    return 1;
invalid:
    session_impl_emit(s, "ERR command\r\n");
    return 1;
}

void session_impl_gather_input(Session *s, const char *line) {
    GatherInput input = !strcmp(line, "/CANCEL")         ? GATHER_INPUT_CANCEL
                        : !strcmp(line, "//")            ? GATHER_INPUT_FINISH
                        : !strcmp(line, "Q")             ? GATHER_INPUT_QUIT
                        : (!*line || !strcmp(line, "+")) ? GATHER_INPUT_NEXT
                                                         : GATHER_INPUT_TEXT;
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
        rtbbs(s)->editor.draft.scope =
            rtbbs(s)->presentation.ui.enabled ? (int)rtbbs(s)->presentation.ui.language + 1 : 0;
        session_impl_submit(s, &rtbbs(s)->editor.draft);
        gather_flow_post_submitted(&rtbbs(s)->conversation.gather, s->core.pending);
        break;
    default:
        break;
    }
}
