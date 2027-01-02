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
#include "connection_protocol.h"
#include "runtime_limits.h"
#include "app_limits.h"
#include "session_internal.h"
#include "session_display.h"
#include "menu.h"
#include "chat.h"
#include "date_filter.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <openssl/crypto.h>

static void finish_preference_exit(Session *s, const OperationResult *completion) {
    PreferenceExit action = preference_exit_complete(&rtbbs(s)->presentation.preferences,
                                                     completion->feedback.preferences_saved);
    if (action == PREF_EXIT_NONE) {
        session_impl_emit(s, completion->text);
        return;
    }
    session_rtbbs_command(s, action == PREF_EXIT_LOGOUT ? "LOGOUT" : "QUIT");
}

/* These interactions consume the result before mail and vault navigation. */
static int finish_interaction(Session *s, const OperationResult *completion, SessionResultView view,
                              int cancelled) {
    if (cancelled) {
        session_rtbbs_simple_notice(s, DISPLAY_GUIDE_RT_SCAN_STOP, MSG_SCAN_STOP);
        return 1;
    }
    if (rtbbs(s)->presentation.game_menu && view.page && view.page->kind == OPERATION_PAGE_DOORS &&
        session_display_emit_doors(s, &view.page->data.doors, 1)) {
        return 1;
    }
    if (rtbbs(s)->presentation.preferences.exit_action) {
        finish_preference_exit(s, completion);
        return 1;
    }
    if (completion->service_action == 'E') {
        rtbbs(s)->presentation.ui.input = completion->service_number == 2 ? UI_REPLY : UI_POST;
        return 1;
    }
    return 0;
}

static void observe_navigation(Session *s, const OperationResult *completion) {
    if (completion->mail_notify_user) {
        session_mail_notify_result(s, completion);
    }
    if (vault_navigation_complete(&rtbbs(s)->files.vault, completion->feedback.file_board_info)) {
        rtbbs(s)->files.file_selected = 0;
        rtbbs(s)->files.vault_mode = 1;
        rtbbs(s)->mail_state.mail_mode = 0;
    }
    mail_navigation_observe(&rtbbs(s)->mail_state.mail,
                            session_impl_mail_event(completion->mail_action), completion->mail_id);
}

static void show_connections(Session *s, const OperationPage *page) {
    if (!s->core.user || !s->core.admin) {
        return;
    }
    const ConnectionSummary *rows = page->data.connections.rows;
    size_t count = page->data.connections.count;
    if (session_rtbbs_display_available(s)) {
        if (!session_display_emit_admin_connections(s, rows, count)) {
            session_display_unavailable(s);
        }
        return;
    }
    char text[BOARD_REPLY];
    if (count <= CONNECTION_MAX && connection_protocol_list(rows, count, text, sizeof(text))) {
        session_impl_emit(s, text);
    } else {
        session_impl_emit(s, "ERR connection report\r\n");
    }
}

static int show_connection_result(Session *s, const OperationResult *completion,
                                  SessionResultView view) {
    if (view.status != SESSION_RESULT_OK) {
        return 0;
    }
    if (view.page && view.page->kind == OPERATION_PAGE_CONNECTIONS) {
        show_connections(s, view.page);
        return 1;
    }
    if (!completion->feedback.connection_control || !session_rtbbs_display_available(s)) {
        return 0;
    }
    session_display_menu_or_notice(s, DISPLAY_ADMIN_CONTROL_RESULT,
                                   &(DisplayMenuView){.admin_target = completion->service_number,
                                                      .admin_action = completion->service_action});
    return 1;
}

/* Each handler owns its prompt and can consume the result. Keep the order
 * explicit: multiple features can have pending state at the same time. */
static int finish_navigation(Session *s, const OperationResult *completion, uint64_t now) {
    if (session_impl_conference_result(s, completion)) {
        return 1;
    }
    if (session_impl_traversal_result(s, completion, now)) {
        return 1;
    }
    if (session_impl_mail_batch_result(s, completion, now)) {
        /* The continuation arms the binary request during submission. If it
         * was rejected, no second result will arrive to restore the prompt. */
        if (s->connection.zmodem_start && !s->core.pending) {
            s->connection.zmodem_start = 0;
            if (session_core_live(&s->core)) {
                session_impl_prompt(s);
            }
        }
        return 1;
    }
    if (session_impl_vault_children_result(s, completion, now)) {
        return 1;
    }
    if (session_impl_status_result(s, completion, now)) {
        return 1;
    }
    if (session_impl_profile_walk_result(s, completion, now)) {
        return 1;
    }
    if (session_impl_batch_copy_result(s, completion, now)) {
        return 1;
    }
    return session_impl_report_result(s, completion, now);
}

static void finish_operation(Session *s, const OperationResult *completion, SessionResultView view,
                             uint64_t now) {
    if (session_impl_vault_edit_result(s, completion, now)) {
        return;
    }
    if (session_impl_message_result(s, completion, now)) {
        return;
    }
    if (session_impl_mail_result(s, completion, view)) {
        return;
    }
    if (session_impl_chat_result(s, completion, now)) {
        return;
    }
    if (session_impl_transfer_result(s, completion, now)) {
        return;
    }
    if (session_impl_binary_result(s, completion, now)) {
        return;
    }
    if (session_impl_authentication_result(s, completion, now)) {
        return;
    }
    if (session_impl_board_unlock_result(s, completion, now)) {
        return;
    }
    if (session_impl_buffer_result(s, completion, now)) {
        return;
    }
    if (session_impl_password_prompt_result(s, completion, now)) {
        return;
    }
    if (session_impl_board_editor_result(s, completion, now)) {
        return;
    }
    if (session_impl_account_flags_result(s, completion, now)) {
        return;
    }
    session_impl_article_result(s, completion, view);
}

void session_rtbbs_result(Session *s, const OperationResult *completion, SessionResultView view,
                          uint64_t now, int cancelled) {
    /* The shared receiver has already applied Core effects exactly once. */
    if (view.status == SESSION_RESULT_IGNORED || view.status == SESSION_RESULT_REVOKED) {
        return;
    }
    if (finish_interaction(s, completion, view, cancelled)) {
        session_impl_prompt(s);
        return;
    }
    observe_navigation(s, completion);
    if (session_impl_web_update_result(s, completion, view) ||
        session_impl_web_view_result(s, completion, view)) {
        return;
    }
    if (show_connection_result(s, completion, view) ||
        session_rtbbs_member_display(s, completion, view)) {
        session_impl_prompt(s);
        return;
    }
    if (finish_navigation(s, completion, now)) {
        return;
    }
    if (completion->auth) {
        rtbbs(s)->presentation.classic_input = 0;
        rtbbs(s)->presentation.classic_id = 0;
        rtbbs(s)->presentation.classic_area = CM_MAIN;
        check_traversal_reset(&rtbbs(s)->reading.check);
    }
    finish_operation(s, completion, view, now);
}
