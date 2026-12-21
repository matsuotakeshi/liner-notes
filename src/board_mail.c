#define _POSIX_C_SOURCE 200809L
#include "board_mail.h"
#include "board_mail_pages.h"
#include "board_features.h"
#include "mail_core.h"
#include "board_request.h"
#include "mailbox.h"
#include "messages.h"
#include "runtime_limits.h"
#include "transfer_line.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Core authorizes each attachment independently. Preserve the original
 * slot even on failure so the draft and text refer to the same selection. */
static void resolve_attachments(const MailActor *actor, const MailAttachments *selection,
                                MailFileInfo files[MAIL_ATTACH_MAX]) {
    for (unsigned i = 0; i < selection->count; i++) {
        if (mail_core_attachment_info(actor, selection->ids[i], &files[i]) != MAIL_CORE_OK) {
            files[i] = (MailFileInfo){0};
        }
    }
}

static void board_mail_failure(const BoardRequest *q, MailOutcome result, BoardResult *r) {
    r->mail_outcome = result;
    switch (result) {
    case MAIL_CORE_LOGIN_REQUIRED:
        board_fail(r, "ERR login required\r\n");
        break;
    case MAIL_CORE_REVOKED:
        board_fail_revoked(r);
        break;
    case MAIL_CORE_MEMBER_STORAGE:
        board_fail(r, "ERR member storage unavailable\r\n");
        break;
    case MAIL_CORE_MODERATION_STORAGE:
        board_fail(r, "ERR moderation storage unavailable\r\n");
        break;
    case MAIL_CORE_DISABLED:
        board_fail(r, "ERR feature disabled\r\n");
        break;
    case MAIL_CORE_BODY_LIMIT:
        board_fail(r, "ERR body limit\r\n");
        break;
    case MAIL_CORE_SYSOP_UNAVAILABLE:
        board_fail(r, "ERR SYSOP unavailable\r\n");
        break;
    case MAIL_CORE_BUFFER_STORAGE:
    case MAIL_CORE_BODY_STORAGE:
        board_fail(r, "ERR storage unavailable\r\n");
        break;
    case MAIL_CORE_STORAGE:
        board_fail(r, board_mail_text(q, MSG_MAIL_STORAGE, "MAIL ERROR storage\r\n"));
        break;
    default:
        board_fail(r, board_mail_text(q, MSG_MAIL_UNAVAILABLE, "MAIL ERROR unavailable\r\n"));
        break;
    }
}

typedef struct {
    MailActor actor;
    MailOutcome outcome;
} MailTransferContext;

static VaultResult mail_transfer_request(void *context, const Principal *unused,
                                         const TransferRequest *q, TransferReply *reply) {
    (void)unused;
    MailTransferContext *c = context;
    VaultResult status = VAULT_DENIED;
    c->outcome = mail_core_transfer(&c->actor, q, reply, &status);
    return status;
}

/* A private FILE lookup conceals both missing and inaccessible files.
 * Upload controls preserve their detailed vault errors. */
static void mail_transfer_control(const BoardRequest *q, BoardResult *r,
                                  MailTransferContext *context, TransferOperation operation,
                                  uint32_t id) {
    TransferRequest request = {.operation = operation, .id = id};
    TransferReply reply;
    VaultResult status = mail_transfer_request(context, NULL, &request, &reply);
    if (context->outcome != MAIL_CORE_OK) {
        if (operation == TRANSFER_INFO && context->outcome == MAIL_CORE_STORAGE) {
            board_fail(r, "ERR no file\r\n");
        } else {
            board_mail_failure(q, context->outcome, r);
        }
        return;
    }
    if (operation == TRANSFER_INFO) {
        if (status != VAULT_OK) {
            board_fail(r, "ERR no file\r\n");
            return;
        }
        const VaultEntry *e = &reply.entry;
        char hash[65];
        vault_hex(e->sha256, hash);
        snprintf(r->text, sizeof(r->text),
                 "FILE %u %u %s\r\nNAME %s\r\nDESCRIPTION %s\r\nEND FILE\r\n", e->id, e->size, hash,
                 e->name, e->description);
        return;
    }
    if (status != VAULT_OK) {
        board_fail(r, status == VAULT_DENIED      ? "ERR vault denied\r\n"
                      : status == VAULT_BUSY      ? "ERR vault busy\r\n"
                      : status == VAULT_NOT_FOUND ? "ERR no file\r\n"
                      : status == VAULT_INVALID   ? "ERR vault syntax\r\n"
                                                  : "ERR vault storage\r\n");
    } else if (operation == TRANSFER_STATUS) {
        OPERATION_PAGE(r, UPLOAD, upload, reply.upload);
    } else {
        snprintf(r->text, sizeof(r->text), "UPLOAD CANCELLED %u\r\n", id);
    }
}

static void mail_transfer_execute(const BoardRequest *q, BoardResult *r) {
    MailTransferContext context = {{q->user, q->user_epoch}, MAIL_CORE_OK};
    if (q->action == 'S' || q->action == 'C') {
        TransferOperation operation = q->action == 'S' ? TRANSFER_STATUS : TRANSFER_CANCEL;
        mail_transfer_control(q, r, &context, operation, q->number);
        return;
    }
    if (!strncmp(q->body, "FILE ", 5)) {
        char *end;
        unsigned long id = strtoul(q->body + 5, &end, 10);
        if (end == q->body + 5 || *end || !id || id > VAULT_ID_MAX) {
            board_fail(r, "ERR no file\r\n");
            return;
        }
        mail_transfer_control(q, r, &context, TRANSFER_INFO, (uint32_t)id);
        return;
    }
    TransferBackend backend = {&context, mail_transfer_request};
    r->feedback.failed =
        transfer_line_result(backend, NULL, q->body, r->text, sizeof(r->text), NULL) != VAULT_OK;
    if (context.outcome == MAIL_CORE_STORAGE) {
        board_fail(r, "ERR vault storage\r\n");
    } else if (context.outcome != MAIL_CORE_OK) {
        board_mail_failure(q, context.outcome, r);
    }
}

/* Editor requests and lowercase writes both resolve a login or a reply.
 * Core owns recipient eligibility and the inherited subject. */
static int resolve_mail_target(const BoardRequest *q, BoardResult *r, const MailActor *actor,
                               uint32_t reply, MailCompose *target) {
    MailOutcome status = mail_core_prepare(actor, q->username, reply, q->title, target);
    if (status != MAIL_CORE_OK) {
        board_mail_failure(q, status, r);
        return 0;
    }
    return 1;
}

static void deliver_mail(const BoardRequest *q, BoardResult *r, const MailActor *actor,
                         MailWrite *input) {
    input->body = board_signed_body(q, r);
    if (!input->body) {
        return;
    }
    uint32_t id = 0;
    MailOutcome status = mail_core_send(actor, input, &id);
    if (status != MAIL_CORE_OK) {
        board_mail_failure(q, status, r);
        return;
    }
    r->mail_delivery = input->to;
    r->mail_id = id;
    snprintf(r->text, sizeof(r->text), board_mail_text(q, MSG_MAIL_SENT, "MAIL SENT %u\r\n"), id);
}

static void write_mail(const BoardRequest *q, BoardResult *r, const MailActor *actor) {
    if (strlen(q->body) > ln_limit("BODY", BOARD_BODY)) {
        board_fail(r, "ERR body limit\r\n");
        return;
    }
    MailWrite input = {.to = q->number,
                       .parent = q->cursor,
                       .revision = q->mail_revision,
                       .title = q->title,
                       .body = q->body,
                       .attachments = q->mail_attachments};
    /* Keep the resolved title alive until the synchronous write completes. */
    MailCompose target;
    if (q->action == 's' || q->action == 'w') {
        if (!resolve_mail_target(q, r, actor, q->number, &target)) {
            return;
        }
        input.to = target.to;
        input.parent = target.parent;
        input.title = target.title;
    }
    if (q->action == 'S' || q->action == 's') {
        deliver_mail(q, r, actor, &input);
        return;
    }
    MailOutcome status = mail_core_draft_save(actor, &input, &r->mail_revision);
    if (status != MAIL_CORE_OK) {
        board_mail_failure(q, status, r);
        return;
    }
    strcpy(r->text, board_mail_text(q, MSG_MAIL_DRAFT_SAVED, "MAIL DRAFT SAVED\r\n"));
}

static void select_mail_attachment(const BoardRequest *q, BoardResult *r, const MailActor *actor) {
    uint32_t id = q->number;
    MailOutcome result = mail_core_attachment_select(actor, &q->mail_attachments, id, !!q->cursor,
                                                     &r->mail_attachments);
    if (result != MAIL_CORE_OK) {
        board_mail_failure(q, result, r);
        return;
    }
    r->mail_attachment = id;
    r->mail_to = q->user;
    r->mail_detached = q->cursor != 0;
    snprintf(r->text, sizeof(r->text),
             q->cursor ? board_mail_text(q, MSG_MAIL_ATTACHMENT_DETACHED,
                                         "MAIL ATTACHMENT DETACHED %u\r\n")
                       : board_mail_text(q, MSG_MAIL_ATTACHMENT_SET, "MAIL ATTACHMENT %u\r\n"),
             id);
}

static void list_mail_files(const BoardRequest *q, BoardResult *r, const MailActor *actor) {
    MailFilePage page;
    MailOutcome result = mail_core_files(actor, q->cursor, &page);
    if (result != MAIL_CORE_OK) {
        board_mail_failure(q, result, r);
        return;
    }
    board_reply_mail_files(q, r, &page);
}

static void drop_mail_attachment(const BoardRequest *q, BoardResult *r, const MailActor *actor) {
    uint32_t id = q->number;
    MailOutcome result = mail_core_attachment_drop(actor, id);
    if (result != MAIL_CORE_OK) {
        board_mail_failure(q, result, r);
        return;
    }
    r->mail_attachment = id;
    snprintf(r->text, sizeof(r->text),
             board_mail_text(q, MSG_MAIL_ATTACHMENT_DROPPED, "MAIL ATTACHMENT REMOVED %u\r\n"), id);
    return;
}

static void execute_mail_notification(const BoardRequest *q, BoardResult *r) {
    if (q->number > 2) {
        board_mail_failure(q, MAIL_CORE_UNAVAILABLE, r);
        return;
    }
    MemberActor actor = {q->user, q->user_epoch};
    MemberMailNotify notification;
    MemberNotifyAction action = q->number == 0   ? MEMBER_NOTIFY_QUERY
                                : q->number == 1 ? MEMBER_NOTIFY_ON
                                                 : MEMBER_NOTIFY_OFF;
    MemberOutcome result = member_core_mail_notify(&actor, action, &notification);
    if (result != MEMBER_CORE_OK) {
        board_member_result(result, r);
        r->mail_action = 0;
        return;
    }
    r->mail_notify_user = notification.user;
    r->mail_notify_deny = notification.deny;
    r->mail_notify_revision = notification.revision;
    snprintf(r->text, sizeof(r->text), board_mail_text(q, MSG_MAIL_NOTIFY, "MAIL NOTIFY %s\r\n"),
             r->mail_notify_deny ? "OFF" : "ON");
}

static void load_mail_draft(const BoardRequest *q, BoardResult *r, const MailActor *actor) {
    OperationMailDraft detail = {0};
    int resume = q->action == 'O';
    MailOutcome result =
        mail_core_draft_get(actor, resume, &detail.draft, r->draft_body, sizeof(r->draft_body));
    if (result != MAIL_CORE_OK) {
        if (resume && mailbox_broken()) {
            /* A failed resume can leave a partial body. The worker discards
             * the entire result before completing the job. */
            result = MAIL_CORE_BODY_STORAGE;
        }
        board_mail_failure(q, result, r);
        return;
    }
    const MailDraft *draft = &detail.draft;
    r->mail_revision = draft->revision;
    r->mail_attachments = draft->attachments;
    if (resume) {
        r->mail_to = draft->to;
        r->mail_parent = draft->parent;
        strcpy(r->draft_title, draft->title);
    }
    resolve_attachments(actor, &draft->attachments, detail.files);
    board_reply_mail_draft(q, r, &detail);
}

static void delete_mail_draft(const BoardRequest *q, BoardResult *r, const MailActor *actor) {
    MailOutcome result = mail_core_draft_delete(actor, q->mail_revision);
    if (result != MAIL_CORE_OK) {
        board_mail_failure(q, result, r);
        return;
    }
    strcpy(r->text, board_mail_text(q, MSG_MAIL_DRAFT_DELETED, "MAIL DRAFT DELETED\r\n"));
}

static void prepare_mail_editor(const BoardRequest *q, BoardResult *r, const MailActor *actor) {
    MailCompose compose;
    uint32_t reply = q->action == 'Q' ? q->number : 0;
    if (!resolve_mail_target(q, r, actor, reply, &compose)) {
        return;
    }
    r->mail_to = compose.to;
    r->mail_parent = compose.parent;
    strcpy(r->draft_title, compose.title);
    snprintf(r->text, sizeof(r->text), "%s",
             board_mail_text(q, MSG_MAIL_EDIT, "MAIL EDIT end with . or /CANCEL\r\n"));
}

static void list_mail_messages(const BoardRequest *q, BoardResult *r, const MailActor *actor) {
    uint64_t since = 0;
    if (q->number == MAIL_LIST_NEWS && !board_request_since(q, &since)) {
        board_mail_failure(q, MAIL_CORE_UNAVAILABLE, r);
        return;
    }
    MailQuery query = {(MailListMode)q->number, q->cursor, q->title, since, q->until};
    MailPage page;
    MailOutcome result = mail_core_list(actor, &query, &page);
    if (result != MAIL_CORE_OK) {
        board_mail_failure(q, result, r);
        return;
    }
    board_reply_mail_list(q, r, &page);
}

static void read_mail_message(const BoardRequest *q, BoardResult *r, const MailActor *actor,
                              MailReadMode mode) {
    uint32_t start = mode == MAIL_READ_SEQUENCE ? q->cursor : q->number;
    MailRead item;
    MailOutcome result = mail_core_read(actor, mode, start, !!q->descending, &item, r->draft_body,
                                        sizeof(r->draft_body));
    if (result != MAIL_CORE_OK) {
        board_mail_failure(q, result, r);
        return;
    }
    r->sequence = item.sequence;
    r->sequence_next = item.next;
    if (item.sequence && !item.message.id) {
        strcpy(r->text, "MAIL SCAN END\r\n");
        return;
    }
    if (mode == MAIL_READ_SEQUENCE) {
        r->mail_action = 'R';
    }
    r->mail_id = item.message.id;
    MailFileInfo files[MAIL_ATTACH_MAX];
    resolve_attachments(actor, &item.attachments, files);
    board_reply_mail_item(q, r, &item, files);
}

static void remove_mail_message(const BoardRequest *q, BoardResult *r, const MailActor *actor) {
    uint32_t id = q->number;
    MailOutcome result =
        q->action == 'K' ? mail_core_retract(actor, id) : mail_core_delete(actor, id);
    if (result != MAIL_CORE_OK) {
        board_mail_failure(q, result, r);
        return;
    }
    r->mail_deleted = id;
    snprintf(r->text, sizeof(r->text), board_mail_text(q, MSG_MAIL_DELETED, "MAIL DELETED %u\r\n"),
             id);
}

void board_mail_execute(const BoardRequest *q, BoardResult *r) {
    if (q->op == BOARD_MAIL_TRANSFER) {
        mail_transfer_execute(q, r);
        return;
    }
    /* Preserve the completion kind even on quota refusal so a failed send
     * returns to the editor with its unsent text and draft revision intact. */
    r->mail_action = q->action;
    MailActor actor = {q->user, q->user_epoch};
    if (mailbox_broken()) {
        board_mail_failure(q, MAIL_CORE_STORAGE, r);
        return;
    }
    if (q->mail_attachments.count > MAIL_ATTACH_MAX) {
        board_mail_failure(q, MAIL_CORE_UNAVAILABLE, r);
        return;
    }
    if (strchr("SWsw", q->action) && q->action) {
        write_mail(q, r, &actor);
        return;
    }
    switch (q->action) {
    case 'A':
        select_mail_attachment(q, r, &actor);
        return;
    case 'I':
        list_mail_files(q, r, &actor);
        return;
    case 'X':
        drop_mail_attachment(q, r, &actor);
        return;
    case 'U':
        execute_mail_notification(q, r);
        return;
    case 'F':
    case 'O':
        load_mail_draft(q, r, &actor);
        return;
    case 'C':
        delete_mail_draft(q, r, &actor);
        return;
    case 'B':
    case 'Q':
        prepare_mail_editor(q, r, &actor);
        return;
    case 'L':
        list_mail_messages(q, r, &actor);
        return;
    case 'R':
        read_mail_message(q, r, &actor, MAIL_READ_ID);
        return;
    case 'N':
        read_mail_message(q, r, &actor, MAIL_READ_UNREAD);
        return;
    case 'T':
        read_mail_message(q, r, &actor, MAIL_READ_LATEST);
        return;
    case 'f':
        read_mail_message(q, r, &actor, MAIL_READ_SEQUENCE);
        return;
    case 'D':
    case 'K':
        remove_mail_message(q, r, &actor);
        return;
    default:
        board_mail_failure(q, MAIL_CORE_UNAVAILABLE, r);
    }
}

void board_mail_sysop(const BoardRequest *q, BoardResult *r) {
    MailActor actor = {q->user, q->user_epoch};
    MailDelivery delivery;
    MailOutcome result = mail_core_sysop_send(&actor, q->title, q->body, &delivery);
    if (result != MAIL_CORE_OK) {
        if (result == MAIL_CORE_STORAGE || result == MAIL_CORE_UNAVAILABLE) {
            board_fail(r, "ERR mail storage or limit\r\n");
        } else {
            board_mail_failure(q, result, r);
        }
        return;
    }
    r->service_action = 'M';
    r->mail_delivery = delivery.recipient;
    r->mail_id = delivery.id;
    snprintf(r->text, sizeof(r->text), "SYSOP MAIL SENT %u\r\n", delivery.id);
}

void board_mail_resources(const BoardRequest *q, BoardResult *r) {
    MailActor actor = {q->user, q->user_epoch};
    if (q->action == 'M') {
        if (!board_feature_enabled("mail")) {
            board_fail(r, "ERR command\r\n");
            return;
        }
        MailOutcome result = mail_core_import(&actor, q->number);
        if (result != MAIL_CORE_OK) {
            board_mail_failure(q, result, r);
            return;
        }
        strcpy(r->text, "MAIL IMPORTED TO BUFFER\r\n");
        return;
    }
    if (q->action != 'B') {
        board_fail(r, "ERR command\r\n");
        return;
    }
    MailAttachments attachments;
    MailOutcome result = mail_core_attachment_batch(&actor, q->number, &attachments);
    if (result == MAIL_CORE_DISABLED) {
        strcpy(r->text, "MAIL ERROR unavailable\r\n");
        return;
    }
    if (result != MAIL_CORE_OK) {
        board_mail_failure(q, result, r);
        return;
    }
    r->feedback.mail_batch = 1;
    r->feedback.count = attachments.count;
    memcpy(r->feedback.ids, attachments.ids, attachments.count * sizeof(*attachments.ids));
    size_t n = (size_t)snprintf(r->text, sizeof(r->text), "MAILBATCH");
    for (unsigned i = 0; i < attachments.count; i++) {
        n += (size_t)snprintf(r->text + n, sizeof(r->text) - n, " %u", attachments.ids[i]);
    }
    snprintf(r->text + n, sizeof(r->text) - n, "\r\n");
}
