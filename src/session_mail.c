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
#include "content_limits.h"
#include "menu.h"
#include "chat.h"
#include "date_filter.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <openssl/crypto.h>

static void mail_list_request(const Session *s, BoardRequest *q);

void session_rtbbs_mail_prompt(Session *s) {
    DisplayScreen screen = DISPLAY_MAIL_PROMPT;
    MessageId message = MSG_MAIL_PROMPT;
    const DisplayListRow row = {.id = rtbbs(s)->mail_state.mail.delete_id};
    const int input = rtbbs(s)->mail_state.mail_input;
    if (input) {
        screen = input == 1 ? DISPLAY_RTBBS_MAIL_TO : DISPLAY_RTBBS_MAIL_SUBJECT;
        message = input == 1 ? MSG_MAIL_TO_PROMPT : MSG_MAIL_TITLE_PROMPT;
    } else if (row.id) {
        screen = DISPLAY_RTBBS_MAIL_DELETE;
        message = MSG_MAIL_CONFIRM;
    }
    if (!session_rtbbs_display_available(s) ||
        !session_display_emit_menu(s, screen, &(DisplayMenuView){.row = &row})) {
        session_impl_queue_text(s, ui_text(&rtbbs(s)->presentation.ui, message));
    }
}

static int render_mail_notice(Session *s, const BoardResult *r, SessionResultView result) {
    if (!session_rtbbs_display_available(s)) {
        return 0;
    }
    DisplayScreen screen;
    DisplayListRow row = {.id = r->mail_id};
    if (r->mail_outcome == MAIL_CORE_STORAGE) {
        screen = DISPLAY_RTBBS_MAIL_STORAGE;
    } else if (r->mail_outcome == MAIL_CORE_UNAVAILABLE) {
        screen = DISPLAY_RTBBS_MAIL_UNAVAILABLE;
    } else {
        if (result.status != SESSION_RESULT_OK) {
            return 0;
        }
        switch (r->mail_action) {
        case 'B':
        case 'Q':
            screen = DISPLAY_RTBBS_MAIL_COMPOSE;
            break;
        case 'S':
            screen = DISPLAY_RTBBS_MAIL_SENT;
            break;
        case 'D':
        case 'K':
            screen = DISPLAY_RTBBS_MAIL_DELETED;
            row.id = r->mail_deleted;
            break;
        case 'W':
            screen = DISPLAY_RTBBS_MAIL_DRAFT_SAVED;
            break;
        case 'C':
            screen = DISPLAY_RTBBS_MAIL_DRAFT_DELETED;
            break;
        case 'U':
            screen = DISPLAY_RTBBS_MAIL_NOTIFY;
            break;
        case 'A':
            screen = r->mail_detached ? DISPLAY_RTBBS_MAIL_DETACHED : DISPLAY_RTBBS_MAIL_ATTACHED;
            row.id = r->mail_attachment;
            break;
        case 'X':
            screen = DISPLAY_RTBBS_MAIL_ATTACHMENT_DROPPED;
            row.id = r->mail_attachment;
            break;
        default:
            return 0;
        }
    }
    return session_display_emit_menu(
        s, screen, &(DisplayMenuView){.row = &row, .mail_notify = !r->mail_notify_deny});
}

void session_impl_load_mail_draft(Session *s, const OperationResult *completion) {
    memset(&rtbbs(s)->editor.draft, 0, sizeof(rtbbs(s)->editor.draft));
    rtbbs(s)->editor.draft.op = 'm';
    rtbbs(s)->editor.draft.action = 'S';
    rtbbs(s)->editor.draft.number = completion->mail_to;
    rtbbs(s)->editor.draft.cursor = completion->mail_parent;
    rtbbs(s)->editor.draft.mail_attachments = completion->mail_attachments;
    strcpy(rtbbs(s)->editor.draft.title, completion->draft_title);
    strcpy(rtbbs(s)->editor.draft.body, completion->draft_body);
    rtbbs(s)->mail_state.mail_revision = completion->mail_revision;
    rtbbs(s)->editor.editing = 1;
    rtbbs(s)->editor.editor_input = 0;
    rtbbs(s)->editor.editor_at = 1;
    session_impl_undo_clear(s);
}

static int render_mail_message(Session *s, SessionResultView result, int paginate) {
    const OperationContent *item = result.content;
    if (!item || item->kind != 2 || !result.attachments || !result.body ||
        item->size > CONTENT_BODY || item->file_count > MAIL_ATTACH_MAX ||
        item->file_count != result.attachments->count) {
        return 0;
    }
    char header[DISPLAY_OUTPUT_MAX], footer[DISPLAY_OUTPUT_MAX];
    size_t used = 0;
    for (unsigned i = 0; i < item->file_count; i++) {
        const MailFileInfo *file = &item->files[i];
        const DisplayListRow row = {.id = file->id, .size = file->size, .title = file->name};
        if (!session_display_render_menu(s, DISPLAY_MAIL_MESSAGE_ATTACHMENT,
                                         &(DisplayMenuView){.row = &row}, !paginate, header + used,
                                         sizeof(header) - used)) {
            return 0;
        }
        used += strlen(header + used);
    }
    const DisplayListRow row = {.id = item->id,
                                .title = item->title,
                                .author = item->author,
                                .recipient = item->recipient_name,
                                .parent = item->parent,
                                .unread = !item->state};
    if (!session_display_render_menu(s, DISPLAY_MAIL_MESSAGE_HEADING,
                                     &(DisplayMenuView){.row = &row}, !paginate, header + used,
                                     sizeof(header) - used)) {
        return 0;
    }
    if (!session_display_render_menu(s, DISPLAY_MAIL_MESSAGE_END, NULL, !paginate, footer,
                                     sizeof(footer))) {
        return 0;
    }
    if (paginate) {
        char *page = rtbbs(s)->presentation.page;
        used += strlen(header + used);
        size_t tail = strlen(footer);
        if (used + item->size + tail >= sizeof(rtbbs(s)->presentation.page)) {
            return 0;
        }
        memcpy(page, header, used);
        memcpy(page + used, result.body, item->size);
        memcpy(page + used + item->size, footer, tail + 1);
        rtbbs(s)->presentation.page_offset = 0;
        session_impl_page_next(s);
    } else {
        session_impl_queue_text(s, header);
        session_impl_queue_text(s, result.body);
        session_impl_queue_text(s, footer);
    }
    return 1;
}

int session_rtbbs_mail_scan_display(Session *s, SessionResultView result) {
    if (!session_rtbbs_display_available(s) || result.status != SESSION_RESULT_OK) {
        return 0;
    }
    if (result.content) {
        return render_mail_message(s, result, 0);
    }
    session_rtbbs_scan_end(s);
    return 1;
}

static int render_mail_draft(Session *s, const OperationMailDraft *page) {
    if (page->draft.attachments.count > MAIL_ATTACH_MAX) {
        return 0;
    }
    char text[DISPLAY_OUTPUT_MAX];
    size_t used = 0;
    for (unsigned i = 0; i < page->draft.attachments.count; i++) {
        const MailFileInfo *file = &page->files[i];
        const DisplayListRow row = {.id = file->id, .size = file->size, .title = file->name};
        const DisplayScreen screen =
            file->id ? DISPLAY_RTBBS_MAIL_DRAFT_ATTACHMENT : DISPLAY_RTBBS_MAIL_ATTACHMENT_MISSING;
        if (!session_display_render_menu(s, screen, &(DisplayMenuView){.row = &row}, 1, text + used,
                                         sizeof(text) - used)) {
            return 0;
        }
        used += strlen(text + used);
    }
    const DisplayListRow row = {.id = page->draft.revision,
                                .parent = page->draft.parent,
                                .recipient = page->draft.recipient,
                                .title = page->draft.title};
    if (!session_display_render_menu(s, DISPLAY_RTBBS_MAIL_DRAFT_DETAIL,
                                     &(DisplayMenuView){.row = &row}, 1, text + used,
                                     sizeof(text) - used)) {
        return 0;
    }
    session_impl_queue_text(s, text);
    return 1;
}

static int render_mail(Session *s, SessionResultView result, int paginate) {
    if (!session_rtbbs_display_available(s) || result.status != SESSION_RESULT_OK) {
        return 0;
    }
    const OperationPage *page = result.page;
    if (!page) {
        return render_mail_message(s, result, paginate);
    }
    char text[DISPLAY_OUTPUT_MAX];
    int rendered;
    if (page->kind == OPERATION_PAGE_MAIL) {
        const MailPage *data = &page->data.mail;
        const MailListing plan = mail_navigation_listing(&rtbbs(s)->mail_state.mail);
        const DisplayListView view = {.query = plan.query,
                                      .search = plan.filter == MAIL_LIST_SEARCH,
                                      .unread_count = data->unread,
                                      .mail_sent = plan.filter == MAIL_LIST_SENT,
                                      .next = data->next,
                                      .show_footer = 1};
        DisplayListRow rows[DISPLAY_LIST_MAX];
        session_display_mail_rows(data, rows);
        rendered = session_display_render_list(s, DISPLAY_MAIL_ROWS, view, rows, data->count,
                                               !paginate, text, sizeof(text));
    } else if (page->kind == OPERATION_PAGE_MAIL_FILES) {
        const MailFilePage *data = &page->data.mail_files;
        const DisplayListView view = {.next = data->next, .show_footer = 1};
        DisplayListRow rows[DISPLAY_LIST_MAX];
        session_display_attachment_rows(data, rows);
        rendered = session_display_render_list(s, DISPLAY_ATTACHMENT_ROWS, view, rows, data->count,
                                               !paginate, text, sizeof(text));
    } else if (page->kind == OPERATION_PAGE_MAIL_DRAFT) {
        return render_mail_draft(s, &page->data.mail_draft);
    } else {
        return 0;
    }
    if (rendered) {
        session_rtbbs_queue_display(s, text, paginate);
    }
    return rendered;
}

int session_impl_mail_result(Session *s, const BoardResult *completion, SessionResultView result) {
    if (rtbbs(s)->mail_state.mail_pending) {
        rtbbs(s)->mail_state.mail_pending = 0;
        MailDraftEffect effect =
            mail_draft_effect(session_impl_mail_event(completion->mail_action), completion->mail_to,
                              completion->mail_id, completion->mail_revision);
        if (effect == MAIL_DRAFT_ATTACH)
            rtbbs(s)->editor.draft.mail_attachments = completion->mail_attachments;
        if (effect == MAIL_DRAFT_OPEN)
            session_impl_load_mail_draft(s, completion);
        if (effect == MAIL_DRAFT_SAVED) {
            OPENSSL_cleanse(&rtbbs(s)->editor.draft, sizeof(rtbbs(s)->editor.draft));
            rtbbs(s)->editor.editing = 0;
            rtbbs(s)->editor.editor_upload = rtbbs(s)->editor.editor_confirm =
                rtbbs(s)->editor.editor_upload_question = 0;
            rtbbs(s)->mail_state.mail_revision = 0;
            session_impl_undo_clear(s);
        }
        if (effect == MAIL_DRAFT_SENT || effect == MAIL_DRAFT_RETRY) {
            if (effect == MAIL_DRAFT_SENT) {
                OPENSSL_cleanse(&rtbbs(s)->editor.draft, sizeof(rtbbs(s)->editor.draft));
                rtbbs(s)->editor.editing = 0;
                rtbbs(s)->editor.editor_upload = rtbbs(s)->editor.editor_confirm =
                    rtbbs(s)->editor.editor_upload_question = 0;
            } else {
                rtbbs(s)->editor.editing = 1;
                rtbbs(s)->editor.editor_input = 0;
                rtbbs(s)->editor.editor_at = 1;
            }
        }

        mail_navigation_page(&rtbbs(s)->mail_state.mail,
                             session_impl_mail_event(completion->mail_action),
                             completion->mail_next);
        int paginate = rtbbs(s)->presentation.ui.enabled && rtbbs(s)->presentation.pager_enabled &&
                       completion->mail_action && strchr("ILRNT", completion->mail_action) != NULL;
        if (!render_mail(s, result, paginate) && !render_mail_notice(s, completion, result)) {
            if (!completion->mail_action)
                session_impl_emit(s, completion->text);
            else
                session_rtbbs_queue_display(s, completion->text, paginate);
        }
        session_impl_prompt(s);
        return 1;
    }

    return 0;
}

MailSessionEvent session_impl_mail_event(int action) {
    switch (action) {
    case 'L':
        return MAIL_EVENT_LIST;
    case 'I':
        return MAIL_EVENT_FILES;
    case 'B':
        return MAIL_EVENT_BEGIN;
    case 'Q':
        return MAIL_EVENT_REPLY;
    case 'O':
        return MAIL_EVENT_RESUME;
    case 'W':
        return MAIL_EVENT_SAVE;
    case 'S':
        return MAIL_EVENT_SEND;
    case 'A':
        return MAIL_EVENT_ATTACH;
    case 'R':
    case 'N':
    case 'T':
    case 'f':
        return MAIL_EVENT_READ;
    default:
        return MAIL_EVENT_OTHER;
    }
}

static void mail_list_request(const Session *s, BoardRequest *q) {
    MailListing plan = mail_navigation_listing(&rtbbs_const(s)->mail_state.mail);
    q->action = 'L';
    q->cursor = plan.cursor;
    q->number = (uint32_t)plan.filter;
    strcpy(q->title, plan.query);
}

void session_impl_mail_submit(Session *s, BoardRequest *q) {
    q->op = 'm';
    q->scope = rtbbs(s)->presentation.ui.enabled ? (int)rtbbs(s)->presentation.ui.language + 1 : 0;
    if (q->action && strchr("ILRNTFO", q->action))
        session_rtbbs_submit_display(s, q);
    else
        session_impl_submit(s, q);
    rtbbs(s)->mail_state.mail_pending = s->core.pending;
}

int session_impl_mail_command(Session *s, char *line) {
    int explicit_mail = !strcmp(line, "MAIL") || !strncmp(line, "MAIL ", 5);
    if (!rtbbs(s)->mail_state.mail_mode && !explicit_mail)
        return 0;
    if (!s->core.user) {
        session_impl_emit(s, "ERR login required\r\n");
        return 1;
    }
    if (explicit_mail) {
        rtbbs(s)->mail_state.mail_mode = 1;
        line = line[4] ? line + 5 : "L";
    }
    if (!rtbbs(s)->mail_state.mail_input &&
        (!strcmp(line, "G") || !strcmp(line, "GET") || !strncmp(line, "GET ", 4))) {
        BoardRequest q = {0};
        q.op = '}';
        q.action = 'M';
        q.number = rtbbs(s)->mail_state.mail.current;
        const char *tail;
        if (!strncmp(line, "GET ", 4) &&
            (!session_impl_number_arg(line + 4, &q.number, &tail) || *tail)) {
            session_impl_emit(s, "ERR command\r\n");
            return 1;
        }
        session_impl_submit(s, &q);
        return 1;
    }
    if (!rtbbs(s)->mail_state.mail_input &&
        (!strcmp(line, "F") || !strcmp(line, "SCAN") || !strcmp(line, "SCAN ASC") ||
         !strcmp(line, "SCAN DESC"))) {
        BoardRequest q = {0};
        q.op = 'm';
        q.action = 'f';
        ReaderPosition start = mail_navigation_start(!strcmp(line, "SCAN DESC"));
        q.descending = start.descending;
        q.cursor = start.cursor;
        q.scope =
            rtbbs(s)->presentation.ui.enabled ? (int)rtbbs(s)->presentation.ui.language + 1 : 0;
        session_rtbbs_submit_scan(s, &q);
        if (s->core.pending) {
            rtbbs(s)->reading.scan = q;
            rtbbs(s)->reading.reader.active = 1;
        }
        return 1;
    }
    if (rtbbs(s)->mail_state.mail.delete_id) {
        uint32_t id = mail_navigation_confirmed(&rtbbs(s)->mail_state.mail,
                                                !strcmp(line, "Y") || !strcmp(line, "y"));
        if (id) {
            BoardRequest q = {0};
            q.action = 'D';
            q.number = id;
            session_impl_mail_submit(s, &q);
        } else
            session_impl_emit(s, "CANCELLED\r\n");
        return 1;
    }
    if (rtbbs(s)->mail_state.mail_input) {
        if (!strcmp(line, "/CANCEL") || !strcmp(line, "0")) {
            rtbbs(s)->mail_state.mail_input = 0;
            memset(&rtbbs(s)->editor.draft, 0, sizeof(rtbbs(s)->editor.draft));
            session_impl_emit(s, "CANCELLED\r\n");
            return 1;
        }
        if (rtbbs(s)->mail_state.mail_input == 1) {
            if (!*line || strlen(line) > 32 || !session_impl_safe_text(line)) {
                session_impl_emit(s, "ERR command\r\n");
                return 1;
            }
            snprintf(rtbbs(s)->editor.draft.username, sizeof(rtbbs(s)->editor.draft.username), "%s",
                     line);
            rtbbs(s)->mail_state.mail_input = 2;
            return 1;
        }
        if (!*line || strlen(line) > 80 || !session_impl_safe_text(line)) {
            session_impl_emit(s, "ERR title 1..80 bytes, no controls\r\n");
            return 1;
        }
        snprintf(rtbbs(s)->editor.draft.title, sizeof(rtbbs(s)->editor.draft.title), "%s", line);
        rtbbs(s)->mail_state.mail_input = 0;
        rtbbs(s)->editor.draft.action = 'B';
        session_impl_mail_submit(s, &rtbbs(s)->editor.draft);
        return 1;
    }
    if (!strcmp(line, "0") || !strcmp(line, "EXIT") || !strcmp(line, "/LEAVE")) {
        rtbbs(s)->mail_state.mail_mode = 0;
        rtbbs(s)->presentation.ui.view = UI_HOME;
        if (session_rtbbs_display_available(s))
            session_display_menu_or_notice(s, DISPLAY_RTBBS_MAIL_CLOSED, NULL);
        else
            session_impl_queue_text(s, rtbbs(s)->presentation.ui.enabled
                                           ? ui_text(&rtbbs(s)->presentation.ui, MSG_MAIL_CLOSED)
                                           : "MAIL CLOSED\r\n");
        return 1;
    }
    if (!strcmp(line, "H") || !strcmp(line, "?") || !strcmp(line, "HELP")) {
        session_impl_show_help(s, "MAIL");
        return 1;
    }
    BoardRequest q = {0};
    const char *tail = NULL;
    uint32_t id = 0;
    if (!board_feature_enabled("mail")) {
        rtbbs(s)->mail_state.mail_mode = 0;
        session_impl_emit(s, "ERR feature disabled\r\n");
        return 1;
    }
    if (!strcmp(line, "NOTIFY") || !strcmp(line, "NOTIFY ON") || !strcmp(line, "NOTIFY OFF")) {
        q.action = 'U';
        q.number = !strcmp(line, "NOTIFY ON") ? 1 : !strcmp(line, "NOTIFY OFF") ? 2 : 0;
    } else if (!strncmp(line, "NEWS ", 5) || !strncmp(line, "NEWSFROM ", 9)) {
        const char *date = line + 5;
        uint64_t stamp;
        if (!strncmp(line, "NEWSFROM ", 9)) {
            if (!session_impl_number_arg(line + 9, &q.cursor, &tail) || *tail != ' ' ||
                q.cursor > CONTENT_ID_MAX)
                goto invalid;
            date = tail + 1;
        }
        if (!date_filter(date, &stamp))
            goto invalid;
        if (!mail_navigation_filter(&rtbbs(s)->mail_state.mail, MAIL_LIST_NEWS, date, q.cursor))
            goto invalid;
        mail_list_request(s, &q);
    } else if (!strncmp(line, "SEARCH ", 7) || !strncmp(line, "SEARCHFROM ", 11)) {
        const char *query = line + 7;
        if (!strncmp(line, "SEARCHFROM ", 11)) {
            if (!session_impl_number_arg(line + 11, &q.cursor, &tail) || *tail != ' ' ||
                q.cursor > CONTENT_ID_MAX)
                goto invalid;
            query = tail + 1;
        }
        if (!mail_navigation_filter(&rtbbs(s)->mail_state.mail, MAIL_LIST_SEARCH, query, q.cursor))
            goto invalid;
        mail_list_request(s, &q);
    } else if (!strcmp(line, "FILES") || !strncmp(line, "FILES ", 6)) {
        q.action = 'I';
        if (line[5] && (!session_impl_number_arg(line + 6, &q.cursor, &tail) || *tail))
            goto invalid;
    } else if (!strncmp(line, "DROP ", 5)) {
        q.action = 'X';
        if (!session_impl_number_arg(line + 5, &q.number, &tail) || strcmp(tail, " CONFIRM"))
            goto invalid;
    } else if (!strcmp(line, "DRAFT"))
        q.action = 'F';
    else if (!strcmp(line, "RESUME"))
        q.action = 'O';
    else if (!strncmp(line, "DRAFT DELETE ", 13)) {
        q.action = 'C';
        if (!session_impl_audit_number(line + 13, &q.mail_revision))
            goto invalid;
    } else if (!strcmp(line, "L") || !strcmp(line, "LIST") || !strcmp(line, "SENT") ||
               !strcmp(line, "INBOX") || !strcmp(line, "UNREAD") || !strcmp(line, "+")) {
        if (strcmp(line, "+"))
            mail_navigation_filter(&rtbbs(s)->mail_state.mail,
                                   !strcmp(line, "SENT")     ? MAIL_LIST_SENT
                                   : !strcmp(line, "UNREAD") ? MAIL_LIST_UNREAD
                                   : !strcmp(line, "INBOX")  ? MAIL_LIST_INBOX
                                                             : MAIL_LIST_ALL,
                                   NULL, 0);
        mail_list_request(s, &q);
    } else if (!strcmp(line, "N") || !strcmp(line, "NEXT"))
        q.action = 'N';
    else if (!strcmp(line, "T") || !strcmp(line, "LATEST"))
        q.action = 'T';
    else if (!strcmp(line, "E") || !strcmp(line, "SEND")) {
        memset(&rtbbs(s)->editor.draft, 0, sizeof(rtbbs(s)->editor.draft));
        rtbbs(s)->mail_state.mail_input = 1;
        return 1;
    } else if (!strncmp(line, "SEND ", 5) || !strncmp(line, "E ", 2)) {
        const char *arg = line + (*line == 'E' ? 2 : 5), *space = strchr(arg, ' ');
        size_t n = space ? (size_t)(space - arg) : strlen(arg);
        if (!n || n > 32)
            goto invalid;
        memcpy(q.username, arg, n);
        q.username[n] = 0;
        q.action = 'B';
        if (!space || !space[1]) {
            rtbbs(s)->editor.draft = q;
            rtbbs(s)->mail_state.mail_input = 2;
            return 1;
        }
        if (strlen(space + 1) > 80 || !session_impl_safe_text(space + 1))
            goto invalid;
        strcpy(q.title, space + 1);
    } else {
        const char *arg = line;
        if (!strncmp(line, "READ ", 5)) {
            q.action = 'R';
            arg = line + 5;
        } else if (!strncmp(line, "REPLY ", 6)) {
            q.action = 'Q';
            arg = line + 6;
        } else if (!strncmp(line, "R ", 2)) {
            q.action = 'Q';
            arg = line + 2;
        } else if (!strncmp(line, "DELETE ", 7)) {
            q.action = 'D';
            arg = line + 7;
        } else if (!strncmp(line, "K ", 2)) {
            q.action = 'D';
            arg = line + 2;
        } else if (!strcmp(line, "R") || !strcmp(line, "K")) {
            q.action = *line == 'R' ? 'Q' : 'D';
            id = rtbbs(s)->mail_state.mail.current;
            tail = "";
        } else if (*line >= '0' && *line <= '9')
            q.action = 'R';
        else
            return 0;
        if (!id && !session_impl_number_arg(arg, &id, &tail))
            goto invalid;
        if (!id)
            goto invalid;
        q.number = id;
        if (q.action == 'Q' && *tail == ' ' && strlen(tail + 1) <= 80 &&
            session_impl_safe_text(tail + 1))
            strcpy(q.title, tail + 1);
        else if (*tail)
            goto invalid;
        if (q.action == 'D') {
            mail_navigation_confirm(&rtbbs(s)->mail_state.mail, id);
            if (!rtbbs(s)->presentation.ui.enabled)
                session_impl_queue_text(s, "MAIL DELETE CONFIRM Y/N\r\n");
            return 1;
        }
    }
    session_impl_mail_submit(s, &q);
    return 1;
invalid:
    session_impl_emit(s, "ERR command\r\n");
    return 1;
}
