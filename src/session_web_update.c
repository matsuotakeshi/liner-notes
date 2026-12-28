#define _POSIX_C_SOURCE 200809L
#include "app_limits.h"
#include "session_internal.h"
#include "session_batch_request.h"
#include "decimal_input.h"
#include "hex_lower.h"
#include "session_policy_core.h"
#include "utf8_plain.h"
#include "chat.h"
#include "member_fields.h"
#include "member_removal.h"
#include "member_login.h"
#include "runtime_limits.h"
#include "terminal_limits.h"
#include "content_limits.h"
#include "vault_commands.h"
#include "vault_types.h"
#include "batch_core.h"
#include <openssl/crypto.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void update_reply(Session *s, const char *nonce, const char *text, int ok, uint32_t id,
                         uint32_t revision, int audit_failed) {
    size_t size = strlen(text);
    char *record = malloc(128 + 2 * size);
    if (!record) {
        session_abort(s);
        return;
    }
    size_t used = (size_t)sprintf(record, "CONNECTOR UPDATE %s %d %u %u %d ", nonce, ok, id,
                                  revision, !!audit_failed);
    used += hex_lower_encode(record + used, (const unsigned char *)text, size);
    memcpy(record + used, "\r\n", 3);
    session_impl_queue_text(s, record);
    free(record);
}

static int number(const char *value, uint32_t *out) {
    if (!strcmp(value, "0")) {
        *out = 0;
        return 1;
    }
    return session_impl_audit_number(value, out);
}

static int decode(const char *hex, char *out, size_t capacity) {
    size_t limit = strlen(hex);
    if (limit % 2 || limit / 2 >= capacity) {
        return 0;
    }
    for (size_t i = 0; i < limit; i += 2) {
        int byte = hex_lower_decode_byte(hex + i);
        /* UPDATE fields are strings. A decoded NUL cannot terminate one early. */
        if (byte <= 0) {
            return 0;
        }
        out[i / 2] = (char)byte;
    }
    out[limit / 2] = 0;
    return 1;
}

/** The Web connector requires complete CRLF lines, including the last one.
 * Enforce the byte limit on each line without counting its terminator. */
static int text_valid(const char *text, int multiline) {
    size_t maximum = (size_t)ln_limit("INPUT", INPUT_LINE_MAX);
    if (!multiline) {
        size_t length = strlen(text);
        return length <= maximum && utf8_plain_valid(text, length, UTF8_SINGLE_LINE);
    }
    while (*text) {
        const char *end = strchr(text, '\r');
        if (!end || end[1] != '\n') {
            return 0;
        }
        size_t length = (size_t)(end - text);
        if (length > maximum || !utf8_plain_valid(text, length, UTF8_SINGLE_LINE)) {
            return 0;
        }
        text = end + 2;
    }
    return 1;
}

/** Read one intact UPDATE field. Publish the ordered IDs only after the last
 * item passes validation. The mail worker checks file ownership. */
static int attachments(const char *csv, MailAttachments *out) {
    MailAttachments items = {0};
    if (!*csv) {
        *out = items;
        return 1;
    }
    while (items.count < MAIL_ATTACH_MAX) {
        uint32_t id;
        const char *end = decimal_prefix(csv, 1, VAULT_ID_MAX, &id);
        if (!end || (*end && *end != ',') || mail_has(&items, id)) {
            return 0;
        }
        items.ids[items.count++] = id;
        if (!*end) {
            *out = items;
            return 1;
        }
        csv = end + 1;
    }
    return 0;
}

static int conference_action(OperationRequest *q, const char *kind, uint32_t room,
                             uint32_t cursor) {
    ConferenceRequest *request = &q->conference;
    size_t length = strlen(q->body);
    if (!strncmp(kind, "topic.", 6)) {
        if (room)
            return 0;
        if (!strcmp(kind, "topic.post")) {
            if (cursor || !length || length > CONFERENCE_TEXT)
                return 0;
            request->action = TOPIC_POST;
            memcpy(request->text, q->body, length + 1);
        } else {
            if (!cursor || length)
                return 0;
            if (!strcmp(kind, "topic.seen"))
                request->action = TOPIC_SEEN;
            else if (!strcmp(kind, "topic.delete"))
                request->action = TOPIC_DELETE;
            else
                return 0;
        }
    } else if (!strcmp(kind, "conference.seen")) {
        if (!cursor || length)
            return 0;
        request->action = CONFERENCE_SEEN;
    } else {
        if (!room || cursor || !length || length > CONFERENCE_TEXT)
            return 0;
        if (!strcmp(kind, "conference.post"))
            request->action = CONFERENCE_POST;
        else if (!strcmp(kind, "conference.create"))
            request->action = CONFERENCE_CREATE;
        else
            return 0;
        memcpy(request->text, q->body, length + 1);
    }
    request->room = room;
    request->cursor = cursor;
    q->op = BOARD_CONFERENCE;
    return 1;
}

static int switch_value(const char *value) {
    if (!strcmp(value, "ON"))
        return 1;
    if (!strcmp(value, "OFF"))
        return 0;
    return -1;
}

/* Target numbers are arguments only. Actor, epoch and grants come from Core. */
typedef struct {
    const char *name;
    char op;
    int action;
    int confirm;
    int secondary;
    size_t limit;
} WebAction;

enum { WEB_GROUP_MAX = 100, WEB_LEVEL_MAX = 5 };

static const WebAction actions[] = {
    {"board.seen", 's', 0, 0, 0, 0},
    {"board.unseen", 'u', 0, 0, 0, 0},
    {"board.retitle", 'Z', EXTRA_RETITLE, 0, 0, BOARD_TITLE},
    {"board.withdraw", 'Z', EXTRA_WITHDRAW, 1, 0, 0},
    {"board.draft_delete", 'X', 0, 1, 0, 0},
    {"board.get", '(', 'G', 0, 0, 0},
    {"admin.hide", 'h', 0, 1, 0, 0},
    {"admin.restore", 'r', 0, 1, 0, 0},
    {"admin.author", '}', 'o', 1, 1, 0},
    {"admin.move", '(', 'M', 1, 1, 0},
    {"admin.move_branch", '(', 'B', 1, 1, 0},
    {"admin.board_delete", '(', 'D', 1, 0, 0},
    {"admin.board_delete_tree", '}', 'D', 1, 0, 0},
    {"admin.board_guest", '}', 'p', 0, 0, 3},
    {"admin.sigop_group", '}', 'G', 1, 1, 0},
    {"admin.board_set", '!', 'b', 0, 0, 1023},
    {"admin.board_options", '(', 'O', 0, 0, 120},
    {"admin.board_pass_clear", '(', 'C', 1, 0, 0},
    {"admin.board_group", '}', 'g', 1, 1, 3},
    {"admin.sigop", '!', 's', 1, 0, 10},
    {"admin.approve", '%', 'A', 1, 0, 0},
    {"admin.level", '%', 'L', 1, 0, 1},
    {"admin.group", '%', 'G', 0, 1, 0},
    {"admin.ungroup", '%', 'D', 1, 1, 0},
    {"admin.group_move", ')', 'G', 1, 1, 0},
    {"admin.reject", BOARD_MEMBER_LIFECYCLE, MEMBER_REJECT, 1, 0, 0},
    {"admin.application_delete", BOARD_MEMBER_LIFECYCLE, MEMBER_DELETE_APPLICATION, 1, 0, 0},
    {"admin.delete_user", BOARD_MEMBER_LIFECYCLE, MEMBER_DELETE, 1, 0, 0},
    {"admin.suspend", 'x', 0, 1, 0, 0},
    {"admin.resume", 'y', 0, 1, 0, 0},
    {"mail.delete", 'm', 'D', 1, 0, 0},
    {"mail.draft_delete", 'm', 'C', 1, 0, 0},
    {"mail.get", '}', 'M', 0, 0, 0},
    {"mail.drop", 'm', 'X', 1, 0, 0},
    {"mail.notify", 'm', 'U', 0, 0, 3},
    {"file.desc", 'Y', VAULT_CMD_DESCRIPTION, 0, 0, VAULT_DESCRIPTION_BYTES},
    {"file.rename", 'Y', VAULT_CMD_RENAME, 0, 0, VAULT_NAME_BYTES},
    {"file.category", 'Y', VAULT_CMD_CATEGORY, 0, 0, VAULT_CATEGORY_BYTES},
    {"file.ascii", 'Y', VAULT_CMD_ASCII, 0, 0, 3},
    {"file.copy", 'Y', VAULT_CMD_COPY, 0, 0, VAULT_CATEGORY_BYTES},
    {"file.delete", 'Y', VAULT_CMD_DELETE, 1, 0, 0},
    {"file.hide", 'Y', VAULT_CMD_HIDE, 1, 0, 0},
    {"file.restore", 'Y', VAULT_CMD_RESTORE, 1, 0, 0},
    {"admin.file_owner", 'Y', VAULT_CMD_OWNER, 1, 1, 0},
    {"admin.file_name", 'Y', VAULT_CMD_BOARDNAME, 0, 0, VAULT_BOARD_DISPLAY_BYTES},
    {"admin.file_board", 'Y', VAULT_CMD_BOARDSET, 0, 0, 255},
    {"admin.file_options", 'Y', VAULT_CMD_OPTIONS, 0, 0, 110},
    {"admin.file_pass_clear", 'Y', VAULT_CMD_PASSWORD, 1, 0, 0},
    {"admin.file_sigop", 'Y', VAULT_CMD_BOARDSIGOP, 1, 0, 10},
    {"profile.set", ')', 'F', 0, 0, 320},
    {"profile.visibility", ')', 'V', 0, 0, 8},
    {"admin.profile", ')', 'A', 0, 0, 320},
    {"profile.handle", 'Z', EXTRA_HANDLE, 0, 0, BOARD_TITLE},
    {"admin.application_set", '}', 'a', 0, 0, 320},
    {"settings.buffer_clear", ')', 'C', 1, 0, 0},
    {"settings.save", BOARD_PREFERENCES, 1, 0, 0, 0},
};

/** Pack a previously bounded path and value using the worker's path|value format. */
static void prefix_path(OperationRequest *q, const char *path, size_t length, size_t size) {
    memmove(q->body + length + 1, q->body, size + 1);
    memcpy(q->body, path, length);
    q->body[length] = '|';
}

static int vault_board_action(OperationRequest *q, size_t size) {
    size_t prefix = strlen(q->title);
    if (q->number || !prefix || prefix > VAULT_CATEGORY_BYTES || strchr(q->title, '|') ||
        !text_valid(q->title, 0)) {
        return 0;
    }
    if (q->action == VAULT_CMD_BOARDSIGOP) {
        return number(q->body, &q->cursor) && q->cursor <= MEMBER_MAX;
    }
    prefix_path(q, q->title, prefix, size);
    return 1;
}

/** Resolve profile fields separately from application-only notes. Only keys are folded. */
static int profile_action(OperationRequest *q, uint32_t id) {
    int application = q->op == '}';
    int needs_member = application || q->action == 'A';
    if (needs_member != !!id || id > MEMBER_MAX) {
        return 0;
    }
    for (char *p = q->title; *p; p++) {
        if (*p >= 'a' && *p <= 'z') {
            *p -= 'a' - 'A';
        }
    }
    int field = profile_field(q->title);
    if (field < 0) {
        return application && (!strcmp(q->title, "FROMBBS") || !strcmp(q->title, "SYSOPNOTE"));
    }
    if (application) {
        q->op = ')';
        q->action = 'A';
    }
    q->number = (uint32_t)field;
    q->cursor = id;
    if (q->action != 'V') {
        return 1;
    }
    return profile_visibility_parse(q->body, PROFILE_UPPER, &q->cursor);
}

/** Draft revisions use the full uint32_t range. Content IDs reserve the high bit. */
static int action_target_valid(const OperationRequest *q, uint32_t id, uint32_t arg) {
    if (q->op == BOARD_PREFERENCES || (q->op == ')' && q->action == 'C') ||
        (q->op == 'Z' && q->action == EXTRA_HANDLE) || (q->op == 'm' && q->action == 'U')) {
        return !id;
    }
    int revision = q->op == 'X' || (q->op == 'm' && q->action == 'C');
    if (!id || (!revision && id > CONTENT_ID_MAX)) {
        return 0;
    }
    if (strchr("%xy{", q->op) && id > MEMBER_MAX) {
        return 0;
    }
    if (q->op == ')' && q->action == 'G') {
        return id <= WEB_GROUP_MAX && arg <= WEB_GROUP_MAX;
    }
    if ((q->op == '%' && strchr("GD", q->action)) || (q->op == '}' && q->action == 'G')) {
        return arg <= WEB_GROUP_MAX;
    }
    return 1;
}

static int action_value(OperationRequest *q, uint32_t id, uint32_t arg, size_t size) {
    if (q->op == '%' && q->action == 'L') {
        return number(q->body, &q->cursor) && q->cursor <= WEB_LEVEL_MAX;
    }
    if (q->op == '}' && q->action == 'p') {
        int on = switch_value(q->body);
        if (on < 0) {
            return 0;
        }
        q->cursor = (uint32_t)on;
    }
    if (q->op == '}' && q->action == 'g') {
        return arg <= WEB_GROUP_MAX && number(q->body, &q->audit_actor) && q->audit_actor &&
               q->audit_actor <= WEB_GROUP_MAX;
    }
    if (q->op == '!' && q->action == 's') {
        return number(q->body, &q->cursor) && q->cursor <= MEMBER_MAX;
    }
    if (q->op == 'Y' && !size &&
        (q->action == VAULT_CMD_CATEGORY || q->action == VAULT_CMD_COPY ||
         q->action == VAULT_CMD_RENAME)) {
        return 0;
    }
    if (q->op == 'X') {
        q->cursor = id;
    }
    if (q->op == '(' && (q->action == 'M' || q->action == 'B')) {
        q->number = q->board;
        q->cursor = id;
        q->audit_article = arg;
    }
    if (q->op == 'm' && q->action == 'C') {
        q->mail_revision = id;
    }
    if (q->op == 'm' && q->action == 'U') {
        int on = switch_value(q->body);
        if (on < 0) {
            return 0;
        }
        q->number = on ? 1 : 2;
    }
    if (q->op == 'Z') {
        if (q->action == EXTRA_WITHDRAW) {
            q->cursor = 1;
        } else {
            if (q->action == EXTRA_RETITLE && !size) {
                return 0;
            }
            strcpy(q->title, q->body);
        }
    }
    return 1;
}

static const WebAction *lookup_action(const char *kind) {
    for (size_t i = 0; i < sizeof(actions) / sizeof(*actions); i++) {
        if (!strcmp(kind, actions[i].name)) {
            return &actions[i];
        }
    }
    return NULL;
}

static int form_action(OperationRequest *q, const WebAction *form, uint32_t id, uint32_t arg,
                       int confirmed) {
    size_t size = strlen(q->body);
    if (size > form->limit || !text_valid(q->body, 0) || confirmed != form->confirm ||
        !!arg != form->secondary) {
        return 0;
    }
    q->op = form->op;
    q->action = form->action;
    q->number = id;
    q->cursor = arg;
    if (q->op == 'Y' && (q->action == VAULT_CMD_BOARDNAME || q->action == VAULT_CMD_OPTIONS ||
                         q->action == VAULT_CMD_PASSWORD || q->action == VAULT_CMD_BOARDSIGOP)) {
        return vault_board_action(q, size);
    }
    if ((q->op == ')' && strchr("FVA", q->action)) || (q->op == '}' && q->action == 'a')) {
        return profile_action(q, id);
    }
    if (*q->title) {
        return 0;
    }
    if ((q->op == '!' && q->action == 'b') || (q->op == 'Y' && q->action == VAULT_CMD_BOARDSET)) {
        return !id && size != 0;
    }
    return action_target_valid(q, id, arg) && action_value(q, id, arg, size);
}

static int article(OperationRequest *q, uint32_t board, uint32_t parent, uint32_t revision,
                   int draft) {
    if (q->mail_attachments.count || !board || parent > CONTENT_ID_MAX)
        return 0;
    q->board = board;
    q->number = parent;
    q->cursor = revision;
    q->op = draft ? 'w' : 'P';
    q->action = 'b';
    return 1;
}

/** Resume from the session's editor target and revisions. Only submit_update
 * may request editor completion, and only once the queue accepts the request. */
static int resume_editor(const SessionRtbbsState *ui, uint32_t board, OperationRequest *q,
                         int draft) {
    const OperationRequest *saved = &ui->editor.draft;
    switch (saved->op) {
    case 'm':
        if (!*q->body) {
            return 0;
        }
        q->op = 'm';
        q->action = draft ? 'W' : 'S';
        q->number = saved->number;
        q->cursor = saved->cursor;
        q->mail_revision = ui->mail_state.mail_revision;
        return 1;
    case '?':
        if (draft || q->mail_attachments.count || !*q->body) {
            return 0;
        }
        q->op = '?';
        q->action = 'M';
        return 1;
    case ')':
    case '(':
    case 'Y':
        if (q->mail_attachments.count) {
            return 0;
        }
        q->op = saved->op;
        q->action = saved->action;
        q->number = saved->number;
        if (saved->op == 'Y') {
            size_t body = strlen(q->body);
            if (body > VAULT_GUIDE_BYTES) {
                return 0;
            }
            prefix_path(q, saved->title, strlen(saved->title), body);
        }
        return 1;
    default:
        return *q->body && article(q, board, saved->number, ui->editor.draft_revision, draft);
    }
}

static int compose(const Session *s, OperationRequest *q, const char *kind, uint32_t board,
                   uint32_t id, int draft) {
    if (!text_valid(q->body, 1)) {
        return 0;
    }
    if (!strcmp(kind, "gather")) {
        if (board || id || draft || *q->title || q->mail_attachments.count) {
            return 0;
        }
        q->op = '!';
        q->action = 'g';
        return 1;
    }
    if (!*q->title || !text_valid(q->title, 0)) {
        return 0;
    }
    if (!strcmp(kind, "article")) {
        return *q->body && article(q, board ? board : s->core.board, id, 0, draft);
    }
    if (!strcmp(kind, "mail") || !strcmp(kind, "reply_mail")) {
        if (board || id > CONTENT_ID_MAX || (*q->username != 0) == (id != 0) || !*q->body ||
            (!strcmp(kind, "reply_mail")) != !!id || !member_login_characters(q->username)) {
            return 0;
        }
        q->op = 'm';
        q->action = draft ? 'w' : 's';
        q->number = id;
        return 1;
    }
    if (strcmp(kind, "editing") || board || id) {
        return 0;
    }
    return resume_editor(rtbbs_const(s), s->core.board, q, draft);
}

typedef enum {
    WEB_LOCAL_NONE,
    WEB_LOCAL_DIMENSIONS,
    WEB_LOCAL_LANGUAGE,
    WEB_LOCAL_PAGER,
    WEB_LOCAL_EDITOR,
    WEB_LOCAL_CHECKMODE,
    WEB_LOCAL_PROTOCOL
} LocalSetting;

/* Only these settings are applied locally. Save and load still require the worker. */
static LocalSetting local_setting(const char *kind) {
    static const struct {
        const char *name;
        LocalSetting setting;
    } names[] = {
        {"settings.dimensions", WEB_LOCAL_DIMENSIONS}, {"settings.lang", WEB_LOCAL_LANGUAGE},
        {"settings.pager", WEB_LOCAL_PAGER},           {"settings.editor", WEB_LOCAL_EDITOR},
        {"settings.checkmode", WEB_LOCAL_CHECKMODE},   {"settings.protocol", WEB_LOCAL_PROTOCOL},
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++) {
        if (!strcmp(names[i].name, kind)) {
            return names[i].setting;
        }
    }
    return WEB_LOCAL_NONE;
}

/* Only terminal dimensions consume the two numeric fields. */
static int apply_local_setting(Session *s, LocalSetting setting, uint32_t id, uint32_t arg,
                               const char *value) {
    if (setting != WEB_LOCAL_DIMENSIONS && (id || arg)) {
        return 0;
    }
    SessionRtbbsState *ui = rtbbs(s);
    switch (setting) {
    case WEB_LOCAL_DIMENSIONS:
        if (*value || !terminal_size_valid(id, arg)) {
            return 0;
        }
        session_dimensions(s, id, arg);
        return 1;
    case WEB_LOCAL_LANGUAGE:
        return language_parse(value, &ui->presentation.ui.language);
    case WEB_LOCAL_PAGER: {
        int on = switch_value(value);
        if (on < 0) {
            return 0;
        }
        ui->presentation.pager_enabled = on;
        return 1;
    }
    case WEB_LOCAL_EDITOR:
        return session_editor_set_mode(&ui->editor, value);
    case WEB_LOCAL_CHECKMODE:
        if (strcmp(value, "AUTO") && strcmp(value, "MANUAL")) {
            return 0;
        }
        ui->reading.check.automatic = !strcmp(value, "AUTO");
        return 1;
    case WEB_LOCAL_PROTOCOL:
        return transfer_protocol_parse(value, TRANSFER_UPPER, &s->connection.transfer_protocol);
    case WEB_LOCAL_NONE:
    default:
        return 0;
    }
}

/** A single dispatch borrows fields from the mutable input frame. Only the nonce is
 * copied to the session, and only after the queue has accepted the request. */
typedef struct {
    const char *nonce;
    const char *kind;
    uint32_t board;
    uint32_t id;
    uint32_t arg;
    uint32_t flag;
    int editing;
    int chat_pref;
    int batch_update;
    int menu_mode;
} WebUpdate;

typedef enum {
    UPDATE_INVALID,
    UPDATE_SUBMIT,
    UPDATE_LOGIN,
    UPDATE_DISABLED,
    UPDATE_LOST,
    UPDATE_BATCH_CHANGED,
    UPDATE_COPY_COMPLETE,
    UPDATE_PREFERENCES
} UpdateResult;

enum {
    WEB_NONCE,
    WEB_KIND,
    WEB_BOARD,
    WEB_ID,
    WEB_ARG,
    WEB_FLAG,
    WEB_ITEMS,
    WEB_NAME,
    WEB_TITLE,
    WEB_BODY,
    WEB_FIELDS
};

/** A malformed nonce cannot be echoed. For other errors reply once using the validated nonce.
 * Check session availability before interpreting the operation fields. */
static int parse_frame(Session *s, char **value, WebUpdate *update) {
    char *payload = value[WEB_NONCE];
    char *end = strchr(payload, '|');
    if (!end || end - payload != 32 || !hex_lower_valid_span(payload, 32)) {
        session_abort(s);
        return 0;
    }
    for (unsigned i = 1; i < WEB_FIELDS; i++) {
        end = strchr(value[i - 1], '|');
        if (!end) {
            update_reply(s, value[WEB_NONCE], "ERR connector update syntax\r\n", 0, 0, 0, 0);
            return 0;
        }
        *end = 0;
        value[i] = end + 1;
    }
    const char *kind = value[WEB_KIND];
    update->nonce = value[WEB_NONCE];
    update->kind = kind;
    update->editing = !strcmp(kind, "editing");
    update->chat_pref =
        !strcmp(kind, "chat.receive") || !strcmp(kind, "chat.mute") || !strcmp(kind, "chat.unmute");
    int chatting =
        !strcmp(kind, "chat_send") || (update->chat_pref && rtbbs_const(s)->conversation.chatting);
    if (!session_impl_web_idle(s, update->editing, chatting)) {
        update_reply(s, update->nonce, "ERR connector busy\r\n", 0, 0, 0, 0);
        return 0;
    }
    return 1;
}

static int decode_update(WebUpdate *update, char **value, OperationRequest *q) {
    return number(value[WEB_BOARD], &update->board) &&
           update->board < sizeof(q->board_grants) / sizeof(*q->board_grants) &&
           number(value[WEB_ID], &update->id) && number(value[WEB_ARG], &update->arg) &&
           number(value[WEB_FLAG], &update->flag) && update->flag <= 1 &&
           attachments(value[WEB_ITEMS], &q->mail_attachments) &&
           decode(value[WEB_NAME], q->username, sizeof(q->username)) &&
           decode(value[WEB_TITLE], q->title, sizeof(q->title)) &&
           decode(value[WEB_BODY], q->body, sizeof(q->body));
}

static UpdateResult chat_update(const Session *s, OperationRequest *q, const WebUpdate *u) {
    if (u->board || u->id || u->arg || u->flag || *q->title || *q->username ||
        q->mail_attachments.count) {
        return UPDATE_INVALID;
    }
    q->op = '&';
    if (!u->chat_pref) {
        if (!chat_text_valid(q->body)) {
            return UPDATE_INVALID;
        }
        const SessionConversation *conversation = &rtbbs_const(s)->conversation;
        if (conversation->talk_lost || (conversation->outside_talk && !conversation->talk_target)) {
            return UPDATE_LOST;
        }
        q->chat_target = conversation->talk_target;
        q->chat_generation = conversation->talk_generation;
        q->action = q->chat_target ? 'D' : 'S';
        return UPDATE_SUBMIT;
    }
    q->action = 'p';
    if (!strcmp(u->kind, "chat.receive")) {
        int on = switch_value(q->body);
        if (on < 0) {
            return UPDATE_INVALID;
        }
        q->number = on ? CHAT_PREF_RECEIVE_ON : CHAT_PREF_RECEIVE_OFF;
        q->body[0] = 0;
    } else {
        if (!*q->body || strlen(q->body) > 32 || !text_valid(q->body, 0)) {
            return UPDATE_INVALID;
        }
        q->number = !strcmp(u->kind, "chat.mute") ? CHAT_PREF_MUTE : CHAT_PREF_UNMUTE;
    }
    return UPDATE_SUBMIT;
}

static UpdateResult admin_update(OperationRequest *q, const WebUpdate *u) {
    if (u->arg || !u->flag || *q->title) {
        return UPDATE_INVALID;
    }
    q->op = '!';
    q->number = u->id;
    if (!strcmp(u->kind, "admin.disconnect")) {
        if (!u->id || *q->body) {
            return UPDATE_INVALID;
        }
        q->action = 'K';
    } else if (!strcmp(u->kind, "admin.announce")) {
        if (u->id || !chat_text_valid(q->body)) {
            return UPDATE_INVALID;
        }
        q->action = 'A';
    } else if (!strcmp(u->kind, "admin.shutdown")) {
        if (!u->id || u->id > 86400 || !chat_text_valid(q->body)) {
            return UPDATE_INVALID;
        }
        q->action = 'S';
    } else if (u->id || *q->body) {
        return UPDATE_INVALID;
    } else if (!strcmp(u->kind, "admin.shutdown_cancel")) {
        q->action = 'C';
    } else if (!strcmp(u->kind, "admin.shutdown_now")) {
        q->action = 'S';
    } else {
        return UPDATE_INVALID;
    }
    return UPDATE_SUBMIT;
}

/* Ordinary admin forms share the same validation as other named actions.
 * Only the live service controls use the separate confirmation rules. */
static UpdateResult named_update(OperationRequest *q, const WebUpdate *u) {
    if (u->board || *q->username || q->mail_attachments.count) {
        return UPDATE_INVALID;
    }
    const WebAction *form = lookup_action(u->kind);
    if (form) {
        return form_action(q, form, u->id, u->arg, (int)u->flag) ? UPDATE_SUBMIT : UPDATE_INVALID;
    }
    if (!strncmp(u->kind, "admin.", strlen("admin."))) {
        return admin_update(q, u);
    }
    return UPDATE_INVALID;
}

static UpdateResult batch_update(Session *s, OperationRequest *q, WebUpdate *u) {
    if (!s->core.user) {
        return UPDATE_LOGIN;
    }
    if (!board_feature_enabled("vault")) {
        return UPDATE_DISABLED;
    }
    if (u->board || u->arg || *q->username || q->mail_attachments.count) {
        return UPDATE_INVALID;
    }
    BatchSelection *batch = &rtbbs(s)->files.batch;
    const char *op = u->kind + strlen("file.batch_");
    if (!strcmp(op, "match")) {
        size_t path = strlen(q->title);
        size_t pattern = strlen(q->body);
        if (u->id || u->flag || !path || path > VAULT_CATEGORY_BYTES || !pattern ||
            pattern > BOARD_TITLE || strchr(q->title, '|') || strchr(q->body, '|') ||
            !text_valid(q->title, 0) || !text_valid(q->body, 0)) {
            return UPDATE_INVALID;
        }
        prefix_path(q, q->title, path, pattern);
        q->op = 'Y';
        q->action = VAULT_CMD_MATCH;
        u->batch_update = WEB_BATCH_MATCH;
        return UPDATE_SUBMIT;
    }
    if (!strcmp(op, "copy")) {
        if (u->id || !u->flag || *q->title || !text_valid(q->body, 0) || !batch->count) {
            return UPDATE_INVALID;
        }
        int copying = session_batch_start_copy(q, batch, q->body);
        if (copying <= 0) {
            return copying < 0 ? UPDATE_INVALID : UPDATE_COPY_COMPLETE;
        }
        u->batch_update = WEB_BATCH_COPY;
        return UPDATE_SUBMIT;
    }
    if (u->flag || *q->body || *q->title) {
        return UPDATE_INVALID;
    }
    SessionBatchEdit edit;
    if (!strcmp(op, "clear")) {
        edit = SESSION_BATCH_CLEAR;
    } else if (!strcmp(op, "remove")) {
        edit = SESSION_BATCH_REMOVE;
    } else if (!strcmp(op, "add")) {
        edit = SESSION_BATCH_ADD;
    } else {
        return UPDATE_INVALID;
    }
    return session_batch_edit(batch, edit, u->id) ? UPDATE_BATCH_CHANGED : UPDATE_INVALID;
}

static UpdateResult settings_update(OperationRequest *q, WebUpdate *u) {
    if (u->board || u->id || u->arg || u->flag || *q->username || *q->title ||
        q->mail_attachments.count) {
        return UPDATE_INVALID;
    }
    if (!strcmp(u->kind, "settings.load")) {
        if (*q->body) {
            return UPDATE_INVALID;
        }
        q->op = BOARD_PREFERENCES;
        q->number = BOARD_PREF_LOAD;
        return UPDATE_SUBMIT;
    }
    int mode = session_menu_mode_parse(q->body);
    if (mode < 0) {
        return UPDATE_INVALID;
    }
    session_menu_mode_request(q, mode);
    u->menu_mode = mode;
    return UPDATE_SUBMIT;
}

static UpdateResult prepare_update(Session *s, OperationRequest *q, WebUpdate *u) {
    const char *kind = u->kind;
    if (!strcmp(kind, "chat_send") || u->chat_pref) {
        return chat_update(s, q, u);
    }
    if (!strcmp(kind, "file.upload_cancel") || !strcmp(kind, "mail.upload_cancel")) {
        if (u->board || !u->id || u->id > VAULT_ID_MAX || u->arg || !u->flag || *q->username ||
            *q->title || *q->body || q->mail_attachments.count) {
            return UPDATE_INVALID;
        }
        q->op = !strcmp(kind, "mail.upload_cancel") ? BOARD_MAIL_TRANSFER : '^';
        q->action = 'C';
        q->number = u->id;
        return UPDATE_SUBMIT;
    }
    if (!strncmp(kind, "file.batch_", strlen("file.batch_"))) {
        return batch_update(s, q, u);
    }
    LocalSetting setting = local_setting(kind);
    if (setting != WEB_LOCAL_NONE) {
        if (!s->core.user) {
            return UPDATE_LOGIN;
        }
        if (u->board || u->flag || *q->username || *q->title || q->mail_attachments.count ||
            !apply_local_setting(s, setting, u->id, u->arg, q->body)) {
            return UPDATE_INVALID;
        }
        return UPDATE_PREFERENCES;
    }
    if (!strcmp(kind, "settings.load") || !strcmp(kind, "settings.menu")) {
        return settings_update(q, u);
    }
    if (!strncmp(kind, "conference.", 11) || !strncmp(kind, "topic.", 6)) {
        if (u->board || u->flag || *q->title || *q->username || q->mail_attachments.count ||
            !conference_action(q, kind, u->id, u->arg)) {
            return UPDATE_INVALID;
        }
    } else if (strchr(kind, '.')) {
        return named_update(q, u);
    } else if (u->arg || (strcmp(kind, "mail") && *q->username) ||
               !compose(s, q, kind, u->board, u->id, (int)u->flag)) {
        return UPDATE_INVALID;
    }
    return UPDATE_SUBMIT;
}

/** Only an accepted submission owns a nonce or changes pending editor/menu state. */
static const char *submit_update(Session *s, OperationRequest *q, const WebUpdate *u) {
    if (!s->core.user && q->op != 'P' && q->op != '?') {
        return "ERR login required\r\n";
    }
    if (q->op == '?' && !sysop_mail_ready(&rtbbs(s)->conversation.sysop_mail, s->core.now)) {
        return "ERR try later\r\n";
    }
    if (!s->core.board_enabled && (q->op == 'P' || q->op == 'w' || strchr("suZhrY(", q->op))) {
        return "ERR no board\r\n";
    }
    if (!strcmp(u->kind, "settings.save")) {
        q->number = BOARD_PREF_SAVE;
        session_impl_preferences_request(s, q);
    }
    SessionOperationStatus status = session_submit(s, q);
    if (status != SESSION_OPERATION_ACCEPTED) {
        return status == SESSION_OPERATION_LOGIN_REQUIRED ? "ERR login required\r\n"
                                                          : "ERR board busy\r\n";
    }
    memcpy(s->connection.connector_update_nonce, u->nonce,
           sizeof(s->connection.connector_update_nonce));
    s->connection.connector_finish_editor = u->editing;
    s->connection.connector_batch_update = u->batch_update;
    s->connection.connector_menu_mode = u->menu_mode;
    if (q->op == '?') {
        sysop_mail_submitted(&rtbbs(s)->conversation.sysop_mail, 1);
    }
    return NULL;
}

/** Local successes reply immediately. Return errors for delivery after request cleanup. */
static const char *dispatch_update(Session *s, OperationRequest *q, WebUpdate *u) {
    switch (prepare_update(s, q, u)) {
    case UPDATE_SUBMIT:
        return submit_update(s, q, u);
    case UPDATE_LOGIN:
        return "ERR login required\r\n";
    case UPDATE_DISABLED:
        return "ERR feature disabled\r\n";
    case UPDATE_LOST:
        return "CHAT ERROR target\r\n";
    case UPDATE_BATCH_CHANGED:
        update_reply(s, u->nonce, "BATCH UPDATED\r\n", 1, 0, 0, 0);
        return NULL;
    case UPDATE_COPY_COMPLETE:
        update_reply(s, u->nonce, "BATCH COPY COMPLETE\r\n", 1, 0, 0, 0);
        return NULL;
    case UPDATE_PREFERENCES:
        update_reply(s, u->nonce, "PREFERENCES UPDATED\r\n", 1, 0, 0, 0);
        return NULL;
    case UPDATE_INVALID:
    default:
        return "ERR connector update syntax\r\n";
    }
}

void session_impl_web_update(Session *s, char *payload) {
    WebUpdate update = {.menu_mode = -1};
    char *value[WEB_FIELDS] = {payload};
    if (!parse_frame(s, value, &update)) {
        return;
    }
    OperationRequest *q = calloc(1, sizeof(*q));
    if (!q) {
        update_reply(s, update.nonce, "ERR board busy\r\n", 0, 0, 0, 0);
        return;
    }
    q->board = s->core.board;
    int valid = decode_update(&update, value, q);
    const char *error = valid ? dispatch_update(s, q, &update) : "ERR connector update syntax\r\n";
    OPENSSL_cleanse(q, sizeof(*q));
    free(q);
    if (error) {
        update_reply(s, update.nonce, error, 0, 0, 0, 0);
    }
}

typedef enum { COPY_COMPLETE, COPY_QUEUED, COPY_BUSY } CopyProgress;

/** Apply a confirmed receipt before attempting the next submission. Only an
 * accepted continuation keeps the same Web update and its nonce pending. */
static CopyProgress continue_copy(Session *s, BatchSelection *batch) {
    uint32_t next = batch_copy_complete(batch);
    if (!next) {
        return COPY_COMPLETE;
    }
    OperationRequest *q = calloc(1, sizeof(*q));
    if (!q) {
        return COPY_BUSY;
    }
    q->board = s->core.board;
    session_batch_copy_request(q, batch, next);
    return session_submit_owned(s, q) == SESSION_OPERATION_ACCEPTED ? COPY_QUEUED : COPY_BUSY;
}

typedef struct {
    int ok;
    const char *text;
} UpdateOutcome;

/** Return 1 only if the next copy was accepted. In that case keep the
 * batch mode and nonce until the worker delivers the next result. */
static int apply_batch_result(Session *s, BatchSelection *batch, const OperationFeedback *feedback,
                              UpdateOutcome *outcome) {
    int mode = s->connection.connector_batch_update;
    if (outcome->ok && mode == WEB_BATCH_MATCH && feedback->batch_match) {
        session_batch_apply_match(batch, feedback);
        outcome->text = "BATCH UPDATED\r\n";
    } else if (outcome->ok && mode == WEB_BATCH_COPY && feedback->file_copied) {
        CopyProgress progress = continue_copy(s, batch);
        if (progress == COPY_QUEUED) {
            return 1;
        }
        outcome->ok = progress == COPY_COMPLETE;
        outcome->text = outcome->ok ? "BATCH COPY COMPLETE\r\n" : "ERR board busy\r\n";
    }
    s->connection.connector_batch_update = WEB_BATCH_NONE;
    return 0;
}

/* Delivery can fail after worker acceptance. Resolve it before closing the editor. */
static void apply_update_result(Session *s, SessionRtbbsState *ui, const OperationResult *r,
                                UpdateOutcome *outcome) {
    if (outcome->ok && s->connection.connector_menu_mode >= 0) {
        ui->presentation.menu_mode = s->connection.connector_menu_mode;
        ui->presentation.menu_shown = 0;
    }
    s->connection.connector_menu_mode = -1;
    if (outcome->ok && r->chat_action == 'p') {
        outcome->text = "TALK PREFERENCES SAVED\r\n";
    }
    if (outcome->ok && r->preferences) {
        session_impl_authentication_result(s, r, s->core.now);
    }
    if (outcome->ok && (r->chat_action == 'S' || r->chat_action == 'D')) {
        MessageId message;
        const char *error = session_impl_chat_delivery(s, r, s->core.now, &message);
        outcome->ok = !error;
        outcome->text = error ? error : "";
    }
    if (ui->conversation.sysop_mail.pending) {
        sysop_mail_complete(&ui->conversation.sysop_mail, outcome->ok && r->service_action == 'M',
                            s->core.now);
    }
    if (outcome->ok && s->connection.connector_finish_editor) {
        OPENSSL_cleanse(&ui->editor.draft, sizeof(ui->editor.draft));
        ui->editor.editor_input = RT_EDITOR_IDLE;
        session_editor_deactivate(&ui->editor);
        ui->editor.draft_revision = ui->mail_state.mail_revision = 0;
        session_impl_undo_clear(s);
    }
}

int session_impl_web_update_result(Session *s, const OperationResult *r, SessionResultView result) {
    char *nonce = s->connection.connector_update_nonce;
    if (!*nonce) {
        return 0;
    }
    SessionRtbbsState *ui = rtbbs(s);
    UpdateOutcome outcome = {.ok = result.status == SESSION_RESULT_OK, .text = r->text};
    if (apply_batch_result(s, &ui->files.batch, &r->feedback, &outcome)) {
        return 1;
    }
    apply_update_result(s, ui, r, &outcome);

    uint32_t id = r->mail_id ? r->mail_id : r->selected;
    if (r->page.kind == OPERATION_PAGE_CONFERENCE) {
        const ConferenceReply *page = &r->page.data.conference;
        outcome.text = session_impl_conference_error(page->status);
        if (outcome.ok) {
            id = page->action == CONFERENCE_CREATE ? page->room : page->position;
        }
    }
    update_reply(s, nonce, outcome.text, outcome.ok, id,
                 r->mail_revision ? r->mail_revision : r->draft_revision, r->feedback.audit_failed);
    nonce[0] = 0;
    s->connection.connector_finish_editor = 0;
    return 1;
}
