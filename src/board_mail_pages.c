#include "board_mail_pages.h"
#include <stdio.h>
#include <string.h>

const char *board_mail_text(const BoardRequest *q, MessageId id, const char *raw) {
    return q->scope ? message_text(q->scope == 2 ? LANGUAGE_EN : LANGUAGE_JA, id) : raw;
}

void board_reply_mail_list(const BoardRequest *q, BoardResult *r, const MailPage *page) {
    OPERATION_PAGE(r, MAIL, mail, *page);
    size_t pos;
    if (q->number == MAIL_LIST_SEARCH) {
        pos = (size_t)snprintf(r->text, sizeof(r->text),
                               board_mail_text(q, MSG_MAIL_SEARCH, "MAIL SEARCH %s UNREAD %u\r\n"),
                               q->title, page->unread);
    } else {
        pos = (size_t)snprintf(r->text, sizeof(r->text),
                               board_mail_text(q, MSG_MAIL_LIST, "MAIL LIST UNREAD %u\r\n"),
                               page->unread);
    }
    for (unsigned i = 0; i < page->count; i++) {
        const MailSummary *m = &page->rows[i];
        pos += (size_t)snprintf(r->text + pos, sizeof(r->text) - pos,
                                board_mail_text(q, MSG_MAIL_ROW, "MAIL ROW %u %s %s %u %s\r\n"),
                                m->id, m->from, m->to, (unsigned)m->read, m->title);
    }
    r->mail_next = page->next;
    snprintf(r->text + pos, sizeof(r->text) - pos,
             board_mail_text(q, MSG_MAIL_END, "MAIL END NEXT %u\r\n"), r->mail_next);
    r->feedback.page_found = 1;
    r->feedback.page_next = r->mail_next;
}

void board_reply_mail_files(const BoardRequest *q, BoardResult *r, const MailFilePage *page) {
    OPERATION_PAGE(r, MAIL_FILES, mail_files, *page);
    size_t n = (size_t)snprintf(r->text, sizeof(r->text), "%s",
                                board_mail_text(q, MSG_MAIL_FILES, "MAIL FILES\r\n"));
    for (unsigned i = 0; i < page->count; i++) {
        const MailFileInfo *file = &page->rows[i];
        const char *state = file->active ? board_mail_text(q, MSG_MAIL_FILE_ACTIVE, "ACTIVE")
                                         : board_mail_text(q, MSG_MAIL_FILE_READY, "READY");
        n += (size_t)snprintf(
            r->text + n, sizeof(r->text) - n,
            board_mail_text(q, MSG_MAIL_FILE_ROW, "MAILFILE %u SIZE %u STATE %s NAME %s\r\n"),
            file->id, file->size, state, file->name);
    }
    r->mail_next = page->next;
    snprintf(r->text + n, sizeof(r->text) - n,
             board_mail_text(q, MSG_MAIL_FILES_END, "END MAILFILES NEXT %u\r\n"), page->next);
}

/* A missing file occupies a line but never supplies a name, ID or size. */
static size_t attachment_lines(const BoardRequest *q, BoardResult *r, const MailFileInfo *files,
                               unsigned count) {
    size_t used = 0;
    for (unsigned i = 0; i < count; i++) {
        const MailFileInfo *file = &files[i];
        if (file->id) {
            used += (size_t)snprintf(r->text + used, sizeof(r->text) - used,
                                     board_mail_text(q, MSG_MAIL_ATTACHMENT_INFO,
                                                     "MAIL ATTACHMENT %u SIZE %u NAME %s\r\n"),
                                     file->id, file->size, file->name);
        } else {
            used += (size_t)snprintf(
                r->text + used, sizeof(r->text) - used, "%s",
                board_mail_text(q, MSG_MAIL_ATTACHMENT_MISSING, "MAIL ATTACHMENT unavailable\r\n"));
        }
    }
    return used;
}

void board_reply_mail_draft(const BoardRequest *q, BoardResult *r,
                            const OperationMailDraft *detail) {
    const MailDraft *draft = &detail->draft;
    size_t offset = attachment_lines(q, r, detail->files, draft->attachments.count);
    OPERATION_PAGE(r, MAIL_DRAFT, mail_draft, *detail);
    snprintf(r->text + offset, sizeof(r->text) - offset,
             board_mail_text(q, MSG_MAIL_DRAFT_INFO, "MAIL DRAFT %u TO %s REPLY %u TITLE %s\r\n"),
             draft->revision, draft->recipient, draft->parent, draft->title);
}

void board_reply_mail_item(const BoardRequest *q, BoardResult *r, const MailRead *item,
                           const MailFileInfo files[MAIL_ATTACH_MAX]) {
    const MailSummary *m = &item->message;
    if (q->structured && m->id) {
        r->content.kind = 2;
        r->content.state = m->read;
        r->content.id = m->id;
        r->content.parent = m->parent;
        r->content.sender = m->sender;
        r->content.recipient = m->recipient;
        r->content.at = m->time;
        r->content.size = strlen(r->draft_body);
        snprintf(r->content.author, sizeof(r->content.author), "%s", m->from);
        snprintf(r->content.recipient_name, sizeof(r->content.recipient_name), "%s", m->to);
        snprintf(r->content.title, sizeof(r->content.title), "%s", m->title);
        r->mail_attachments = item->attachments;
    }
    if (q->structured) {
        for (unsigned i = 0; i < item->attachments.count; i++) {
            if (files[i].id && r->content.file_count < MAIL_ATTACH_MAX) {
                r->content.files[r->content.file_count++] = files[i];
            }
        }
    }
    size_t offset = attachment_lines(q, r, files, item->attachments.count);
    snprintf(
        r->text + offset, sizeof(r->text) - offset,
        board_mail_text(
            q, MSG_MAIL_ITEM,
            "MAIL ITEM %u FROM %s TO %s READ %u REPLY %u\r\nTITLE %s\r\nBODY\r\n%sMAIL END\r\n"),
        m->id, m->from, m->to, (unsigned)m->read, m->parent, m->title, r->draft_body);
}

void board_reply_mail_batch(BoardResult *r, const MailAttachments *attachments) {
    _Static_assert(sizeof(r->feedback.ids) >= sizeof(attachments->ids),
                   "mail batch must fit the transfer queue");
    _Static_assert(sizeof(r->text) >= sizeof("MAILBATCH\r\n") + MAIL_ATTACH_MAX * 11,
                   "allow a space and ten digits per attachment ID");
    r->feedback.mail_batch = 1;
    r->feedback.count = attachments->count;
    memcpy(r->feedback.ids, attachments->ids, attachments->count * sizeof(*attachments->ids));
    size_t n = (size_t)snprintf(r->text, sizeof(r->text), "MAILBATCH");
    for (unsigned i = 0; i < attachments->count; i++) {
        n += (size_t)snprintf(r->text + n, sizeof(r->text) - n, " %u", attachments->ids[i]);
    }
    snprintf(r->text + n, sizeof(r->text) - n, "\r\n");
}
