#define _POSIX_C_SOURCE 200809L
#include "mail_core.h"
#include "bounded_text.h"
#include "mail_repository.h"
#include "mailbox.h"
#include "mail_files.h"
#include "members.h"
#include "moderation.h"
#include "app_limits.h"
#include "runtime_limits.h"
#include "store_limits.h"
#include <string.h>

/** Guest identity is valid only on the SYSOP delivery path, with a zero epoch. */
static int actor_is_current(const MailActor *actor) {
    if (!actor->user) {
        return actor->epoch == 0;
    }
    return actor->user <= MEMBER_MAX && members_name(actor->user) &&
           !moderation_session_revoked(actor->user, actor->epoch);
}

/** Preserve the order of repository health, identity, feature and mailbox failures. */
static MailOutcome authorize_sender(const MailActor *actor, int allow_guest) {
    if (members_broken()) {
        return MAIL_CORE_MEMBER_STORAGE;
    }
    if (moderation_broken()) {
        return MAIL_CORE_MODERATION_STORAGE;
    }
    if (!actor || (!actor->user && !allow_guest)) {
        return MAIL_CORE_LOGIN_REQUIRED;
    }
    if (!actor_is_current(actor)) {
        return MAIL_CORE_REVOKED;
    }
    if (!mail_repository_enabled()) {
        return MAIL_CORE_DISABLED;
    }
    return mailbox_broken() ? MAIL_CORE_STORAGE : MAIL_CORE_OK;
}

static MailOutcome authorize(const MailActor *actor) {
    return authorize_sender(actor, 0);
}

/* Member operations clear the entire caller-owned result even on denial.
 * SYSOP delivery admits guests, and transfers own a second status output. */
static MailOutcome begin_member_result(const MailActor *actor, void *out, size_t size) {
    if (!out) {
        return MAIL_CORE_UNAVAILABLE;
    }
    memset(out, 0, size);
    return authorize(actor);
}

/* Draft inspection permits an absent body buffer. Clear a supplied
 * buffer even when the result is missing or authorization will fail. */
static void clear_body(char *body, size_t capacity) {
    if (body && capacity) {
        memset(body, 0, capacity);
    }
}

/* A failed copy invalidates metadata and text together. This does not
 * roll back a read mark already written to the mailbox. */
static MailOutcome finish_payload(MailOutcome result, void *out, size_t size, char *body,
                                  size_t capacity) {
    if (result != MAIL_CORE_OK) {
        memset(out, 0, size);
        clear_body(body, capacity);
    }
    return result;
}

static MailOutcome store_failure(void) {
    return mailbox_broken() ? MAIL_CORE_STORAGE : MAIL_CORE_UNAVAILABLE;
}

static int eligible_recipient(uint32_t id) {
    return id && id <= MEMBER_MAX && members_name(id) && !moderation_suspended(id);
}

/* Both new and resumed replies require an incoming message. Consume
 * this borrowed pointer before the next mailbox lookup. */
static const MailMessage *incoming_message(uint32_t user, uint32_t id) {
    const MailMessage *message = mailbox_get(id, user);
    return message && message->recipient == user ? message : NULL;
}

/* Only the SYSOP path may send as a guest. Select its destination
 * after authorization and content checks, before the first write. */
static MailOutcome sysop_recipient(uint32_t *recipient) {
    uint32_t count = members_count();
    if (count > MEMBER_MAX) {
        return MAIL_CORE_MEMBER_STORAGE;
    }
    for (uint32_t id = 1; id <= count; id++) {
        if (moderation_admin(id) && eligible_recipient(id)) {
            *recipient = id;
            return MAIL_CORE_OK;
        }
    }
    return MAIL_CORE_SYSOP_UNAVAILABLE;
}

/** A resumed reply still needs an incoming message from the draft recipient. */
static int reply_matches(uint32_t user, uint32_t id, uint32_t to) {
    if (!id) {
        return 1;
    }
    const MailMessage *message = incoming_message(user, id);
    return message && message->sender == to;
}

MailOutcome mail_core_prepare(const MailActor *actor, const char *login, uint32_t reply,
                              const char *title, MailCompose *out) {
    MailOutcome result = begin_member_result(actor, out, sizeof(*out));
    if (result != MAIL_CORE_OK) {
        return result;
    }
    char subject[81] = {0};
    if (!bounded_text_copy(subject, sizeof(subject), title) ||
        (!reply && (!bounded_text_fits(login, 32) || !*login))) {
        return MAIL_CORE_UNAVAILABLE;
    }
    uint32_t to = 0;
    uint32_t parent = 0;
    if (reply) {
        const MailMessage *message = incoming_message(actor->user, reply);
        if (!message) {
            return store_failure();
        }
        to = message->sender;
        parent = message->id;
        if (!*subject && !bounded_text_copy(subject, sizeof(subject), message->title)) {
            return MAIL_CORE_STORAGE;
        }
    } else {
        to = members_find(login);
    }
    if (!eligible_recipient(to)) {
        return MAIL_CORE_UNAVAILABLE;
    }
    out->to = to;
    out->parent = parent;
    memcpy(out->title, subject, sizeof(subject));
    return MAIL_CORE_OK;
}

/** Copy from the owned draft snapshot. Metadata is available for cleanup even
 * when resumption is denied. Only resumption may borrow the stored body. */
static MailOutcome copy_draft_payload(const MailMessage *draft, int resume, MailDraft *out,
                                      char *body, size_t capacity) {
    if (!bounded_text_copy(out->title, sizeof(out->title), draft->title) ||
        !bounded_text_copy(out->recipient, sizeof(out->recipient),
                           members_name(draft->recipient))) {
        return MAIL_CORE_STORAGE;
    }
    if (resume) {
        const char *value = mailbox_body(draft);
        if (mailbox_broken()) {
            return MAIL_CORE_STORAGE;
        }
        if (!bounded_text_copy(body, capacity, value)) {
            return MAIL_CORE_UNAVAILABLE;
        }
    }
    out->revision = draft->id;
    out->to = draft->recipient;
    out->parent = draft->parent;
    out->attachments = draft->attachments;
    return MAIL_CORE_OK;
}

MailOutcome mail_core_draft_get(const MailActor *actor, int resume, MailDraft *out, char *body,
                                size_t capacity) {
    clear_body(body, capacity);
    MailOutcome result = begin_member_result(actor, out, sizeof(*out));
    if (result != MAIL_CORE_OK) {
        return result;
    }
    if ((resume != 0 && resume != 1) || (resume && (!body || !capacity))) {
        return MAIL_CORE_UNAVAILABLE;
    }
    const MailMessage *stored = mailbox_draft(actor->user);
    if (!stored) {
        return store_failure();
    }
    /* mailbox_get/body may reuse storage caches; retain only this local copy. */
    MailMessage draft = *stored;
    if (draft.attachments.count > MAIL_ATTACH_MAX) {
        return MAIL_CORE_STORAGE;
    }
    if (resume && (!eligible_recipient(draft.recipient) ||
                   !reply_matches(actor->user, draft.parent, draft.recipient))) {
        return store_failure();
    }
    result = copy_draft_payload(&draft, resume, out, body, capacity);
    return finish_payload(result, out, sizeof(*out), body, capacity);
}

static int body_fits(const char *body) {
    return bounded_text_fits(body, (size_t)ln_limit("BODY", CONTENT_BODY));
}

/** Recheck attachment ownership for both save and send, before the first write. */
static MailOutcome validate_write(const MailActor *actor, const MailWrite *input) {
    MailOutcome result = authorize(actor);
    if (result != MAIL_CORE_OK) {
        return result;
    }
    if (!input || !bounded_text_fits(input->title, 80) || !input->body ||
        input->attachments.count > MAIL_ATTACH_MAX) {
        return MAIL_CORE_UNAVAILABLE;
    }
    if (!body_fits(input->body)) {
        return MAIL_CORE_BODY_LIMIT;
    }
    for (unsigned i = 0; i < input->attachments.count; i++) {
        if (!mail_files_owned(actor->user, input->attachments.ids[i])) {
            return MAIL_CORE_UNAVAILABLE;
        }
    }
    return MAIL_CORE_OK;
}

typedef enum { SAVE_DRAFT, SEND_MESSAGE } WriteMode;

/** Only delivery requires an eligible recipient. Keep the store's output private
 * until the write succeeds, then reclaim unused attachments before publishing it. */
static MailOutcome write_message(const MailActor *actor, const MailWrite *input, WriteMode mode,
                                 uint32_t *out) {
    if (!out) {
        return MAIL_CORE_UNAVAILABLE;
    }
    *out = 0;
    MailOutcome result = validate_write(actor, input);
    if (result != MAIL_CORE_OK) {
        return result;
    }
    uint32_t saved = 0;
    int ok;
    if (mode == SEND_MESSAGE) {
        if (!eligible_recipient(input->to)) {
            return MAIL_CORE_UNAVAILABLE;
        }
        ok = mailbox_send(actor->user, input->to, input->parent, input->title, input->body,
                          &input->attachments, input->revision, &saved);
    } else {
        ok = mailbox_save_draft(actor->user, input->to, input->parent, input->title, input->body,
                                &input->attachments, input->revision, &saved);
    }
    if (!ok) {
        return store_failure();
    }
    mail_files_cleanup();
    *out = saved;
    return MAIL_CORE_OK;
}

MailOutcome mail_core_draft_save(const MailActor *actor, const MailWrite *input,
                                 uint32_t *revision) {
    return write_message(actor, input, SAVE_DRAFT, revision);
}

MailOutcome mail_core_draft_delete(const MailActor *actor, uint32_t revision) {
    MailOutcome result = authorize(actor);
    if (result != MAIL_CORE_OK) {
        return result;
    }
    if (!mailbox_delete_draft(actor->user, revision)) {
        return store_failure();
    }
    mail_files_cleanup();
    return MAIL_CORE_OK;
}

MailOutcome mail_core_send(const MailActor *actor, const MailWrite *input, uint32_t *id) {
    return write_message(actor, input, SEND_MESSAGE, id);
}

/** The serialized worker checks visibility and removal policy in the same request.
 * Both operations use the same durable deletion and attachment cleanup.
 */
static MailOutcome remove_message(const MailActor *actor, uint32_t id, int retract) {
    MailOutcome result = authorize(actor);
    if (result != MAIL_CORE_OK) {
        return result;
    }
    const MailMessage *message = mailbox_get(id, actor->user);
    if (!message || (retract && (message->sender != actor->user || message->read))) {
        return store_failure();
    }
    if (!mailbox_remove(id, actor->user)) {
        return MAIL_CORE_STORAGE;
    }
    mail_files_cleanup();
    return MAIL_CORE_OK;
}

MailOutcome mail_core_delete(const MailActor *actor, uint32_t id) {
    return remove_message(actor, id, 0);
}

MailOutcome mail_core_retract(const MailActor *actor, uint32_t id) {
    return remove_message(actor, id, 1);
}

/* Keep the order of the remaining selection. Removing a stale reference
 * does not require ownership of a file that may no longer exist. */
static void detach_file(MailAttachments *selection, uint32_t id) {
    uint32_t retained = 0;
    for (uint32_t i = 0; i < selection->count; i++) {
        if (selection->ids[i] != id) {
            selection->ids[retained++] = selection->ids[i];
        }
    }
    selection->count = retained;
}

MailOutcome mail_core_attachment_select(const MailActor *actor, const MailAttachments *current,
                                        uint32_t id, int detach, MailAttachments *out) {
    MailOutcome result = begin_member_result(actor, out, sizeof(*out));
    if (result != MAIL_CORE_OK) {
        return result;
    }
    if (!current || current->count > MAIL_ATTACH_MAX || (detach != 0 && detach != 1)) {
        return MAIL_CORE_UNAVAILABLE;
    }
    if (!detach && id && !mail_files_owned(actor->user, id)) {
        return MAIL_CORE_UNAVAILABLE;
    }
    MailAttachments selected = *current;
    if (detach) {
        detach_file(&selected, id);
    } else if (!id) {
        memset(&selected, 0, sizeof(selected));
    } else if (!mail_has(&selected, id)) {
        if (selected.count == MAIL_ATTACH_MAX) {
            return MAIL_CORE_UNAVAILABLE;
        }
        selected.ids[selected.count++] = id;
    }
    *out = selected;
    return MAIL_CORE_OK;
}

MailOutcome mail_core_attachment_drop(const MailActor *actor, uint32_t id) {
    MailOutcome result = authorize(actor);
    if (result != MAIL_CORE_OK) {
        return result;
    }
    return mail_files_drop(actor->user, id) ? MAIL_CORE_OK : MAIL_CORE_UNAVAILABLE;
}

/** Copy names into the result. The guest sender label is part of the existing wire format. */
static MailOutcome copy_summary(const MailMessage *message, MailSummary *out) {
    if (!bounded_text_copy(out->from, sizeof(out->from),
                           message->sender ? members_name(message->sender) : "guest") ||
        !bounded_text_copy(out->to, sizeof(out->to), members_name(message->recipient)) ||
        !bounded_text_copy(out->title, sizeof(out->title), message->title)) {
        return MAIL_CORE_STORAGE;
    }
    out->id = message->id;
    out->sender = message->sender;
    out->recipient = message->recipient;
    out->parent = message->parent;
    out->time = message->time;
    out->read = message->read;
    return MAIL_CORE_OK;
}

/**
 * @brief Borrow a delivered message body for immediate use before the next mailbox read.
 * @pre The caller holds a participant-visible message snapshot.
 * @return NULL on storage failure or missing data. A valid empty body is not a failure.
 * Draft resumption distinguishes missing data from a broken mailbox and reads separately.
 */
static const char *delivered_body(const MailMessage *message) {
    const char *body = mailbox_body(message);
    return mailbox_broken() ? NULL : body;
}

/** Only apply filters to an already participant-visible snapshot. Search still has to
 * verify the body for a title hit. A failed body read invalidates the entire page.
 */
static MailOutcome matches_query(const MailQuery *query, uint32_t user, const MailMessage *message,
                                 int *matches) {
    switch (query->mode) {
    case MAIL_LIST_ALL:
        *matches = 1;
        break;
    case MAIL_LIST_SENT:
        *matches = message->sender == user;
        break;
    case MAIL_LIST_UNREAD:
        *matches = message->recipient == user && !message->read;
        break;
    case MAIL_LIST_INBOX:
        *matches = message->recipient == user;
        break;
    case MAIL_LIST_NEWS:
        *matches = message->recipient == user && message->time >= query->since &&
                   (!query->until || message->time <= query->until);
        break;
    case MAIL_LIST_SEARCH: {
        const char *body = delivered_body(message);
        if (!body) {
            return MAIL_CORE_BODY_STORAGE;
        }
        *matches = strstr(body, query->query) || strstr(message->title, query->query);
        break;
    }
    default:
        return MAIL_CORE_UNAVAILABLE;
    }
    return MAIL_CORE_OK;
}

/** Scan past the last emitted row to find the next actual match. The cursor is exclusive.
 * @pre Query, actor and total have been checked and the page is empty.
 * @post The caller must discard partial results on failure, including lookahead errors.
 */
static MailOutcome collect_page(uint32_t user, const MailQuery *query, uint32_t total,
                                MailPage *page) {
    page->unread = mailbox_unread(user);
    for (uint32_t id = query->cursor + 1; id <= total; id++) {
        if (query->mode == MAIL_LIST_SEARCH) {
            uint32_t candidate = mailbox_search_next(id, query->query);
            if (!candidate) {
                break;
            }
            if (candidate < id || candidate > total) {
                return MAIL_CORE_STORAGE;
            }
            id = candidate;
        }
        const MailMessage *stored = mailbox_get(id, user);
        if (!stored) {
            continue;
        }
        MailMessage message = *stored;
        int matches = 0;
        MailOutcome result = matches_query(query, user, &message, &matches);
        if (result != MAIL_CORE_OK) {
            return result;
        }
        if (!matches) {
            continue;
        }
        if (page->count == sizeof(page->rows) / sizeof(page->rows[0])) {
            page->next = id - 1;
            break;
        }
        result = copy_summary(&message, &page->rows[page->count]);
        if (result != MAIL_CORE_OK) {
            return result;
        }
        page->count++;
    }
    return mailbox_broken() ? MAIL_CORE_STORAGE : MAIL_CORE_OK;
}

MailOutcome mail_core_list(const MailActor *actor, const MailQuery *query, MailPage *out) {
    MailOutcome result = begin_member_result(actor, out, sizeof(*out));
    if (result != MAIL_CORE_OK) {
        return result;
    }
    if (!query || query->mode < MAIL_LIST_ALL || query->mode > MAIL_LIST_NEWS ||
        query->cursor > CONTENT_ID_MAX ||
        (query->mode == MAIL_LIST_SEARCH && !mail_filter_text_valid(query->query))) {
        return MAIL_CORE_UNAVAILABLE;
    }
    uint32_t total = mailbox_count();
    if (total > CONTENT_ID_MAX) {
        return MAIL_CORE_STORAGE;
    }
    result = collect_page(actor->user, query, total, out);
    if (result != MAIL_CORE_OK) {
        memset(out, 0, sizeof(*out));
    }
    return result;
}

/** Select by ascending ID. Latest includes sent mail, unread includes only incoming mail.
 * A zero result is passed through the ordinary lookup and storage error mapping.
 */
static uint32_t select_latest_or_unread(uint32_t user, MailReadMode mode, uint32_t total) {
    uint32_t latest = 0;
    for (uint32_t id = 1; id <= total; id++) {
        const MailMessage *message = mailbox_get(id, user);
        if (!message) {
            continue;
        }
        if (mode == MAIL_READ_LATEST) {
            latest = id;
        } else if (!message->read && message->recipient == user) {
            return id;
        }
    }
    return latest;
}

/* Called only for an ID in 1..total. The continuation must advance
 * in the same direction as the scan past an inaccessible message. */
static uint32_t sequence_next(uint32_t id, uint32_t total, int descending) {
    if (descending) {
        return id - 1;
    }
    return id < total ? id + 1 : 0;
}

/** Sequence start is inclusive. Only a descending scan clamps a position past the end. */
static uint32_t sequence_id(uint32_t user, uint32_t start, uint32_t total, int descending) {
    uint32_t id = descending && start > total ? total : start;
    while (id && id <= total) {
        if (mailbox_get(id, user)) {
            return id;
        }
        id = sequence_next(id, total, descending);
    }
    return 0;
}

/** Check the caller's buffer before the durable mark and refresh the row after it.
 * @warning Marking invalidates borrowed storage. A failed refresh cannot undo the mark.
 */
static MailOutcome mark_and_refresh(uint32_t user, uint32_t id, size_t capacity, MailMessage *out) {
    const MailMessage *stored = mailbox_get(id, user);
    if (!stored) {
        return store_failure();
    }
    if (stored->attachments.count > MAIL_ATTACH_MAX || stored->body_size > CONTENT_BODY) {
        return MAIL_CORE_STORAGE;
    }
    if ((size_t)stored->body_size >= capacity) {
        return MAIL_CORE_UNAVAILABLE;
    }
    if (!mailbox_mark(id, user)) {
        return MAIL_CORE_STORAGE;
    }
    stored = mailbox_get(id, user);
    if (!stored) {
        return MAIL_CORE_STORAGE;
    }
    *out = *stored;
    return MAIL_CORE_OK;
}

/** Resolve only the starting ID. Zero ends a sequence, but for every other
 * mode the ordinary participant lookup must still decide the outcome. */
static uint32_t read_target(uint32_t user, MailReadMode mode, uint32_t start, uint32_t total,
                            int descending) {
    if (mode == MAIL_READ_SEQUENCE) {
        return sequence_id(user, start, total, descending);
    }
    if (mode == MAIL_READ_UNREAD || mode == MAIL_READ_LATEST) {
        return select_latest_or_unread(user, mode, total);
    }
    return start;
}

/** Copy a refreshed snapshot and consume the borrowed body immediately.
 * The caller discards all partial output on failure, without undoing the mark. */
static MailOutcome copy_read_payload(const MailMessage *message, MailRead *out, char *body,
                                     size_t capacity) {
    MailOutcome result = copy_summary(message, &out->message);
    if (result != MAIL_CORE_OK) {
        return result;
    }
    const char *value = delivered_body(message);
    if (!value) {
        return MAIL_CORE_BODY_STORAGE;
    }
    if (!bounded_text_copy(body, capacity, value)) {
        return MAIL_CORE_STORAGE;
    }
    out->attachments = message->attachments;
    return MAIL_CORE_OK;
}

MailOutcome mail_core_read(const MailActor *actor, MailReadMode mode, uint32_t start,
                           int descending, MailRead *out, char *body, size_t capacity) {
    clear_body(body, capacity);
    MailOutcome result = begin_member_result(actor, out, sizeof(*out));
    if (result != MAIL_CORE_OK) {
        return result;
    }
    if (mode < MAIL_READ_ID || mode > MAIL_READ_SEQUENCE || (descending != 0 && descending != 1) ||
        !body || !capacity) {
        return MAIL_CORE_UNAVAILABLE;
    }
    uint32_t total = mailbox_count();
    if (total > CONTENT_ID_MAX) {
        return MAIL_CORE_STORAGE;
    }
    uint32_t id = read_target(actor->user, mode, start, total, descending);
    if (mode == MAIL_READ_SEQUENCE && !id) {
        if (mailbox_broken()) {
            return MAIL_CORE_STORAGE;
        }
        out->sequence = 1;
        return MAIL_CORE_OK;
    }
    MailMessage message;
    result = mark_and_refresh(actor->user, id, capacity, &message);
    if (result != MAIL_CORE_OK) {
        return result;
    }
    result = copy_read_payload(&message, out, body, capacity);
    if (result == MAIL_CORE_OK && mode == MAIL_READ_SEQUENCE) {
        out->sequence = 1;
        out->next = sequence_next(id, total, descending);
    }
    return finish_payload(result, out, sizeof(*out), body, capacity);
}

MailOutcome mail_core_files(const MailActor *actor, uint32_t cursor, MailFilePage *out) {
    MailOutcome result = begin_member_result(actor, out, sizeof(*out));
    if (result != MAIL_CORE_OK) {
        return result;
    }
    MailFilePage page = {0};
    if (!mail_files_page(actor->user, cursor, &page)) {
        return MAIL_CORE_STORAGE;
    }
    if (page.count > sizeof(page.rows) / sizeof(page.rows[0])) {
        return MAIL_CORE_STORAGE;
    }
    for (unsigned i = 0; i < page.count; i++) {
        if (!bounded_text_fits(page.rows[i].name, sizeof(page.rows[i].name) - 1)) {
            return MAIL_CORE_STORAGE;
        }
    }
    *out = page;
    return MAIL_CORE_OK;
}

MailOutcome mail_core_attachment_info(const MailActor *actor, uint32_t id, MailFileInfo *out) {
    MailOutcome result = begin_member_result(actor, out, sizeof(*out));
    if (result != MAIL_CORE_OK) {
        return result;
    }
    MailFileInfo info = {0};
    if (!id || !mail_files_info(actor->user, id, &info)) {
        return store_failure();
    }
    if (info.id != id || !bounded_text_fits(info.name, sizeof(info.name) - 1)) {
        return MAIL_CORE_STORAGE;
    }
    *out = info;
    return MAIL_CORE_OK;
}

MailOutcome mail_core_attachment_batch(const MailActor *actor, uint32_t id, MailAttachments *out) {
    MailOutcome result = begin_member_result(actor, out, sizeof(*out));
    if (result != MAIL_CORE_OK) {
        return result;
    }
    const MailMessage *message = mailbox_get(id, actor->user);
    if (!message || !message->attachments.count) {
        return store_failure();
    }
    if (message->attachments.count > MAIL_ATTACH_MAX) {
        return MAIL_CORE_STORAGE;
    }
    *out = message->attachments;
    return MAIL_CORE_OK;
}

MailOutcome mail_core_import(const MailActor *actor, uint32_t id) {
    MailOutcome result = authorize(actor);
    if (result != MAIL_CORE_OK) {
        return result;
    }
    const MailMessage *stored = mailbox_get(id, actor->user);
    if (!stored) {
        return store_failure();
    }
    MailMessage message = *stored;
    const char *body = delivered_body(&message);
    if (!body || !bounded_text_fits(body, CONTENT_BODY)) {
        return MAIL_CORE_BODY_STORAGE;
    }
    return mail_repository_buffer_save(actor->user, body) ? MAIL_CORE_OK : MAIL_CORE_BUFFER_STORAGE;
}

MailOutcome mail_core_sysop_send(const MailActor *actor, const char *title, const char *body,
                                 MailDelivery *out) {
    if (!out) {
        return MAIL_CORE_UNAVAILABLE;
    }
    memset(out, 0, sizeof(*out));
    MailOutcome result = authorize_sender(actor, 1);
    if (result != MAIL_CORE_OK) {
        return result;
    }
    if (!bounded_text_fits(title, 80) || !*title || !body || !*body) {
        return MAIL_CORE_UNAVAILABLE;
    }
    if (!body_fits(body)) {
        return MAIL_CORE_BODY_LIMIT;
    }
    uint32_t to;
    result = sysop_recipient(&to);
    if (result != MAIL_CORE_OK) {
        return result;
    }
    uint32_t id = 0;
    if (!mailbox_send(actor->user, to, 0, title, body, NULL, 0, &id)) {
        return store_failure();
    }
    out->id = id;
    out->recipient = to;
    return MAIL_CORE_OK;
}

MailOutcome mail_core_notice(const MailActor *actor, MailNotice *out) {
    MailOutcome result = begin_member_result(actor, out, sizeof(*out));
    if (result != MAIL_CORE_OK) {
        return result;
    }
    unsigned unread = mailbox_unread(actor->user);
    if (mailbox_broken()) {
        return MAIL_CORE_STORAGE;
    }
    const MailMessage *draft = mailbox_draft(actor->user);
    if (mailbox_broken()) {
        return MAIL_CORE_STORAGE;
    }
    out->unread = unread;
    out->draft_revision = draft ? draft->id : 0;
    return MAIL_CORE_OK;
}

/** Mail transfers have no public vault category. Only a write requires nonzero bytes. */
static int valid_transfer(const TransferRequest *request) {
    if (!request || request->operation < TRANSFER_INFO || request->operation > TRANSFER_CHECK) {
        return 0;
    }
    if (request->operation == TRANSFER_CHECK || request->operation == TRANSFER_START) {
        if (!bounded_text_fits(request->category, sizeof(request->category) - 1) ||
            *request->category) {
            return 0;
        }
        return request->operation == TRANSFER_CHECK ||
               (request->size <= VAULT_MAX_BYTES && bounded_text_fits(request->name, 100) &&
                *request->name && bounded_text_fits(request->description, 240));
    }
    if (!request->id || request->id > VAULT_ID_MAX) {
        return 0;
    }
    if (request->operation == TRANSFER_READ || request->operation == TRANSFER_WRITE) {
        return request->offset <= VAULT_MAX_BYTES && request->count <= VAULT_BLOCK &&
               (request->operation != TRANSFER_WRITE || request->count);
    }
    return 1;
}

MailOutcome mail_core_transfer(const MailActor *actor, const TransferRequest *request,
                               TransferReply *out, VaultResult *status) {
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (status) {
        *status = VAULT_DENIED;
    }
    if (!out || !status) {
        return MAIL_CORE_UNAVAILABLE;
    }
    MailOutcome result = authorize(actor);
    if (result != MAIL_CORE_OK) {
        return result;
    }
    *status = VAULT_INVALID;
    if (!valid_transfer(request)) {
        return MAIL_CORE_OK;
    }
    *status = mail_files_execute(actor->user, request, out);
    if (*status == VAULT_OK && request->operation == TRANSFER_READ && out->count > VAULT_BLOCK) {
        *status = VAULT_STORAGE;
    }
    if (*status != VAULT_OK) {
        memset(out, 0, sizeof(*out));
    }
    return MAIL_CORE_OK;
}
