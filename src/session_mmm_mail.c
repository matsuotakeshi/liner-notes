#define _POSIX_C_SOURCE 200809L
#include "session_mmm_internal.h"
#include "session_display.h"
#include "session_mail_request.h"
#include "mmm_input.h"
#include "date_filter.h"
#include <string.h>

/* Mailbox actions and typed replies share the active adapter's cursor and
 * composition. The worker resolves recipients and owns message storage. */
void mmm_mail_list(Session *s, MailListMode mode, uint32_t cursor) {
    OperationRequest *q = mmm_request(s, 'm');
    if (q) {
        const char *query = mail_list_uses_filter(mode) ? mmm_view(s)->mail_filter : NULL;
        session_mail_page_request(q, mode, cursor, query);
        if (mmm_submit(s, q, JOB_MAIL)) {
            mmm_state(s)->mail_mode = mode;
        }
    }
}

int mmm_mail_more(Session *s) {
    const MmmUi *m = mmm_view(s);
    if (!m->service_next) {
        return 0;
    }
    mmm_mail_list(s, m->mail_mode, m->service_next);
    return 1;
}

void mmm_mail_sequence(Session *s, uint32_t cursor, int descending) {
    OperationRequest *q = mmm_request(s, 'm');
    if (q) {
        q->action = 'f';
        q->cursor = cursor;
        q->descending = descending;
        mmm_submit(s, q, JOB_MAIL);
    }
}

int mmm_mail_numbered(Session *s, MmmMailAction action, uint32_t number) {
    switch (action) {
    case MMM_MAIL_UNMATCHED:
        return 0;
    case MMM_MAIL_INVALID:
        mmm_bad_service_command(s);
        break;
    case MMM_MAIL_FILES: {
        OperationRequest *q = mmm_request(s, 'm');
        if (q) {
            q->action = 'I';
            q->cursor = number;
            mmm_submit(s, q, JOB_MAIL);
        }
        break;
    }
    case MMM_MAIL_REPLY:
        mmm_simple_operation(s, 'm', 'Q', number, JOB_MAIL);
        break;
    case MMM_MAIL_READ:
    case MMM_MAIL_SAVE:
        mmm_simple_operation(s, 'm', 'R', number,
                             action == MMM_MAIL_SAVE ? JOB_PFILE_MAIL : JOB_MAIL);
        break;
    case MMM_MAIL_GET:
        mmm_ui_transfer(s, MAIL_DOWNLOAD, number, "");
        break;
    case MMM_MAIL_GET_ALL:
        mmm_simple_operation(s, '}', 'B', number, JOB_MAIL_BATCH);
        break;
    case MMM_MAIL_DELETE:
    case MMM_MAIL_KILL:
        mmm_simple_operation(s, 'm', action == MMM_MAIL_KILL ? 'K' : 'D', number, JOB_MAIL);
        break;
    }
    return 1;
}

int mmm_mail_begin(Session *s, const char *recipient) {
    OperationRequest *request;
    if (!*recipient || !mmm_ui_text_valid(recipient, sizeof(request->username) - 1)) {
        return 0;
    }
    request = mmm_request(s, 'm');
    if (request) {
        request->action = 'B';
        strcpy(request->username, recipient);
        mmm_submit(s, request, JOB_MAIL);
    }
    return 1;
}

/* Save the original query before submission. Only mmm_mail_list changes
 * the active mode, and only after the worker accepts the request. */
static int filtered_mail(Session *s, MailListMode mode, const char *arg) {
    uint64_t since;
    if (!mail_filter_text_valid(arg) || (mode == MAIL_LIST_NEWS && !date_filter(arg, &since))) {
        return 0;
    }
    strcpy(mmm_state(s)->mail_filter, arg);
    mmm_mail_list(s, mode, 0);
    return 1;
}

static int upload_mail(Session *s, TransferMode mode, const char *arg) {
    size_t limit = mode == MAIL_UPLOAD ? MMM_FILE_UPLOAD_MAX : 80;
    if (!mmm_ui_text_valid(arg, limit)) {
        return 0;
    }
    mmm_ui_transfer(s, mode, 0, arg);
    return 1;
}

int mmm_ui_mail_command(Session *s, const char *name, char *arg) {
    if (!*name || !strcmp(name, "inbox")) {
        mmm_mail_list(s, MAIL_LIST_INBOX, 0);
    } else if (!strcmp(name, "sent")) {
        mmm_mail_list(s, MAIL_LIST_SENT, 0);
    } else if (!strcmp(name, "unread")) {
        mmm_mail_list(s, MAIL_LIST_UNREAD, 0);
    } else if (!strcmp(name, "more")) {
        return mmm_mail_more(s);
    } else if (!strcmp(name, "find")) {
        return filtered_mail(s, MAIL_LIST_SEARCH, arg);
    } else if (!strcmp(name, "news")) {
        return filtered_mail(s, MAIL_LIST_NEWS, arg);
    } else if (!strcmp(name, "notify")) {
        unsigned mode = 0;
        if (!strcmp(arg, "on")) {
            mode = 1;
        } else if (!strcmp(arg, "off")) {
            mode = 2;
        } else if (*arg) {
            return 0;
        }
        mmm_simple_operation(s, 'm', 'U', mode, JOB_MAIL);
    } else if (!strcmp(name, "resume")) {
        mmm_simple_operation(s, 'm', 'O', 0, JOB_MAIL);
    } else if (!strcmp(name, "next")) {
        mmm_simple_operation(s, 'm', 'N', 0, JOB_MAIL);
    } else if (!strcmp(name, "send")) {
        return mmm_mail_begin(s, arg);
    } else if (!strcmp(name, "upload")) {
        return upload_mail(s, MAIL_UPLOAD, arg);
    } else if (!strcmp(name, "uploadbatch")) {
        return upload_mail(s, MAIL_UPLOAD_BATCH, arg);
    } else if (!strcmp(name, "resumebatch")) {
        return upload_mail(s, MAIL_RESUME_BATCH, arg);
    } else {
        MmmMailNumber input = mmm_mail_number(name, arg);
        return mmm_mail_numbered(s, input.action, input.number);
    }
    return 1;
}

static void compose_mail(Session *s, const OperationResult *r) {
    MmmUi *m = mmm_state(s);
    int resume = r->mail_action == 'O';
    if (!r->mail_to) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MAIL_DRAFT_MISSING, NULL);
        return;
    }
    mmm_clear_composition(m);
    m->mail_to = r->mail_to;
    m->mail_parent = r->mail_parent;
    if (resume) {
        m->mail_revision = r->mail_revision;
        m->attachments = r->mail_attachments;
        strcpy(m->title, r->draft_title);
        strcpy(m->body, r->draft_body);
        m->input = INPUT_EDITOR;
    } else {
        m->input = INPUT_TITLE;
        if (*r->draft_title) {
            const DisplayListRow suggestion = {.title = r->draft_title};
            session_display_menu_or_notice(s, DISPLAY_MMM_MAIL_SUGGESTED_TITLE,
                                           &(DisplayMenuView){.row = &suggestion});
        }
    }
}

static void show_mail(Session *s, const OperationResult *r, SessionResultView projection) {
    const OperationContent *item = projection.content;
    if (ktbbs_active(s)) {
        ktbbs_mail_read(s, item->id);
    }
    DisplayListRow row = {.id = item->id,
                          .title = item->title,
                          .author = item->author,
                          .recipient = item->recipient_name};
    session_display_menu_or_notice(s, DISPLAY_MAIL_MESSAGE_HEADING,
                                   &(DisplayMenuView){.row = &row});
    session_impl_queue_text(s, projection.body);
    for (unsigned i = 0; i < r->mail_attachments.count; i++) {
        const DisplayListRow attachment = {.id = r->mail_attachments.ids[i]};
        session_display_menu_or_notice(s, DISPLAY_MAIL_MESSAGE_ATTACHMENT,
                                       &(DisplayMenuView){.row = &attachment});
    }
}

static void emit_mail_list(Session *s, const OperationPage *page, DisplayListView view) {
    char text[DISPLAY_OUTPUT_MAX];
    if (session_display_render_mail_list(s, page, view, 1, text, sizeof(text))) {
        session_impl_queue_text(s, text);
    } else {
        session_display_unavailable(s);
    }
}

void mmm_mail_result(Session *s, const OperationResult *r, SessionResultView projection) {
    MmmUi *m = mmm_state(s);
    const OperationPage *page = projection.page;
    if (r->mail_action == 'B' || r->mail_action == 'Q' || r->mail_action == 'O') {
        compose_mail(s, r);
    } else if (page && page->kind == OPERATION_PAGE_MAIL) {
        const MailPage *mail = &page->data.mail;
        m->service_next = mail->next;
        if (ktbbs_active(s)) {
            ktbbs_mail_page(s, mail);
        }
        emit_mail_list(s, page, (DisplayListView){.mail_sent = m->mail_mode == MAIL_LIST_SENT});
    } else if (projection.content && projection.content->kind == 2) {
        show_mail(s, r, projection);
    } else if (r->mail_action == 'S') {
        mmm_clear_composition(m);
        m->input = INPUT_NONE;
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MAIL_SENT, NULL);
    } else if (r->mail_action == 'W') {
        m->mail_revision = r->mail_revision;
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MAIL_DRAFT_SAVED, NULL);
    } else if (r->mail_action == 'A') {
        m->attachments = r->mail_attachments;
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MAIL_ATTACHMENTS_UPDATED, NULL);
    } else if (r->mail_action == 'U') {
        if (r->mail_notify_deny) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_MAIL_NOTIFY_OFF, NULL);
        } else {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_MAIL_NOTIFY_ON, NULL);
        }
    } else if (r->mail_action == 'K') {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MAIL_RETRACTED, NULL);
    } else if (r->mail_action == 'D') {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MAIL_DELETED, NULL);
    } else if (page && page->kind == OPERATION_PAGE_MAIL_FILES) {
        emit_mail_list(s, page, (DisplayListView){0});
    } else {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MAIL_NO_UNREAD, NULL);
    }
}
