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
#include "menu.h"
#include "chat.h"
#include "date_filter.h"
#include "vault_commands.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <openssl/crypto.h>

int session_impl_search_command(Session *s, char *line) {
    if (!strcmp(line, "SEARCH") || !strncmp(line, "SEARCH ", 7) || !strcmp(line, "SEARCHFROM") ||
        !strncmp(line, "SEARCHFROM ", 11)) {
        if (!s->core.board_enabled) {
            session_impl_emit(s, "ERR no board\r\n");
            return 1;
        }
        BoardRequest q = {0};
        q.op = 'f';
        const char *query = "";
        if (!strncmp(line, "SEARCHFROM", 10)) {
            const char *tail;
            if (!line[10] || !session_impl_number_arg(line + 11, &q.cursor, &tail) ||
                *tail != ' ') {
                session_impl_emit(s, "ERR search cursor\r\n");
                return 1;
            }
            query = tail + 1;
        } else if (line[6])
            query = line + 7;
        if (!*query || strlen(query) > 80 || !session_impl_safe_text(query)) {
            session_impl_emit(s, "ERR search query\r\n");
            return 1;
        }
        strcpy(q.title, query);
        session_impl_submit(s, &q);
        return 1;
    }

    return 0;
}

int session_impl_audit_request(Session *s, char *line) {
    if (!strcmp(line, "AUDIT") || !strncmp(line, "AUDIT ", 6)) {
        if (!s->core.board_enabled) {
            session_impl_emit(s, "ERR no board\r\n");
            return 1;
        }
        BoardRequest q = {0};
        q.op = 'A';
        if (line[5] && !session_impl_audit_arguments(line + 6, &q)) {
            session_impl_emit(s, "ERR audit cursor\r\n");
            return 1;
        }
        session_rtbbs_submit_display(s, &q);
        return 1;
    }

    return 0;
}

int session_impl_article_command(Session *s, char *line) {
    if (!strcmp(line, "NEXTBOARD")) {
        if (!s->core.board_enabled) {
            session_impl_emit(s, "ERR no board\r\n");
            return 1;
        }
        if (!s->core.user) {
            session_impl_emit(s, "ERR login required\r\n");
            return 1;
        }
        BoardRequest q = {0};
        q.op = 'J';
        session_impl_submit(s, &q);
    } else if (!strcmp(line, "BOARDS") || !strncmp(line, "BOARDS ", 7) ||
               !strncmp(line, "BOARD ", 6)) {
        if (!s->core.board_enabled) {
            session_impl_emit(s, "ERR no board\r\n");
            return 1;
        }
        BoardRequest q = {0};
        q.op = !strncmp(line, "BOARDS", 6) ? 'b' : 'j';
        q.number = 1;
        const char *arg = q.op == 'b' ? (line[6] ? line + 7 : NULL) : line + 6;
        if (arg) {
            const char *tail;
            if (!session_impl_number_arg(arg, &q.number, &tail) || *tail) {
                session_impl_emit(s, "ERR board number\r\n");
                return 1;
            }
        }
        if (q.op == 'b' && rtbbs(s)->presentation.ui.enabled && !s->connection.legacy_connector &&
            !*s->connection.connector_token)
            q.action = 'T';
        if (q.op == 'b')
            session_rtbbs_submit_display(s, &q);
        else
            session_impl_submit(s, &q);
    } else if (!strcmp(line, "SEEN") || !strncmp(line, "SEEN ", 5) || !strcmp(line, "UNSEEN") ||
               !strncmp(line, "UNSEEN ", 7) || !strcmp(line, "UNREAD") ||
               !strncmp(line, "UNREAD ", 7) || !strcmp(line, "NEW") || !strncmp(line, "NEW ", 4)) {
        if (!s->core.user) {
            session_impl_emit(s, "ERR login required\r\n");
            return 1;
        }
        BoardRequest q = {0};
        const char *arg = NULL;
        if (!strncmp(line, "UNREAD", 6)) {
            q.op = 'v';
            if (line[6])
                arg = line + 7;
        } else if (!strncmp(line, "NEW", 3)) {
            q.op = 'n';
            if (line[3])
                arg = line + 4;
        } else if (!strncmp(line, "UNSEEN", 6)) {
            q.op = 'u';
            q.number = s->core.current;
            if (line[6])
                arg = line + 7;
        } else {
            q.op = 's';
            q.number = s->core.current;
            if (line[4])
                arg = line + 5;
        }
        if (arg) {
            const char *tail;
            if (q.op == 'v' && arg[0] == '0' && (!arg[1] || arg[1] == ' ')) {
                q.number = 0;
                tail = arg + 1;
            } else if (!session_impl_number_arg(arg, &q.number, &tail)) {
                session_impl_emit(s, "ERR article number\r\n");
                return 1;
            }
            if (*tail && (q.op != 'v' || *tail != ' ' ||
                          !session_impl_number_arg(tail + 1, &q.cursor, &tail) || *tail)) {
                session_impl_emit(s, "ERR article number\r\n");
                return 1;
            }
        }
        session_impl_submit(s, &q);
    } else if (!strcmp(line, "HELP") || !strncmp(line, "HELP ", 5)) {
        session_impl_show_help(s, line[4] ? line + 5 : "");
    } else if (!strcmp(line, "PARENT") || !strcmp(line, "CHILD") || !strcmp(line, "NEXT") ||
               !strcmp(line, "PREV") || !strcmp(line, "NOTES") || !strncmp(line, "NOTES ", 6) ||
               !strcmp(line, "TREE") || !strncmp(line, "TREE ", 5)) {
        if (!s->core.board_enabled) {
            session_impl_emit(s, "ERR no board\r\n");
            return 1;
        }
        BoardRequest q = {0};
        q.number = s->core.current;
        if (!strncmp(line, "NOTES", 5)) {
            q.op = 'O';
            q.number = 1;
            const char *arg = line[5] ? line + 6 : NULL;
            if (arg && (!strcmp(arg, "UNREAD") || !strncmp(arg, "UNREAD ", 7))) {
                if (!s->core.user) {
                    session_impl_emit(s, "ERR login required\r\n");
                    return 1;
                }
                q.notes_unread = 1;
                arg = arg[6] ? arg + 7 : NULL;
            }
            if (arg) {
                const char *tail;
                if (!session_impl_number_arg(arg, &q.number, &tail) || *tail) {
                    session_impl_emit(s, "ERR article number\r\n");
                    return 1;
                }
            }
        } else if (!strncmp(line, "TREE", 4)) {
            q.op = 'T';
            if (line[4]) {
                const char *tail;
                if (!session_impl_number_arg(line + 5, &q.number, &tail)) {
                    session_impl_emit(s, "ERR tree syntax\r\n");
                    return 1;
                }
                if (*tail && (*tail != ' ' ||
                              !session_impl_number_arg(tail + 1, &q.cursor, &tail) || *tail)) {
                    session_impl_emit(s, "ERR tree syntax\r\n");
                    return 1;
                }
            }
        } else {
            q.op = !strcmp(line, "PARENT")  ? 'U'
                   : !strcmp(line, "CHILD") ? 'C'
                   : !strcmp(line, "NEXT")  ? 'N'
                                            : 'B';
            if (rtbbs(s)->presentation.ui.enabled && !s->connection.legacy_connector &&
                !*s->connection.connector_token)
                q.scope = q.op == 'N' || q.op == 'B';
        }
        if (q.op == 'T')
            session_rtbbs_submit_display(s, &q);
        else
            session_impl_submit(s, &q);
    } else if (!strncmp(line, "POST ", 5) || !strncmp(line, "REPLY ", 6) ||
               !strncmp(line, "RESPOND ", 8)) {
        if (!s->core.board_enabled) {
            session_impl_emit(s, "ERR no board\r\n");
            return 1;
        }
        memset(&rtbbs(s)->editor.draft, 0, sizeof(rtbbs(s)->editor.draft));
        rtbbs(s)->editor.draft_revision = 0;
        session_impl_undo_clear(s);
        const char *title = line + 5;
        if (!strncmp(line, "RESPOND ", 8)) {
            if (!s->core.current) {
                session_impl_emit(s, "ERR no current article\r\n");
                return 1;
            }
            rtbbs(s)->editor.draft.number = s->core.current;
            title = line + 8;
        }
        if (!strncmp(line, "REPLY ", 6)) {
            if (!session_impl_number_arg(line + 6, &rtbbs(s)->editor.draft.number, &title) ||
                *title != ' ') {
                session_impl_emit(s, "ERR reply syntax\r\n");
                return 1;
            }
            title++;
        }
        if (!*title || strlen(title) > BOARD_TITLE || !session_impl_safe_text(title)) {
            session_impl_emit(s, "ERR title 1..80 bytes, no controls\r\n");
            return 1;
        }
        strcpy(rtbbs(s)->editor.draft.title, title);
        rtbbs(s)->editor.draft.op = 'e';
        session_impl_submit(s, &rtbbs(s)->editor.draft);
    } else if (!strcmp(line, "LIST") || !strncmp(line, "LIST ", 5) || !strncmp(line, "READ ", 5)) {
        if (!s->core.board_enabled) {
            session_impl_emit(s, "ERR no board\r\n");
            return 1;
        }
        BoardRequest q = {0};
        q.op = line[0] == 'L' ? 'L' : 'R';
        q.number = 1;
        if (strcmp(line, "LIST")) {
            const char *tail;
            if (!session_impl_number_arg(line + 5, &q.number, &tail) || *tail) {
                session_impl_emit(s, "ERR article number\r\n");
                return 1;
            }
        }
        session_impl_submit(s, &q);
    } else
        return 0;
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
        if (session_rtbbs_display_available(s))
            session_display_menu_or_notice(s,
                                           rtbbs(s)->reading.check.automatic
                                               ? DISPLAY_RT_CHECK_AUTOMATIC
                                               : DISPLAY_RT_CHECK_MANUAL,
                                           NULL);
        else
            session_impl_queue_text(
                s, rtbbs(s)->reading.check.automatic ? "CHECK NEXT / CHECK CANCEL (AUTO)\r\n"
                   : rtbbs(s)->presentation.ui.language == LANGUAGE_JA
                       ? "CHECK NEXT: 続き / CHECK DONE: 確認日時を保存 / CHECK CANCEL: 中断\r\n"
                       : "CHECK NEXT / CHECK DONE / CHECK CANCEL\r\n");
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
        } else
            session_impl_prompt(s);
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
                   !completion->feedback.failed && session_rtbbs_display_available(s))
            session_display_unavailable(s);
        else if (!rendered)
            session_impl_emit(s, completion->text);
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
    rtbbs(s)->editor.editing = 1;
    rtbbs(s)->editor.editor_input = 0;
    rtbbs(s)->editor.editor_at = 1;
}

void session_rtbbs_submit_scan(Session *s, BoardRequest *request) {
    if (request->op == 'm')
        session_rtbbs_submit_display(s, request);
    else
        session_impl_submit(s, request);
}

void session_rtbbs_scan_end(Session *s) {
    const int mail = rtbbs(s)->reading.scan.op == 'm';
    if (mail && session_rtbbs_display_available(s)) {
        session_display_menu_or_notice(s, DISPLAY_MAIL_SCAN_END, NULL);
        return;
    }
    session_impl_emit(s, mail ? "MAIL SCAN END\r\n" : "SCAN END\r\n");
}

int session_impl_article_result(Session *s, const BoardResult *completion, SessionResultView view) {
    if (completion->board) {
        if (completion->direct)
            rtbbs(s)->presentation.ui.board_title[0] = 0;
    }
    if (completion->draft_loaded)
        session_impl_load_article_draft(s, completion);
    if (completion->draft_revision)
        rtbbs(s)->editor.draft_revision = completion->draft_revision;
    if (completion->editing) {
        rtbbs(s)->editor.editing = 1;
        rtbbs(s)->editor.editor_input = 0;
        rtbbs(s)->editor.editor_at = 1;
    }
    if (rtbbs(s)->files.file_selecting) {
        if (completion->feedback.file_detail) {
            rtbbs(s)->files.file_selected = rtbbs(s)->files.file_selecting;
            rtbbs(s)->presentation.classic_input = CI_FILE_ACTION;
        }
        rtbbs(s)->files.file_selecting = 0;
    }
    if (completion->selected) {
        if (!rtbbs(s)->mail_state.mail_mode && !rtbbs(s)->files.vault_mode)
            rtbbs(s)->presentation.classic_area = CM_BOARD;
    }
    reader_complete(&rtbbs(s)->reading.reader, completion->sequence,
                    completion->selected || completion->mail_id, completion->feedback.failed);
    if (completion->sequence)
        rtbbs(s)->reading.scan.cursor = completion->sequence_next;
    const int mail_scan = completion->sequence && rtbbs(s)->reading.scan.op == 'm';
    if (completion->registration.status != REG_NONE && session_rtbbs_display_available(s) &&
        (completion->registration.status != REG_ACTIVE || completion->registration.automatic))
        session_display_registration(s, &completion->registration);
    else if (completion->feedback.failed ||
             (!(mail_scan && session_rtbbs_mail_scan_display(s, view)) &&
              !session_rtbbs_catalog_display(s, &completion->page) &&
              !session_rtbbs_vault_display(s, &completion->page)))
        session_impl_emit(s, completion->text);
    if (rtbbs(s)->files.vault_mode && completion->feedback.file_board_info &&
        completion->feedback.file_menu) {
        BoardRequest q = {0};
        q.op = 'Y';
        q.action = VAULT_CMD_CHILDREN;
        strcpy(q.body, vault_navigation_path(&rtbbs(s)->files.vault));
        session_rtbbs_submit_display(s, &q);
        return 1;
    }
    if (rtbbs(s)->presentation.ui.enabled && s->core.active) {
        if (completion->auth > 0) {
            session_rtbbs_count_notice(s, MSG_LOGIN_UNREAD, completion->unread_articles_notice,
                                       completion->unread_boards_notice);
            if (board_feature_enabled("mail"))
                session_rtbbs_count_notice(s, MSG_MAIL_NOTICE, completion->mail_notice, 0);
        }
        if (completion->auth > 0 && completion->mail_draft_notice)
            session_rtbbs_count_notice(s, MSG_MAIL_DRAFT_NOTICE, completion->mail_draft_notice, 0);
        if (completion->auth > 0 && completion->saved_draft_notice)
            session_rtbbs_count_notice(s, MSG_DRAFT_NOTICE, completion->saved_draft_notice, 0);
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
        session_impl_prompt(s);
    }

    return 0;
}

void session_impl_check_page(Session *s) {
    BoardRequest q = {0};
    q.since = rtbbs(s)->reading.check.since;
    q.until = rtbbs(s)->reading.check.until;
    q.cursor = rtbbs(s)->reading.check.cursor;
    if (rtbbs(s)->reading.check.active == 1) {
        q.op = 'Z';
        q.action = 11;
        q.scope = rtbbs(s)->reading.check.scope;
        strcpy(q.title, "CHECK");
    } else if (rtbbs(s)->reading.check.active == 2) {
        q.op = 'm';
        q.action = 'L';
        q.number = 5;
        strcpy(q.title, "CHECK");
    } else {
        q.op = 'Y';
        q.action = VAULT_CMD_NEWS;
        q.number = rtbbs(s)->reading.check.cursor;
        snprintf(q.body, sizeof(q.body), "%s%s@%llu:%llu",
                 *rtbbs(s)->reading.check.key ? rtbbs(s)->reading.check.key : "",
                 *rtbbs(s)->reading.check.key ? "|" : "", (unsigned long long)q.since,
                 (unsigned long long)q.until);
    }
    session_impl_submit(s, &q);
    rtbbs(s)->reading.check.pending = s->core.pending;
}

void session_impl_profile_continue(Session *s) {
    ProfileWalkQuery plan = profile_walk_next(&rtbbs(s)->reading.profile_walk);
    BoardRequest q = {0};
    q.op = 'Z';
    q.action = 10;
    q.notes_unread = 1;
    q.scope = plan.field;
    q.number = plan.group;
    q.cursor = plan.cursor;
    strcpy(q.title, plan.query);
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
