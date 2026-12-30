#define _POSIX_C_SOURCE 200809L
#include "editor_core.h"
#include "batch_protocol.h"
#include "list_navigation_protocol.h"
#include "traversal_protocol.h"
#include "editor_commands.h"
#include "editor_view.h"
#include "classic_input.h"
#include "command_word.h"
#include "terminal_pager.h"
#include "connector_protocol.h"
#include "runtime_limits.h"
#include "app_limits.h"
#include "session_internal.h"
#include "session_mail_request.h"
#include "bounded_text.h"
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

enum { MAIL_INPUT_IDLE, MAIL_INPUT_RECIPIENT, MAIL_INPUT_SUBJECT };

void session_rtbbs_mail_prompt(Session *s) {
    DisplayScreen screen = DISPLAY_MAIL_PROMPT;
    MessageId message = MSG_MAIL_PROMPT;
    const DisplayListRow row = {.id = rtbbs(s)->mail_state.mail.delete_id};
    const int input = rtbbs(s)->mail_state.mail_input;
    if (input) {
        screen = input == MAIL_INPUT_RECIPIENT ? DISPLAY_RTBBS_MAIL_TO : DISPLAY_RTBBS_MAIL_SUBJECT;
        message = input == MAIL_INPUT_RECIPIENT ? MSG_MAIL_TO_PROMPT : MSG_MAIL_TITLE_PROMPT;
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
    session_editor_activate(&rtbbs(s)->editor);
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
    if (page->kind == OPERATION_PAGE_MAIL_DRAFT) {
        return render_mail_draft(s, &page->data.mail_draft);
    }
    MailListing plan;
    DisplayListView view = {.show_footer = 1};
    if (page->kind == OPERATION_PAGE_MAIL) {
        plan = mail_navigation_listing(&rtbbs(s)->mail_state.mail);
        view.query = plan.query;
        view.search = plan.filter == MAIL_LIST_SEARCH;
        view.unread_count = page->data.mail.unread;
        view.mail_sent = plan.filter == MAIL_LIST_SENT;
    }
    char text[DISPLAY_OUTPUT_MAX];
    int rendered = session_display_render_mail_list(s, page, view, !paginate, text, sizeof(text));
    if (rendered) {
        session_rtbbs_queue_display(s, text, paginate);
    }
    return rendered;
}

static void apply_mail_draft(Session *s, const BoardResult *completion, MailSessionEvent event) {
    SessionEditor *editor = &rtbbs(s)->editor;
    MailDraftEffect effect = mail_draft_effect(event, completion->mail_to, completion->mail_id,
                                               completion->mail_revision);
    switch (effect) {
    case MAIL_DRAFT_KEEP:
        break;
    case MAIL_DRAFT_ATTACH:
        editor->draft.mail_attachments = completion->mail_attachments;
        break;
    case MAIL_DRAFT_OPEN:
        session_impl_load_mail_draft(s, completion);
        break;
    case MAIL_DRAFT_SAVED:
    case MAIL_DRAFT_SENT:
        OPENSSL_cleanse(&editor->draft, sizeof(editor->draft));
        session_editor_deactivate(editor);
        if (effect == MAIL_DRAFT_SAVED) {
            rtbbs(s)->mail_state.mail_revision = 0;
            session_impl_undo_clear(s);
        }
        break;
    case MAIL_DRAFT_RETRY:
        session_editor_activate(editor);
        break;
    }
}

int session_impl_mail_result(Session *s, const BoardResult *completion, SessionResultView result) {
    SessionMailState *state = &rtbbs(s)->mail_state;
    if (!state->mail_pending) {
        return 0;
    }
    state->mail_pending = 0;
    MailSessionEvent event = session_impl_mail_event(completion->mail_action);
    apply_mail_draft(s, completion, event);
    mail_navigation_page(&state->mail, event, completion->mail_next);
    int paginate = rtbbs(s)->presentation.ui.enabled && rtbbs(s)->presentation.pager_enabled &&
                   completion->mail_action && strchr("ILRNT", completion->mail_action) != NULL;
    if (!render_mail(s, result, paginate) && !render_mail_notice(s, completion, result)) {
        if (!completion->mail_action) {
            session_impl_emit(s, completion->text);
        } else {
            session_rtbbs_queue_display(s, completion->text, paginate);
        }
    }
    session_impl_prompt(s);
    return 1;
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
    session_mail_page_request(q, plan.filter, plan.cursor, plan.query);
}

static int mail_scope(const Session *s) {
    const Ui *ui = &rtbbs_const(s)->presentation.ui;
    return ui->enabled ? (int)ui->language + 1 : 0;
}

void session_impl_mail_submit(Session *s, BoardRequest *q) {
    q->op = 'm';
    q->scope = mail_scope(s);
    if (q->action && strchr("ILRNTFO", q->action)) {
        session_rtbbs_submit_display(s, q);
    } else {
        session_impl_submit(s, q);
    }
    rtbbs(s)->mail_state.mail_pending = s->core.pending;
}

static void mail_get(Session *s, const char *number) {
    BoardRequest q = {0};
    q.op = '}';
    q.action = 'M';
    q.number = rtbbs(s)->mail_state.mail.current;
    const char *tail;
    if (number && (!session_impl_number_arg(number, &q.number, &tail) || *tail)) {
        session_impl_emit(s, "ERR command\r\n");
        return;
    }
    session_impl_submit(s, &q);
}

static void mail_scan(Session *s, int descending) {
    BoardRequest q = {0};
    q.op = 'm';
    q.action = 'f';
    ReaderPosition start = mail_navigation_start(descending);
    q.descending = start.descending;
    q.cursor = start.cursor;
    q.scope = mail_scope(s);
    session_rtbbs_start_scan(s, &q);
}

static void mail_confirm_delete(Session *s, const char *line) {
    uint32_t id = mail_navigation_confirmed(&rtbbs(s)->mail_state.mail,
                                            !strcmp(line, "Y") || !strcmp(line, "y"));
    if (id) {
        BoardRequest q = {0};
        q.action = 'D';
        q.number = id;
        session_impl_mail_submit(s, &q);
    } else {
        session_impl_emit(s, "CANCELLED\r\n");
    }
}

static void mail_compose_answer(Session *s, const char *line) {
    SessionMailState *state = &rtbbs(s)->mail_state;
    BoardRequest *draft = &rtbbs(s)->editor.draft;
    if (!strcmp(line, "/CANCEL") || !strcmp(line, "0")) {
        state->mail_input = MAIL_INPUT_IDLE;
        memset(draft, 0, sizeof(*draft));
        session_impl_emit(s, "CANCELLED\r\n");
        return;
    }
    if (state->mail_input == MAIL_INPUT_RECIPIENT) {
        if (!*line || !bounded_text_line(line, 32)) {
            session_impl_emit(s, "ERR command\r\n");
            return;
        }
        snprintf(draft->username, sizeof(draft->username), "%s", line);
        state->mail_input = MAIL_INPUT_SUBJECT;
        return;
    }
    if (!*line || !bounded_text_line(line, 80)) {
        session_impl_emit(s, "ERR title 1..80 bytes, no controls\r\n");
        return;
    }
    snprintf(draft->title, sizeof(draft->title), "%s", line);
    state->mail_input = MAIL_INPUT_IDLE;
    draft->action = 'B';
    session_impl_mail_submit(s, draft);
}

static void mail_leave(Session *s) {
    rtbbs(s)->mail_state.mail_mode = 0;
    rtbbs(s)->presentation.ui.view = UI_HOME;
    if (session_rtbbs_display_available(s)) {
        session_display_menu_or_notice(s, DISPLAY_RTBBS_MAIL_CLOSED, NULL);
    } else {
        session_impl_queue_text(s, rtbbs(s)->presentation.ui.enabled
                                       ? ui_text(&rtbbs(s)->presentation.ui, MSG_MAIL_CLOSED)
                                       : "MAIL CLOSED\r\n");
    }
}

/* A handled line can start an interaction without submitting a request. */
typedef enum { MAIL_UNHANDLED, MAIL_INVALID, MAIL_HANDLED, MAIL_SUBMIT } MailCommandResult;

static MailCommandResult mail_filtered_list(Session *s, BoardRequest *q, MailListMode mode,
                                            const char *value, int with_cursor) {
    if (with_cursor) {
        value = session_impl_page_filter(value, CONTENT_ID_MAX, &q->cursor);
        if (!value) {
            return MAIL_INVALID;
        }
    }
    uint64_t stamp;
    if (mode == MAIL_LIST_NEWS && !date_filter(value, &stamp)) {
        return MAIL_INVALID;
    }
    if (!mail_navigation_filter(&rtbbs(s)->mail_state.mail, mode, value, q->cursor)) {
        return MAIL_INVALID;
    }
    mail_list_request(s, q);
    return MAIL_SUBMIT;
}

/* Only + keeps the previous cursor and filter. FROM supplies an explicit cursor. */
static MailCommandResult mail_listing_command(Session *s, BoardRequest *q, const char *line) {
    static const struct {
        const char *verb;
        MailListMode mode;
        int with_cursor;
    } lists[] = {
        {"L", MAIL_LIST_ALL, 0},
        {"LIST", MAIL_LIST_ALL, 0},
        {"SENT", MAIL_LIST_SENT, 0},
        {"UNREAD", MAIL_LIST_UNREAD, 0},
        {"INBOX", MAIL_LIST_INBOX, 0},
        {"NEWS", MAIL_LIST_NEWS, 0},
        {"NEWSFROM", MAIL_LIST_NEWS, 1},
        {"SEARCH", MAIL_LIST_SEARCH, 0},
        {"SEARCHFROM", MAIL_LIST_SEARCH, 1},
    };
    if (!strcmp(line, "+")) {
        mail_list_request(s, q);
        return MAIL_SUBMIT;
    }
    for (size_t i = 0; i < sizeof(lists) / sizeof(*lists); i++) {
        const char *value;
        if (!command_exact_argument(line, lists[i].verb, &value)) {
            continue;
        }
        MailListMode mode = lists[i].mode;
        if (mail_list_uses_filter(mode) != (value != NULL)) {
            return MAIL_UNHANDLED;
        }
        if (value) {
            return mail_filtered_list(s, q, mode, value, lists[i].with_cursor);
        }
        mail_navigation_filter(&rtbbs(s)->mail_state.mail, mode, NULL, 0);
        mail_list_request(s, q);
        return MAIL_SUBMIT;
    }
    return MAIL_UNHANDLED;
}

static MailCommandResult mail_send(Session *s, BoardRequest *q, const char *arg) {
    const char *space = strchr(arg, ' ');
    size_t n = space ? (size_t)(space - arg) : strlen(arg);
    if (!n || n > 32) {
        return MAIL_INVALID;
    }
    memcpy(q->username, arg, n);
    q->username[n] = 0;
    q->action = 'B';
    if (!space || !space[1]) {
        rtbbs(s)->editor.draft = *q;
        rtbbs(s)->mail_state.mail_input = MAIL_INPUT_SUBJECT;
        return MAIL_HANDLED;
    }
    if (!bounded_text_line(space + 1, 80)) {
        return MAIL_INVALID;
    }
    strcpy(q->title, space + 1);
    return MAIL_SUBMIT;
}

/* Only the short R and K forms can refer to the current message.
 * A space after either key always starts an explicit number, even if empty. */
static MailCommandResult mail_message(Session *s, BoardRequest *q, const char *line) {
    const char *arg;
    if (command_exact_argument(line, "READ", &arg) && arg) {
        q->action = 'R';
    } else if (command_exact_argument(line, "R", &arg) ||
               (command_exact_argument(line, "REPLY", &arg) && arg)) {
        q->action = 'Q';
    } else if (command_exact_argument(line, "K", &arg) ||
               (command_exact_argument(line, "DELETE", &arg) && arg)) {
        q->action = 'D';
    } else if (*line >= '0' && *line <= '9') {
        q->action = 'R';
        arg = line;
    } else {
        return MAIL_UNHANDLED;
    }

    const char *tail = "";
    if (!arg) {
        q->number = rtbbs(s)->mail_state.mail.current;
    } else if (!session_impl_number_arg(arg, &q->number, &tail)) {
        return MAIL_INVALID;
    }
    if (!q->number) {
        return MAIL_INVALID;
    }
    if (*tail) {
        if (q->action != 'Q' || *tail != ' ' || !bounded_text_line(tail + 1, 80)) {
            return MAIL_INVALID;
        }
        strcpy(q->title, tail + 1);
    }
    if (q->action == 'D') {
        mail_navigation_confirm(&rtbbs(s)->mail_state.mail, q->number);
        if (!rtbbs(s)->presentation.ui.enabled) {
            session_impl_queue_text(s, "MAIL DELETE CONFIRM Y/N\r\n");
        }
        return MAIL_HANDLED;
    }
    return MAIL_SUBMIT;
}

static MailCommandResult mail_request(Session *s, BoardRequest *q, const char *line) {
    MailCommandResult listing = mail_listing_command(s, q, line);
    if (listing != MAIL_UNHANDLED) {
        return listing;
    }
    /* Fixed requests require an exact line, including the NOTIFY setting. */
    static const struct {
        const char *line;
        char action;
        uint32_t number;
    } fixed[] = {
        {"NOTIFY", 'U', 0}, {"NOTIFY ON", 'U', 1}, {"NOTIFY OFF", 'U', 2},
        {"DRAFT", 'F', 0},  {"RESUME", 'O', 0},    {"N", 'N', 0},
        {"NEXT", 'N', 0},   {"T", 'T', 0},         {"LATEST", 'T', 0},
    };
    for (size_t i = 0; i < sizeof(fixed) / sizeof(*fixed); i++) {
        if (!strcmp(line, fixed[i].line)) {
            q->action = fixed[i].action;
            q->number = fixed[i].number;
            return MAIL_SUBMIT;
        }
    }

    const char *arg;
    const char *tail;
    if (command_exact_argument(line, "FILES", &arg)) {
        q->action = 'I';
        if (arg && (!session_impl_number_arg(arg, &q->cursor, &tail) || *tail)) {
            return MAIL_INVALID;
        }
    } else if (command_exact_argument(line, "DROP", &arg) && arg) {
        q->action = 'X';
        if (!session_impl_number_arg(arg, &q->number, &tail) || strcmp(tail, " CONFIRM")) {
            return MAIL_INVALID;
        }
    } else if (command_exact_argument(line, "DRAFT DELETE", &arg) && arg) {
        q->action = 'C';
        if (!session_impl_audit_number(arg, &q->mail_revision)) {
            return MAIL_INVALID;
        }
    } else if (command_exact_argument(line, "E", &arg) ||
               command_exact_argument(line, "SEND", &arg)) {
        if (arg) {
            return mail_send(s, q, arg);
        }
        memset(&rtbbs(s)->editor.draft, 0, sizeof(rtbbs(s)->editor.draft));
        rtbbs(s)->mail_state.mail_input = MAIL_INPUT_RECIPIENT;
        return MAIL_HANDLED;
    } else {
        return mail_message(s, q, line);
    }
    return MAIL_SUBMIT;
}

static int mail_dispatch(Session *s, const char *line) {
    BoardRequest q = {0};
    switch (mail_request(s, &q, line)) {
    case MAIL_UNHANDLED:
        return 0;
    case MAIL_INVALID:
        session_impl_emit(s, "ERR command\r\n");
        break;
    case MAIL_HANDLED:
        break;
    case MAIL_SUBMIT:
        session_impl_mail_submit(s, &q);
        break;
    }
    return 1;
}

/* GET and SCAN precede delete confirmation, but are data during composition. */
static int mail_read_shortcut(Session *s, const char *line) {
    const char *number = NULL;
    if (!strcmp(line, "G") || command_exact_argument(line, "GET", &number)) {
        mail_get(s, number);
        return 1;
    }
    if (!strcmp(line, "F") || !strcmp(line, "SCAN") || !strcmp(line, "SCAN ASC") ||
        !strcmp(line, "SCAN DESC")) {
        mail_scan(s, !strcmp(line, "SCAN DESC"));
        return 1;
    }
    return 0;
}

int session_impl_mail_command(Session *s, char *input) {
    SessionMailState *state = &rtbbs(s)->mail_state;
    const char *line = input;
    const char *arg;
    int explicit_mail = command_exact_argument(input, "MAIL", &arg);
    if (!state->mail_mode && !explicit_mail) {
        return 0;
    }
    if (!s->core.user) {
        session_impl_emit(s, "ERR login required\r\n");
        return 1;
    }
    if (explicit_mail) {
        state->mail_mode = 1;
        line = arg ? arg : "L";
    }
    if (!state->mail_input && mail_read_shortcut(s, line)) {
        return 1;
    }
    if (state->mail.delete_id) {
        mail_confirm_delete(s, line);
        return 1;
    }
    if (state->mail_input) {
        mail_compose_answer(s, line);
        return 1;
    }
    if (!strcmp(line, "0") || !strcmp(line, "EXIT") || !strcmp(line, "/LEAVE")) {
        mail_leave(s);
        return 1;
    }
    if (!strcmp(line, "H") || !strcmp(line, "?") || !strcmp(line, "HELP")) {
        session_impl_show_help(s, "MAIL");
        return 1;
    }
    if (!board_feature_enabled("mail")) {
        state->mail_mode = 0;
        session_impl_emit(s, "ERR feature disabled\r\n");
        return 1;
    }
    return mail_dispatch(s, line);
}
