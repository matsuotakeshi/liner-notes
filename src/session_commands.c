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
#include "registration_policy.h"
#include "menu.h"
#include "session_display.h"
#include "chat.h"
#include "date_filter.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <openssl/crypto.h>

int session_rtbbs_defer_exit(Session *s, PreferenceExit action) {
    if (!preference_exit_begin(&rtbbs(s)->presentation.preferences, s->core.user, action)) {
        return 0;
    }
    session_rtbbs_command(s, "PREFS SAVE");
    preference_exit_submitted(&rtbbs(s)->presentation.preferences, s->core.pending);
    return 1;
}

static int utility_command(Session *s, char *line) {
    char out[128];
    if (!strcmp(line, "PING")) {
        session_impl_emit(s, "PONG\r\n");
    } else if (!strcmp(line, "WHO")) {
        unsigned n =
            s->connection.io.online ? s->connection.io.online(s->connection.io.context) : 1;
        snprintf(out, sizeof(out), "WHO %u\r\n", n);
        session_impl_emit(s, out);
    } else if (!strncmp(line, "ECHO ", 5)) {
        session_impl_emit(s, line + 5);
        session_impl_emit(s, "\r\n");
    } else if (!strncmp(line, "WAIT ", 5)) {
        char *end;
        long n = strtol(line + 5, &end, 10);
        if (end == line + 5 || *end || n < 1 || n > 5000) {
            session_impl_emit(s, "ERR WAIT 1..5000\r\n");
        } else {
            s->core.wake = s->core.now + (uint64_t)n;
            session_impl_emit(s, "WAITING\r\n");
        }
    } else if (!strcmp(line, "QUIT")) {
        if (session_rtbbs_defer_exit(s, PREF_EXIT_QUIT)) {
            return 1;
        }
        rtbbs(s)->presentation.preferences.exit_action = PREF_EXIT_NONE;
        if (rtbbs(s)->presentation.ui.enabled) {
            session_display_station(s, DISPLAY_GOODBYE, site_text(1));
        }
        session_impl_emit(s, "BYE\r\n");
        session_core_close(&s->core);
    } else {
        session_impl_emit(s, "ERR command\r\n");
    }

    return 1;
}

void session_rtbbs_command(Session *s, char *line) {
    if (session_impl_application_input(s, line)) {
        return;
    }
    char scratch[INPUT_LINE_MAX + 2];
    if (session_impl_editor_preinput(s, &line, scratch) || session_impl_password_input(s, line) ||
        session_impl_editor_input(s, line)) {
        return;
    }
    static int (*const handlers[])(Session *, char *) = {
        session_impl_board_options,
        session_impl_password_reset_command,
        session_impl_editor_mode_command,
        session_impl_service_command,
        session_impl_conference_command,
        session_topic_command,
        session_impl_mail_command,
        session_impl_conversation_command,
        session_impl_extended_command,
        session_impl_draft_command,
        session_impl_member_rights_command,
        session_impl_preference_command,
        session_impl_search_command,
        session_impl_password_change_command,
        session_impl_transfer_command,
        session_impl_vault_command,
        session_impl_audit_request,
        session_impl_member_directory_command,
        session_impl_door_command,
        session_impl_menu_settings_command,
        session_impl_board_structure_command,
        session_impl_mail_batch_command,
        session_impl_account_command,
        session_impl_article_command,
        utility_command,
    };
    for (size_t i = 0; i < sizeof(handlers) / sizeof(*handlers); i++) {
        if (handlers[i](s, line)) {
            return;
        }
    }
}
