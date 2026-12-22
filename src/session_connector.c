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
#include "registration_policy.h"
#include "runtime_limits.h"
#include "app_limits.h"
#include "session_internal.h"
#include "menu.h"
#include "chat.h"
#include "date_filter.h"
#include "vault_commands.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <openssl/crypto.h>

int session_impl_binary_result(Session *s, const BoardResult *completion, uint64_t now) {
    (void)now;
    if (completion->binary_enter) {
        s->connection.binary_menu = rtbbs(s)->presentation.ui.enabled;
        rtbbs(s)->presentation.ui.enabled = 0;
        session_impl_page_clear(s);
        s->connection.binary = 1;
        connector_reader_enter(&s->connection.binary_reader, now);
        session_impl_queue_text(s, "BINARY READY binary-v1\r\n");
        return 1;
    }
    if (s->connection.binary) {
        if (completion->binary_size)
            session_impl_binary_frame(s, 0, completion->text, completion->binary_size);
        else
            session_impl_binary_frame(s, 'T', completion->text, strlen(completion->text));
        connector_reader_touch(&s->connection.binary_reader, now);
        return 1;
    }

    return 0;
}

static ClassicInput classic_input_state(const Session *s) {
    return (ClassicInput){.memo = rtbbs_const(s)->conversation.memo_input,
                          .selection =
                              rtbbs_const(s)->presentation.classic_input == CI_FILE_ACTION ||
                              rtbbs_const(s)->presentation.classic_input == CI_BATCH,
                          .application = rtbbs_const(s)->auth.application.step,
                          .classic = rtbbs_const(s)->presentation.classic_input,
                          .secret = session_secret(s),
                          .input = rtbbs_const(s)->presentation.ui.input,
                          .mail_input = rtbbs_const(s)->mail_state.mail_input,
                          .paging = !!rtbbs_const(s)->presentation.page[0],
                          .binary = s->connection.binary,
                          .transfer = s->connection.zmodem,
                          .editing = rtbbs_const(s)->editor.editing,
                          .chatting = rtbbs_const(s)->conversation.chatting,
                          .gather = rtbbs_const(s)->conversation.gather.mode,
                          .talk = rtbbs_const(s)->conversation.outside_talk,
                          .line_editor = rtbbs_const(s)->editor.editor_line,
                          .editor_input = rtbbs_const(s)->editor.editor_input,
                          .mail_mode = rtbbs_const(s)->mail_state.mail_mode};
}

int session_rtbbs_uppercase(const Session *s, const char *line, size_t size) {
    if (s->connection.connector_token[0] && size >= 10 && !memcmp(line, "CONNECTOR ", 10))
        return 0;
    ClassicInput state = classic_input_state(s);
    return classic_input_uppercase(&state, line, size);
}

void session_impl_normalize_command(Session *s, char *line, size_t size) {
    ClassicInput state = classic_input_state(s);
    classic_input_normalize(&state, line, size);
}

static void connector_transfer(Session *s, SessionTransferLine transfer) {
    if (!transfer.op) {
        session_impl_queue_text(s, "ERR vault syntax\r\n");
        return;
    }
    BoardRequest q = {0};
    session_transfer_assign(&q, transfer);
    session_impl_submit(s, &q);
}

static int link_available(const Session *s) {
    const SessionRtbbsState *ui = rtbbs_const(s);
    return s->core.user && !ui->editor.editing && !session_secret(s) &&
           !ui->conversation.chatting && !ui->conversation.gather.mode &&
           board_link_enabled(s->core.board, s->core.user);
}

static int transfer_available(const Session *s) {
    const SessionRtbbsState *ui = rtbbs_const(s);
    return s->core.user && (!ui->editor.editing || ui->editor.draft.op == 'm') &&
           !ui->auth.password_mode && !ui->conversation.chatting && !ui->conversation.gather.mode;
}

static void connector_link(Session *s, char *line) {
    if (!link_available(s)) {
        session_impl_queue_text(s, "ERR link denied\r\n");
        return;
    }
    BoardRequest q = {0};
    LinkWireRequest request;
    _Static_assert(sizeof(q.link_origin) == sizeof(request.origin), "link origin capacity");
    _Static_assert(sizeof(q.link_article) == sizeof(request.article), "link article capacity");
    _Static_assert(sizeof(q.username) == sizeof(request.author), "link author capacity");
    _Static_assert(sizeof(q.title) == sizeof(request.title), "link title capacity");
    if (!link_wire_parse(line, &request, q.body, sizeof(q.body))) {
        session_impl_queue_text(s, "ERR link syntax\r\n");
        return;
    }
    q.op = BOARD_LINK;
    q.action = request.action;
    q.cursor = request.cursor;
    q.number = request.parent;
    q.since = request.timestamp;
    memcpy(q.link_origin, request.origin, sizeof(q.link_origin));
    memcpy(q.link_article, request.article, sizeof(q.link_article));
    memcpy(q.username, request.author, sizeof(q.username));
    memcpy(q.title, request.title, sizeof(q.title));
    session_impl_submit(s, &q);
}

static void mail_transfer(Session *s, const char *command) {
    if (transfer_available(s)) {
        SessionTransferLine transfer = session_transfer_line(command);
        if (transfer.op == BOARD_MAIL_TRANSFER && transfer_line_command(transfer.body)) {
            connector_transfer(s, transfer);
            return;
        }
    }
    session_impl_queue_text(s, "ERR vault syntax\r\n");
}

static int block_length(const char *payload, uint32_t *bytes) {
    const char *end;
    return session_impl_number_arg(payload, bytes, &end) && !*end && *bytes;
}

/** UPDATE cannot replace another block. Invalid framing terminates this connection. */
static void begin_update(Session *s, const char *payload) {
    ConnectorBlock *block = &s->connection.connector_block;
    uint32_t bytes;
    if (block->data || rtbbs(s)->presentation.ui.enabled || !block_length(payload, &bytes) ||
        connector_block_begin(block, CONNECTOR_UPDATE_BLOCK, bytes, s->core.now) < 1) {
        session_abort(s);
    }
}

/** File and link headers discard the previous block even on a recoverable syntax error. */
static void begin_transfer(Session *s, const ConnectorEnvelope *envelope) {
    ConnectorBlock *block = &s->connection.connector_block;
    connector_block_clear(block);
    int is_link = envelope->kind == CONNECTOR_LINKBLOCK;
    uint32_t maximum = is_link ? CONNECTOR_LINK_BLOCK_MAX : CONNECTOR_FILE_BLOCK_MAX;
    uint32_t bytes;
    int available = is_link ? link_available(s) : transfer_available(s);
    if (!available || !block_length(envelope->payload, &bytes) || bytes > maximum) {
        session_impl_queue_text(s, is_link ? "ERR link syntax\r\n" : "ERR vault syntax\r\n");
        return;
    }
    ConnectorBlockKind kind = is_link ? CONNECTOR_LINK_BLOCK : CONNECTOR_FILE_BLOCK;
    if (connector_block_begin(block, kind, bytes, s->core.now) < 1) {
        session_abort(s);
    }
}

/** Detach before dispatch so the command can observe an idle receiver. The UPDATE
 * parser modifies the buffer, so wipe the original byte count before releasing it. */
static void finish_block(Session *s, ConnectorBlock *block) {
    size_t bytes = block->size;
    ConnectorBlockKind kind;
    char *command = connector_block_take(block, &kind);
    if (!command) {
        session_abort(s);
        return;
    }
    if (kind == CONNECTOR_LINK_BLOCK && !strncmp(command, "LINKAPPLY ", 10)) {
        connector_link(s, command);
    } else if (kind == CONNECTOR_FILE_BLOCK &&
               ((!rtbbs(s)->editor.editing && !strncmp(command, "FILEPUTBLOCK ", 13)) ||
                !strncmp(command, "MFILEPUTBLOCK ", 14))) {
        connector_transfer(s, session_transfer_line(command));
    } else if (kind == CONNECTOR_UPDATE_BLOCK) {
        session_impl_web_update(s, command);
        OPENSSL_cleanse(command, bytes);
    } else {
        session_impl_queue_text(s, "ERR vault syntax\r\n");
    }
    free(command);
}

static void receive_data(Session *s, const ConnectorEnvelope *envelope) {
    ConnectorBlock *block = &s->connection.connector_block;
    int received = connector_block_append(block, envelope->payload, envelope->size);
    if (received < 0) {
        session_impl_queue_text(s, "ERR vault syntax\r\n");
    } else if (received > 0) {
        finish_block(s, block);
    }
}

/** Protocol 1 represents simultaneous input states by the first active prompt. */
static int sync_input(const SessionRtbbsState *ui) {
    if (ui->auth.application.step) {
        return ui->auth.application.step;
    }
    if (ui->presentation.classic_input) {
        return ui->presentation.classic_input;
    }
    if (ui->conversation.memo_input) {
        return ui->conversation.memo_input;
    }
    if (ui->mail_state.mail_input) {
        return ui->mail_state.mail_input;
    }
    return ui->conversation.talk_select;
}

/** A formatted SYNC consumes the registration receipt once, without logging the user in. */
static void sync_state(Session *s, const char *nonce) {
    const SessionRtbbsState *ui = rtbbs_const(s);
    char out[2048];
    ConnectorState state = {.registration = &s->connection.connector_registration,
                            .automatic_id = members_auto_ids(),
                            .registration_closed = members_registration_mode() == 2,
                            .detailed = members_detailed_form(),
                            .connection = s->core.id,
                            .user = s->core.user,
                            .username = s->core.user ? s->core.username : "",
                            .input_limit = (unsigned)ln_limit("INPUT", INPUT_LINE_MAX),
                            .board = s->core.board,
                            .article = s->core.current,
                            .admin = !!s->core.admin,
                            .sigop = !!s->core.sigop,
                            .level = s->core.member_level,
                            .editing = ui->editor.editing,
                            .editor_kind = (unsigned char)ui->editor.draft.op,
                            .secret = session_secret(s),
                            .password_mode = ui->auth.password_mode,
                            .mail = ui->mail_state.mail_mode,
                            .mail_current = ui->mail_state.mail.current,
                            .chat = ui->conversation.chatting,
                            .talk = ui->conversation.outside_talk,
                            .pager = !!ui->presentation.page[0],
                            .gather = ui->conversation.gather.mode,
                            .input = sync_input(ui),
                            .confirmation = ui->mail_state.mail.delete_id,
                            .binary = s->connection.binary,
                            .door = s->connection.door,
                            .members = s->core.member_mode,
                            .feature_mail = board_feature_enabled("mail"),
                            .feature_chat = board_feature_enabled("chat"),
                            .feature_vault = board_feature_enabled("vault")};
    if (!connector_state_format(&state, nonce, out, sizeof(out))) {
        session_abort(s);
        return;
    }
    s->connection.connector_registration = (RegistrationReceipt){0};
    session_impl_queue_text(s, out);
}

static int literal_available(const SessionRtbbsState *ui) {
    return ui->editor.editing && !ui->auth.password_mode && !ui->conversation.chatting;
}

/** Recheck editor state at the time the line arrives. A failed append consumes the marker. */
static int consume_literal(Session *s, const char *line) {
    if (!s->connection.connector_literal) {
        return 0;
    }
    s->connection.connector_literal = 0;
    if (!literal_available(rtbbs_const(s))) {
        session_impl_queue_text(s, "ERR connector editor state\r\n");
    } else if (!session_impl_safe_text(line)) {
        session_impl_queue_text(s, "ERR control character\r\n");
    } else if (session_impl_edit_apply(s, EDITOR_APPEND_LINE, 0, 0, line) != EDITOR_OK) {
        session_impl_queue_text(s, "ERR body limit\r\n");
    }
    return 1;
}

static int open_connector(Session *s, const char *token) {
    const SessionRtbbsState *ui = rtbbs_const(s);
    if (ui->presentation.ui.enabled || ui->editor.editing || ui->conversation.chatting ||
        ui->auth.password_mode) {
        return 0;
    }
    memcpy(s->connection.connector_token, token, 64);
    s->connection.connector_token[64] = 0;
    session_impl_queue_text(s, "CONNECTOR READY 1\r\n");
    return 1;
}

int session_impl_connector_line(Session *s, char *line, size_t size) {
    ConnectorEnvelope envelope = connector_envelope(line, size, s->connection.connector_token);
    ConnectorBlock *block = &s->connection.connector_block;
    if (block->data && block->kind == CONNECTOR_UPDATE_BLOCK && envelope.kind != CONNECTOR_DATA) {
        connector_block_clear(block);
        session_abort(s);
        return 1;
    }
    if (*s->connection.connector_token && link_wire_command(line)) {
        connector_link(s, line);
        return 1;
    }

    switch (envelope.kind) {
    case CONNECTOR_VIEW:
        session_impl_web_view(s, envelope.payload);
        return 1;
    case CONNECTOR_UPDATE:
        begin_update(s, envelope.payload);
        return 1;
    case CONNECTOR_LINKBLOCK:
    case CONNECTOR_BLOCK:
        begin_transfer(s, &envelope);
        return 1;
    case CONNECTOR_TRANSFER:
        mail_transfer(s, envelope.payload);
        return 1;
    case CONNECTOR_DATA:
        receive_data(s, &envelope);
        return 1;
    case CONNECTOR_SYNC:
        sync_state(s, envelope.payload);
        return 1;
    case CONNECTOR_LITERAL:
        if (literal_available(rtbbs_const(s))) {
            s->connection.connector_literal = 1;
            session_impl_queue_text(s, "CONNECTOR LITERAL READY\r\n");
            return 1;
        }
        break;
    case CONNECTOR_OPEN:
        if (open_connector(s, envelope.payload)) {
            return 1;
        }
        break;
    case CONNECTOR_NONE:
        break;
    }
    /* Protocol commands take precedence over pending editor text. */
    return consume_literal(s, line);
}

int session_rtbbs_binary_byte(Session *s, unsigned char byte, uint64_t now) {
    if (!s->connection.binary || !session_ready(s))
        return 0;
    ConnectorFrame frame;
    int received = connector_reader_feed(&s->connection.binary_reader, byte, now, &frame);
    if (received < 0) {
        session_abort(s);
        return -1;
    }
    if (!received)
        return 0;
    if (frame.kind == 'Q') {
        session_impl_binary_frame(s, 'E', "", 0);
        s->connection.binary = 0;
        rtbbs(s)->presentation.ui.enabled = s->connection.binary_menu;
        session_impl_queue_text(s, "BINARY CLOSED\r\n");
        if (rtbbs(s)->presentation.ui.enabled)
            session_impl_show_menu(s, 1);
        session_impl_prompt(s);
        return 1;
    }
    BoardRequest q = {0};
    if (frame.kind == 'L') {
        memcpy(q.body, frame.data, frame.size);
        q.body[frame.size] = 0;
        if (!transfer_line_command(q.body)) {
            session_abort(s);
            return -1;
        }
        q.op = '$';
    } else {
        q.op = '^';
        q.action = frame.kind;
        q.number = frame.id;
        q.cursor = frame.offset;
        q.scope = (int)frame.size;
        if (frame.size)
            memcpy(q.body, frame.data, frame.size);
    }
    session_impl_submit(s, &q);
    return 1;
}
