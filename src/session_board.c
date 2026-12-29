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
#include "session_internal.h"
#include "session_display.h"
#include "command_word.h"
#include "menu.h"
#include "chat.h"
#include "date_filter.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <openssl/crypto.h>

/* Preserve the routing distinction between an invalid suffix (handled here)
 * and an unrelated command such as GETFILE (handled by another parser). */
static char board_option_action(const char *line, const char **arg) {
    if (!strncmp(line, "BOARDOPTIONS", 12)) {
        *arg = line + 12;
        return 'O';
    }
    if (!strncmp(line, "BOARDACCESS", 11)) {
        *arg = line + 11;
        return 'A';
    }
    if (!strncmp(line, "INFOEDIT", 8)) {
        *arg = line + 8;
        return 'I';
    }
    if (!strncmp(line, "BOARDPASS ", 10)) {
        *arg = line + 9;
        return 'P';
    }
    if (!strncmp(line, "BOARDDELETE ", 12)) {
        *arg = line + 11;
        return 'D';
    }
    if (!strncmp(line, "MOVE ", 5)) {
        *arg = line + 4;
        return 'M';
    }
    if (!strcmp(line, "GET") || !strncmp(line, "GET ", 4)) {
        *arg = line + 3;
        return 'G';
    }
    return 0;
}

/* MOVE, MOVEBRANCH and AUTHOR require a second number and an exact confirmation. */
static int confirmed_number(const char *tail, uint32_t *number) {
    const char *end;
    return *tail == ' ' && session_impl_number_arg(tail + 1, number, &end) &&
           !strcmp(end, " CONFIRM");
}

static int prompt_board_delete(Session *s, DisplayScreen screen, uint32_t target) {
    return session_rtbbs_display_available(s) &&
           session_display_emit_menu(s, screen, &(DisplayMenuView){.admin_target = target});
}

static int board_option_tail(BoardRequest *q, const char *tail, uint32_t board) {
    if (q->action == 'O' && *tail == ' ') {
        if (strlen(tail + 1) > 120) {
            return 0;
        }
        strcpy(q->body, tail + 1);
        for (char *p = q->body; *p && *p != ' '; p++) {
            if (*p >= 'a' && *p <= 'z') {
                *p -= 32;
            }
        }
        return 1;
    }
    if (q->action == 'A' && *tail == ' ') {
        return session_impl_number_arg(tail + 1, &q->cursor, &tail) && !*tail;
    }
    if (q->action == 'P' && !strcmp(tail, " NONE CONFIRM")) {
        q->action = 'C';
        return 1;
    }
    if (q->action == 'D') {
        return !strcmp(tail, " CONFIRM");
    }
    if (q->action == 'M') {
        q->cursor = q->number;
        q->number = board;
        return confirmed_number(tail, &q->audit_article);
    }
    return !*tail;
}

int session_impl_board_options(Session *s, char *line) {
    const char *arg;
    char action = board_option_action(line, &arg);
    if (!action) {
        return 0;
    }
    BoardRequest q = {0};
    q.op = '(';
    q.action = action;
    q.number = action == 'G' ? s->core.current : s->core.board;
    const char *tail = arg;
    if (*arg && (*arg != ' ' || !session_impl_number_arg(arg + 1, &q.number, &tail))) {
        goto board_syntax;
    }
    if (action == 'D' && !*tail && prompt_board_delete(s, DISPLAY_ADMIN_BOARD_DELETE, q.number)) {
        return 1;
    }
    if (!board_option_tail(&q, tail, s->core.board)) {
        goto board_syntax;
    }
    if (q.action == 'P' && s->core.now < s->core.auth_after) {
        session_impl_emit(s, "ERR try later\r\n");
        return 1;
    }
    session_rtbbs_submit_reply(s, &q,
                               q.action == 'A' || (q.action == 'O' && !*q.body)
                                   ? RTBBS_DISPLAY_REPLY
                                   : RTBBS_DEFAULT_REPLY);
    if (q.action == 'A' && s->core.pending) {
        report_navigation_begin(&rtbbs(s)->reading.report, REPORT_BOARDACCESS, q.number, 0);
    }
    return 1;
board_syntax:
    session_impl_emit(s, "ERR command\r\n");
    return 1;
}

static int board_access_arguments(BoardRequest *q, const char *arg) {
    const char *tail;
    if (!session_impl_number_arg(arg, &q->number, &tail)) {
        return 0;
    }
    if (q->action == 'o') {
        return confirmed_number(tail, &q->cursor);
    }
    if (strcmp(tail, " ON") && strcmp(tail, " OFF")) {
        return 0;
    }
    q->cursor = !strcmp(tail, " ON");
    return 1;
}

/* A bare verb is left for other handlers. A trailing space with an empty
 * argument matches here and must produce the ordinary syntax error. */
static char structure_action(const char *line, const char **arg) {
    static const struct {
        const char *verb;
        char action;
    } commands[] = {
        {"MOVEBRANCH", 'B'},
        {"BOARDDELETEALL", 'D'},
        {"AUTHOR", 'o'},
        {"BOARDGUEST", 'p'},
    };
    for (size_t i = 0; i < sizeof(commands) / sizeof(*commands); i++) {
        if (command_exact_argument(line, commands[i].verb, arg) && *arg) {
            return commands[i].action;
        }
    }
    return 0;
}

int session_impl_board_structure_command(Session *s, char *line) {
    const char *arg, *tail;
    char action = structure_action(line, &arg);
    if (!action) {
        return 0;
    }
    BoardRequest q = {0};
    q.action = action;
    q.op = action == 'B' ? '(' : '}';
    if (action == 'B') {
        q.number = s->core.board;
        if (!session_impl_number_arg(arg, &q.cursor, &tail) ||
            !confirmed_number(tail, &q.audit_article)) {
            goto board_syntax;
        }
    } else if (action == 'D') {
        if (!session_impl_number_arg(arg, &q.number, &tail)) {
            goto board_syntax;
        }
        if (!*tail && prompt_board_delete(s, DISPLAY_ADMIN_BOARD_CASCADE, q.number)) {
            return 1;
        }
        if (strcmp(tail, " CASCADE CONFIRM")) {
            goto board_syntax;
        }
    } else if (!board_access_arguments(&q, arg)) {
        goto board_syntax;
    }
    session_impl_submit(s, &q);
    return 1;
board_syntax:
    session_impl_emit(s, "ERR command\r\n");
    return 1;
}

int session_impl_board_unlock_result(Session *s, const BoardResult *completion, uint64_t now) {
    (void)now;
    if (completion->service_action == '1') {
        rtbbs(s)->auth.board_enter = completion->service_number;
        rtbbs(s)->auth.board_lock = completion->board_grant;
        rtbbs(s)->auth.password_mode = 'b';
    }
    if (completion->service_action == '2') {
        BoardRequest q = {0};
        q.op = 'j';
        q.number = completion->service_number;
        session_impl_submit(s, &q);
        return 1;
    }

    return 0;
}
