#define _POSIX_C_SOURCE 200809L
#include "editor_core.h"
#include "command_word.h"
#include "batch_protocol.h"
#include "list_navigation_protocol.h"
#include "session_check_request.h"
#include "session_profile_request.h"
#include "editor_commands.h"
#include "editor_view.h"
#include "classic_input.h"
#include "terminal_pager.h"
#include "connector_protocol.h"
#include "runtime_limits.h"
#include "app_limits.h"
#include "content_limits.h"
#include "session_internal.h"
#include "bounded_text.h"
#include "session_display.h"
#include "menu.h"
#include "chat.h"
#include "date_filter.h"
#include "session_vault_request.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <openssl/crypto.h>

/* Match the whole command. A trailing space introduces an empty argument. */
static int reading_command(const char *line, const char *command) {
    return command_exact_argument(line, command, NULL);
}

static const char *reading_argument(const char *line) {
    const char *space = strchr(line, ' ');
    return space ? space + 1 : NULL;
}

static int reading_board_enabled(Session *s) {
    if (s->core.board_enabled) {
        return 1;
    }
    session_impl_emit(s, "ERR no board\r\n");
    return 0;
}

static int reading_logged_in(Session *s) {
    if (s->core.user) {
        return 1;
    }
    session_impl_emit(s, "ERR login required\r\n");
    return 0;
}

int session_impl_search_command(Session *s, char *line) {
    int from = reading_command(line, "SEARCHFROM");
    if (!from && !reading_command(line, "SEARCH")) {
        return 0;
    }
    if (!reading_board_enabled(s)) {
        return 1;
    }
    BoardRequest q = {0};
    q.op = 'f';
    const char *query = reading_argument(line);
    if (from) {
        query = session_impl_page_filter(query, CONTENT_ID_MAX + 1u, &q.cursor);
        if (!query) {
            session_impl_emit(s, "ERR search cursor\r\n");
            return 1;
        }
    }
    if (!query || !*query || !bounded_text_line(query, BOARD_TITLE)) {
        session_impl_emit(s, "ERR search query\r\n");
        return 1;
    }
    strcpy(q.title, query);
    session_impl_submit(s, &q);
    return 1;
}

int session_impl_audit_request(Session *s, char *line) {
    if (!reading_command(line, "AUDIT")) {
        return 0;
    }
    if (!reading_board_enabled(s)) {
        return 1;
    }
    BoardRequest q = {0};
    q.op = 'A';
    const char *args = reading_argument(line);
    if (args && !session_impl_audit_arguments(args, &q)) {
        session_impl_emit(s, "ERR audit cursor\r\n");
        return 1;
    }
    session_rtbbs_submit_display(s, &q);
    return 1;
}

/* Only UNREAD accepts a literal zero before an optional continuation cursor. */
static int reading_position(const char *arg, uint32_t *number, uint32_t *cursor, int allow_zero) {
    if (!arg) {
        return 1;
    }
    const char *tail;
    if (allow_zero && arg[0] == '0' && (!arg[1] || arg[1] == ' ')) {
        *number = 0;
        tail = arg + 1;
    } else if (!session_impl_number_arg(arg, number, &tail)) {
        return 0;
    }
    if (!*tail) {
        return 1;
    }
    return cursor && *tail == ' ' && session_impl_number_arg(tail + 1, cursor, &tail) && !*tail;
}

static void reading_boards(Session *s, const char *line) {
    if (!reading_board_enabled(s)) {
        return;
    }
    BoardRequest q = {0};
    if (!strcmp(line, "NEXTBOARD")) {
        if (reading_logged_in(s)) {
            q.op = 'J';
            session_impl_submit(s, &q);
        }
        return;
    }
    q.number = 1;
    if (!reading_position(reading_argument(line), &q.number, NULL, 0)) {
        session_impl_emit(s, "ERR board number\r\n");
        return;
    }
    if (reading_command(line, "BOARDS")) {
        q.op = 'b';
        if (session_rtbbs_display_available(s)) {
            q.action = 'T';
        }
        session_rtbbs_submit_display(s, &q);
    } else {
        q.op = 'j';
        session_impl_submit(s, &q);
    }
}

static void reading_marks(Session *s, const char *line) {
    if (!reading_logged_in(s)) {
        return;
    }
    BoardRequest q = {0};
    int unread = reading_command(line, "UNREAD");
    if (unread) {
        q.op = 'v';
    } else if (reading_command(line, "NEW")) {
        q.op = 'n';
    } else {
        q.op = reading_command(line, "UNSEEN") ? 'u' : 's';
        q.number = s->core.current;
    }
    if (!reading_position(reading_argument(line), &q.number, unread ? &q.cursor : NULL, unread)) {
        session_impl_emit(s, "ERR article number\r\n");
        return;
    }
    session_impl_submit(s, &q);
}

static void reading_list(Session *s, const char *line) {
    if (!reading_board_enabled(s)) {
        return;
    }
    BoardRequest q = {0};
    q.number = 1;
    const char *arg = reading_argument(line);
    if (reading_command(line, "NOTES")) {
        q.op = 'O';
        if (arg && reading_command(arg, "UNREAD")) {
            if (!reading_logged_in(s)) {
                return;
            }
            q.notes_unread = 1;
            arg = reading_argument(arg);
        }
    } else {
        q.op = line[0] == 'L' ? 'L' : 'R';
    }
    if (!reading_position(arg, &q.number, NULL, 0)) {
        session_impl_emit(s, "ERR article number\r\n");
        return;
    }
    session_impl_submit(s, &q);
}

static void reading_move(Session *s, const char *line) {
    if (!reading_board_enabled(s)) {
        return;
    }
    BoardRequest q = {0};
    q.number = s->core.current;
    if (reading_command(line, "TREE")) {
        q.op = 'T';
        if (!reading_position(reading_argument(line), &q.number, &q.cursor, 0)) {
            session_impl_emit(s, "ERR tree syntax\r\n");
            return;
        }
        session_rtbbs_submit_display(s, &q);
        return;
    }
    if (!strcmp(line, "PARENT")) {
        q.op = 'U';
    } else if (!strcmp(line, "CHILD")) {
        q.op = 'C';
    } else {
        q.op = !strcmp(line, "NEXT") ? 'N' : 'B';
        q.scope = session_rtbbs_display_available(s);
    }
    session_impl_submit(s, &q);
}

static void reading_compose(Session *s, const char *line) {
    if (!reading_board_enabled(s)) {
        return;
    }
    SessionEditor *editor = &rtbbs(s)->editor;
    memset(&editor->draft, 0, sizeof(editor->draft));
    editor->draft_revision = 0;
    session_impl_undo_clear(s);
    const char *title = line + 5;
    if (!strncmp(line, "RESPOND ", 8)) {
        if (!s->core.current) {
            session_impl_emit(s, "ERR no current article\r\n");
            return;
        }
        editor->draft.number = s->core.current;
        title = line + 8;
    } else if (!strncmp(line, "REPLY ", 6)) {
        if (!session_impl_number_arg(line + 6, &editor->draft.number, &title) || *title != ' ') {
            session_impl_emit(s, "ERR reply syntax\r\n");
            return;
        }
        title++;
    }
    if (!*title || !bounded_text_line(title, BOARD_TITLE)) {
        session_impl_emit(s, "ERR title 1..80 bytes, no controls\r\n");
        return;
    }
    strcpy(editor->draft.title, title);
    editor->draft.op = 'e';
    session_impl_submit(s, &editor->draft);
}

int session_impl_article_command(Session *s, char *line) {
    if (!strcmp(line, "NEXTBOARD") || reading_command(line, "BOARDS") ||
        !strncmp(line, "BOARD ", 6)) {
        reading_boards(s, line);
    } else if (reading_command(line, "SEEN") || reading_command(line, "UNSEEN") ||
               reading_command(line, "UNREAD") || reading_command(line, "NEW")) {
        reading_marks(s, line);
    } else if (reading_command(line, "HELP")) {
        const char *topic = reading_argument(line);
        session_impl_show_help(s, topic ? topic : "");
    } else if (!strcmp(line, "PARENT") || !strcmp(line, "CHILD") || !strcmp(line, "NEXT") ||
               !strcmp(line, "PREV") || reading_command(line, "TREE")) {
        reading_move(s, line);
    } else if (!strncmp(line, "POST ", 5) || !strncmp(line, "REPLY ", 6) ||
               !strncmp(line, "RESPOND ", 8)) {
        reading_compose(s, line);
    } else if (reading_command(line, "NOTES") || reading_command(line, "LIST") ||
               !strncmp(line, "READ ", 5)) {
        reading_list(s, line);
    } else {
        return 0;
    }
    return 1;
}

int session_impl_traversal_result(Session *s, const BoardResult *completion, uint64_t now) {
    (void)now;
    if (completion->service_action == 'n') {
        check_traversal_begin(&rtbbs(s)->reading.check, completion->service_number,
                              completion->since, completion->until);
        session_impl_check_page(s);
        return 1;
    }
    if (rtbbs(s)->reading.check.committing) {
        check_traversal_committed(&rtbbs(s)->reading.check, completion->feedback.checkpoint_saved);
        session_impl_emit(s, completion->text);
        session_impl_prompt(s);
        return 1;
    }
    if (rtbbs(s)->reading.check.pending) {
        check_traversal_page(&rtbbs(s)->reading.check, completion->feedback.page_found,
                             completion->feedback.page_next);
        session_impl_emit(s, completion->text);
        if (session_rtbbs_display_available(s)) {
            session_display_menu_or_notice(s,
                                           rtbbs(s)->reading.check.automatic
                                               ? DISPLAY_RT_CHECK_AUTOMATIC
                                               : DISPLAY_RT_CHECK_MANUAL,
                                           NULL);
        } else {
            session_impl_queue_text(
                s, rtbbs(s)->reading.check.automatic ? "CHECK NEXT / CHECK CANCEL (AUTO)\r\n"
                   : rtbbs(s)->presentation.ui.language == LANGUAGE_JA
                       ? "CHECK NEXT: 続き / CHECK DONE: 確認日時を保存 / CHECK CANCEL: 中断\r\n"
                       : "CHECK NEXT / CHECK DONE / CHECK CANCEL\r\n");
        }
        session_impl_prompt(s);
        return 1;
    }

    return 0;
}

int session_impl_profile_walk_result(Session *s, const BoardResult *completion, uint64_t now) {
    (void)now;
    if (rtbbs(s)->reading.profile_walk.pending) {
        ListContinuation page = {completion->feedback.page_found, completion->feedback.page_next};
        profile_walk_complete(&rtbbs(s)->reading.profile_walk, page.next);
        session_impl_queue_text(s, completion->text);
        if (page.next) {
            rtbbs(s)->presentation.classic_input = CI_PROF_NEXT;
            session_display_menu_or_notice(s, DISPLAY_PROFILE_NEXT_INPUT, NULL);
        } else {
            session_impl_prompt(s);
        }
        return 1;
    }

    return 0;
}

int session_impl_report_result(Session *s, const BoardResult *completion, uint64_t now) {
    (void)now;
    if (rtbbs(s)->reading.report.pending) {
        ListContinuation page = {completion->feedback.page_found, completion->feedback.page_next};
        report_navigation_complete(&rtbbs(s)->reading.report, page.found, page.next);
        const OperationPage *result = &completion->page;
        const int rendered =
            !completion->feedback.failed &&
            (result->kind == OPERATION_PAGE_FILE_TEXT ? session_rtbbs_vault_display(s, result)
             : result->kind == OPERATION_PAGE_BOARD_ACCESS
                 ? session_rtbbs_board_access_display(s, &result->data.board_access)
             : result->kind == OPERATION_PAGE_BOARD_HISTORY
                 ? session_rtbbs_board_history_display(s, &result->data.board_history)
                 : session_rtbbs_download_display(s, result) ||
                       session_display_activity_page(s, result));
        if (completion->feedback.download_report_error && session_rtbbs_display_available(s)) {
            static const DisplayScreen errors[] = {
                [DOWNLOAD_DENIED] = DISPLAY_GUIDE_RT_ERR_VAULT_DENIED,
                [DOWNLOAD_NOT_FOUND] = DISPLAY_GUIDE_RT_ERR_NO_FILE,
                [DOWNLOAD_BUSY] = DISPLAY_GUIDE_RT_ERR_VAULT_BUSY,
                [DOWNLOAD_STORAGE] = DISPLAY_GUIDE_RT_ERR_VAULT_STORAGE,
                [DOWNLOAD_INVALID] = DISPLAY_GUIDE_RT_ERR_VAULT_SYNTAX,
                [DOWNLOAD_TICKET] = DISPLAY_GUIDE_RT_ERR_DOWNLOAD_TICKET};
            unsigned code = (unsigned)completion->feedback.download_report_error;
            DisplayScreen screen = code < sizeof(errors) / sizeof(*errors)
                                       ? errors[code]
                                       : DISPLAY_GUIDE_RT_ERR_DOWNLOAD_REPORT;
            session_display_menu_or_notice(s, screen, NULL);
        } else if (!rendered && result->kind != OPERATION_PAGE_NONE &&
                   !completion->feedback.failed && session_rtbbs_display_available(s)) {
            session_display_unavailable(s);
        } else if (!rendered) {
            session_impl_emit(s, completion->text);
        }
        session_impl_prompt(s);
        return 1;
    }

    return 0;
}

void session_impl_load_article_draft(Session *s, const OperationResult *completion) {
    memset(&rtbbs(s)->editor.draft, 0, sizeof(rtbbs(s)->editor.draft));
    session_impl_undo_clear(s);
    rtbbs(s)->editor.draft.number = completion->draft_parent;
    strcpy(rtbbs(s)->editor.draft.title, completion->draft_title);
    strcpy(rtbbs(s)->editor.draft.body, completion->draft_body);
    rtbbs(s)->presentation.classic_area = CM_MAIN;
    rtbbs(s)->presentation.ui.next = 0;
    rtbbs(s)->presentation.ui.view = UI_HOME;
    rtbbs(s)->presentation.ui.board_title[0] = 0;
    rtbbs(s)->editor.draft_revision = completion->draft_revision;
    session_editor_activate(&rtbbs(s)->editor);
}

int session_rtbbs_relative_distance(Session *s, const char *digits, uint32_t *distance) {
    if (!*digits) {
        *distance = 1;
        return 1;
    }
    const char *tail;
    if (session_impl_number_arg(digits, distance, &tail) && !*tail && *distance) {
        return 1;
    }
    session_impl_emit(s, "ERR relative distance\r\n");
    session_impl_prompt(s);
    return 0;
}

ReaderPosition session_rtbbs_reader_position(const Session *s, const BoardRequest *scan,
                                             ReaderMove move, uint32_t distance) {
    if (scan->op == 'm') {
        return mail_navigation_move(&rtbbs_const(s)->mail_state.mail, move, scan->descending,
                                    distance);
    }
    return reader_move(move, s->core.current, scan->descending, distance);
}

void session_rtbbs_submit_scan(Session *s, BoardRequest *request) {
    if (request->op == 'm') {
        session_rtbbs_submit_display(s, request);
    } else {
        session_impl_submit(s, request);
    }
}

/* Preparation binds the current board only for a fresh request. Copy it after
 * submission so subsequent pages retain the original board and filters. */
void session_rtbbs_start_scan(Session *s, BoardRequest *request) {
    session_rtbbs_submit_scan(s, request);
    if (s->core.pending) {
        SessionReading *reading = &rtbbs(s)->reading;
        reading->scan = *request;
        reading->reader.active = 1;
    }
}

void session_rtbbs_scan_end(Session *s) {
    const int mail = rtbbs(s)->reading.scan.op == 'm';
    if (mail && session_rtbbs_display_available(s)) {
        session_display_menu_or_notice(s, DISPLAY_MAIL_SCAN_END, NULL);
        return;
    }
    session_impl_emit(s, mail ? "MAIL SCAN END\r\n" : "SCAN END\r\n");
}

static void update_reader_state(Session *s, const BoardResult *completion) {
    if (completion->board) {
        if (completion->direct) {
            rtbbs(s)->presentation.ui.board_title[0] = 0;
        }
    }
    if (completion->draft_loaded) {
        session_impl_load_article_draft(s, completion);
    }
    if (completion->draft_revision) {
        rtbbs(s)->editor.draft_revision = completion->draft_revision;
    }
    if (completion->editing) {
        session_editor_activate(&rtbbs(s)->editor);
    }
    if (rtbbs(s)->files.file_selecting) {
        if (completion->feedback.file_detail) {
            rtbbs(s)->files.file_selected = rtbbs(s)->files.file_selecting;
            rtbbs(s)->presentation.classic_input = CI_FILE_ACTION;
        }
        rtbbs(s)->files.file_selecting = 0;
    }
    if (completion->selected) {
        if (!rtbbs(s)->mail_state.mail_mode && !rtbbs(s)->files.vault_mode) {
            rtbbs(s)->presentation.classic_area = CM_BOARD;
        }
    }
    reader_complete(&rtbbs(s)->reading.reader, completion->sequence,
                    completion->selected || completion->mail_id, completion->feedback.failed);
    if (completion->sequence) {
        rtbbs(s)->reading.scan.cursor = completion->sequence_next;
    }
}

static void display_article_completion(Session *s, const BoardResult *completion,
                                       SessionResultView view) {
    const int mail_scan = completion->sequence && rtbbs(s)->reading.scan.op == 'm';
    if (completion->registration.status != REG_NONE && session_rtbbs_display_available(s) &&
        (completion->registration.status != REG_ACTIVE || completion->registration.automatic)) {
        session_display_registration(s, &completion->registration);
    } else if (completion->feedback.failed ||
               (!(mail_scan && session_rtbbs_mail_scan_display(s, view)) &&
                !session_rtbbs_catalog_display(s, &completion->page) &&
                !session_rtbbs_vault_display(s, &completion->page))) {
        session_impl_emit(s, completion->text);
    }
}

static void display_login_notices(Session *s, const BoardResult *completion) {
    if (completion->auth > 0) {
        session_rtbbs_count_notice(s, MSG_LOGIN_UNREAD, completion->unread_articles_notice,
                                   completion->unread_boards_notice);
        if (board_feature_enabled("mail")) {
            session_rtbbs_count_notice(s, MSG_MAIL_NOTICE, completion->mail_notice, 0);
        }
    }
    if (completion->auth > 0 && completion->mail_draft_notice) {
        session_rtbbs_count_notice(s, MSG_MAIL_DRAFT_NOTICE, completion->mail_draft_notice, 0);
    }
    if (completion->auth > 0 && completion->saved_draft_notice) {
        session_rtbbs_count_notice(s, MSG_DRAFT_NOTICE, completion->saved_draft_notice, 0);
    }
}

static void follow_article_selection(Session *s, const BoardResult *completion) {
    int next = rtbbs(s)->presentation.ui.next_after_seen;
    rtbbs(s)->presentation.ui.next_after_seen = 0;
    if (next && completion->feedback.seen) {
        char cmd[] = "NEW";
        session_rtbbs_command(s, cmd);
    } else if (completion->board && !completion->draft_loaded && !completion->direct) {
        if (completion->service_action == '7') {
            BoardRequest q = {0};
            q.op = 'b';
            q.action = 'C';
            q.number = completion->board;
            session_rtbbs_submit_display(s, &q);
        } else {
            char cmd[] = "LIST";
            session_rtbbs_command(s, cmd);
        }
    }
}

int session_impl_article_result(Session *s, const BoardResult *completion, SessionResultView view) {
    update_reader_state(s, completion);
    display_article_completion(s, completion, view);
    if (rtbbs(s)->files.vault_mode && completion->feedback.file_board_info &&
        completion->feedback.file_menu) {
        BoardRequest q = {0};
        session_vault_children_request(&q, vault_navigation_path(&rtbbs(s)->files.vault), 0);
        session_rtbbs_submit_display(s, &q);
        return 1;
    }
    if (rtbbs(s)->presentation.ui.enabled && s->core.active) {
        display_login_notices(s, completion);
        follow_article_selection(s, completion);
        session_impl_prompt(s);
    }

    return 0;
}

void session_impl_check_page(Session *s) {
    BoardRequest q = {0};
    session_check_page_request(&q, &rtbbs(s)->reading.check);
    session_impl_submit(s, &q);
    rtbbs(s)->reading.check.pending = s->core.pending;
}

void session_impl_profile_continue(Session *s) {
    ProfileWalkQuery plan = profile_walk_next(&rtbbs(s)->reading.profile_walk);
    BoardRequest q = {0};
    session_profile_page_request(&q, plan.field, plan.group, plan.cursor, plan.query);
    q.notes_unread = 1;
    session_impl_submit(s, &q);
}

void session_rtbbs_scan_pause(Session *s) {
    rtbbs(s)->reading.reader.active = rtbbs(s)->reading.reader.automatic = 0;
}

void session_rtbbs_board_refresh(Session *s) {
    rtbbs(s)->presentation.page[0] = 0;
    rtbbs(s)->presentation.page_offset = 0;
    rtbbs(s)->reading.reader.active = 0;
    rtbbs(s)->presentation.ui.next = 0;
    rtbbs(s)->presentation.ui.view = UI_HOME;
    rtbbs(s)->presentation.ui.board_title[0] = 0;
    report_navigation_clear(&rtbbs(s)->reading.report);
}

void session_rtbbs_access_refresh(Session *s) {
    if (report_navigation_access_refresh(&rtbbs(s)->reading.report)) {
        rtbbs(s)->presentation.page[0] = 0;
        rtbbs(s)->presentation.page_offset = 0;
    }
}

void session_rtbbs_scan_stop(Session *s) {
    reader_stop(&rtbbs(s)->reading.reader, s->core.pending);
    session_impl_page_clear(s);
    if (!s->core.pending) {
        session_rtbbs_simple_notice(s, DISPLAY_GUIDE_RT_SCAN_STOP, MSG_SCAN_STOP);
        session_impl_prompt(s);
    }
}
