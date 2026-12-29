#define _POSIX_C_SOURCE 200809L
#include "editor_core.h"
#include "batch_protocol.h"
#include "preference_protocol.h"
#include "list_navigation_protocol.h"
#include "traversal_protocol.h"
#include "editor_commands.h"
#include "editor_view.h"
#include "classic_input.h"
#include "terminal_pager.h"
#include "terminal_limits.h"
#include "connector_protocol.h"
#include "runtime_limits.h"
#include "app_limits.h"
#include "session_internal.h"
#include "bounded_text.h"
#include "menu.h"
#include "member_core.h"
#include "chat.h"
#include "date_filter.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <openssl/crypto.h>

int session_impl_preference_command(Session *s, char *line) {
    if (!strcmp(line, "PREFS") || !strcmp(line, "PREFS SAVE") || !strcmp(line, "PREFS LOAD")) {
        if (!s->core.user) {
            session_impl_emit(s, "ERR login required\r\n");
            return 1;
        }
        BoardRequest q = {0};
        q.op = BOARD_PREFERENCES;
        q.number = !strcmp(line, "PREFS SAVE")   ? BOARD_PREF_SAVE
                   : !strcmp(line, "PREFS LOAD") ? BOARD_PREF_LOAD
                                                 : BOARD_PREF_QUERY;
        session_impl_submit(s, &q);
        return 1;
    }
    if (!strcmp(line, "PAGER") || !strcmp(line, "PAGER ON") || !strcmp(line, "PAGER OFF")) {
        if (!strcmp(line, "PAGER ON")) {
            rtbbs(s)->presentation.pager_enabled = 1;
        }
        if (!strcmp(line, "PAGER OFF")) {
            rtbbs(s)->presentation.pager_enabled = 0;
        }
        session_impl_emit(s,
                          rtbbs(s)->presentation.pager_enabled ? "PAGER ON\r\n" : "PAGER OFF\r\n");
        return 1;
    }
    if (!strncmp(line, "PAGER SIZE ", 11)) {
        uint32_t cols, rows;
        const char *tail;
        if (!session_impl_number_arg(line + 11, &cols, &tail) || *tail != ' ' ||
            !session_impl_number_arg(tail + 1, &rows, &tail) || *tail ||
            !terminal_size_valid(cols, rows)) {
            session_impl_emit(s, "ERR pager size\r\n");
            return 1;
        }
        session_dimensions(s, cols, rows);
        session_impl_emit(s, "PAGER SIZE SET\r\n");
        return 1;
    }

    return 0;
}

static const char *const menu_modes[] = {
    [MEMBER_MENU_BEGINNER] = "BEGINNER",
    [MEMBER_MENU_STANDARD] = "STANDARD",
    [MEMBER_MENU_EXPERT] = "EXPERT",
};

int session_menu_mode_parse(const char *label) {
    for (int mode = MEMBER_MENU_BEGINNER; mode <= MEMBER_MENU_EXPERT; mode++) {
        if (!strcmp(label, menu_modes[mode])) {
            return mode;
        }
    }
    return -1;
}

const char *session_menu_mode_name(int mode) {
    if (mode < MEMBER_MENU_BEGINNER || mode > MEMBER_MENU_EXPERT) {
        return menu_modes[MEMBER_MENU_STANDARD];
    }
    return menu_modes[mode];
}

void session_menu_mode_request(OperationRequest *q, int mode) {
    q->op = '}';
    q->action = 'v';
    q->number = (uint32_t)mode;
}

int session_impl_menu_settings_command(Session *s, char *line) {
    char out[128];
    if (!strncmp(line, "MENUMODE ", 9)) {
        int mode = session_menu_mode_parse(line + 9);
        if (mode < 0) {
            session_impl_emit(s, "ERR command\r\n");
            return 1;
        }
        rtbbs(s)->presentation.menu_mode = mode;
        rtbbs(s)->presentation.menu_shown = 0;
        if (s->core.user) {
            BoardRequest q = {0};
            session_menu_mode_request(&q, mode);
            session_impl_submit(s, &q);
        } else {
            session_impl_emit(s, "MENU MODE CHANGED\r\n");
        }
        return 1;
    }
    if (!s->core.user && (!strcmp(line, "HANDLE") || !strncmp(line, "HANDLE ", 7))) {
        if (line[6]) {
            if (!*(line + 7) || !bounded_text_line(line + 7, 25)) {
                session_impl_emit(s, "ERR profile text\r\n");
                return 1;
            }
            snprintf(s->core.guest_handle, sizeof(s->core.guest_handle), "guest:%s", line + 7);
        }
        snprintf(out, sizeof(out), "GUEST HANDLE %s\r\n",
                 *s->core.guest_handle ? s->core.guest_handle : "guest");
        session_impl_emit(s, out);
        return 1;
    }

    return 0;
}

PreferenceValues session_impl_session_preferences(const Session *s) {
    return (PreferenceValues){rtbbs_const(s)->presentation.ui.language,
                              rtbbs_const(s)->presentation.pager_enabled,
                              rtbbs_const(s)->editor.editor_line,
                              s->connection.columns,
                              s->connection.rows,
                              (unsigned)rtbbs_const(s)->editor.editor_numbers,
                              s->connection.transfer_protocol};
}

void session_impl_preferences_request(const Session *s, BoardRequest *q) {
    PreferenceValues values = session_impl_session_preferences(s);
    PreferenceRecord record = preference_pack(&values);
    preference_encode_fields(q, &record);
}

int session_rtbbs_disconnect_preferences(const Session *s, BoardRequest *out) {
    PreferenceValues values = session_impl_session_preferences(s);
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!preference_disconnect_needed(&rtbbs_const(s)->presentation.preferences, s->core.user,
                                      &values)) {
        return 0;
    }
    if (out) {
        out->op = BOARD_PREFERENCES;
        out->number = BOARD_PREF_SAVE;
        out->user = s->core.user;
        out->user_epoch = s->core.user_epoch;
        session_impl_preferences_request(s, out);
    }
    return 1;
}

uint64_t session_rtbbs_ui_signature(const Session *s) {
    PreferenceValues values = session_impl_session_preferences(s);
    return preference_signature(&values);
}
