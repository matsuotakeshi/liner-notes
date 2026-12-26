/* Exercise the session dispatcher without a worker, disk storage or a live link. */
#include "session_internal.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MARKER "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
#define NONCE "9876543210abcdef9876543210abcdef"
#define SYNC_LINE "CONNECTOR SYNC " MARKER " " NONCE
#define UPDATE_LINE "CONNECTOR UPDATE " MARKER " "
#define BLOCK_LINE "CONNECTOR BLOCK " MARKER " "
#define DATA_LINE "CONNECTOR DATA " MARKER " "
#define LITERAL_LINE "CONNECTOR LITERAL " MARKER
#define VAULT_ERROR "ERR vault syntax\r\n"

typedef struct {
    char text[2048];
    int written;
} Response;

static int capture(void *context, const char *data, size_t bytes) {
    Response *reply = context;
    assert(!reply->written && bytes && bytes < sizeof(reply->text));
    memcpy(reply->text, data, bytes);
    reply->text[bytes] = 0;
    reply->written = 1;
    return 1;
}

/** Each line can be consumed silently, answered once, or left to the terminal adapter. */
static void receive_line(Session *s, const char *line, int handled, Response *reply) {
    char input[512];
    size_t size = strlen(line);
    assert(size < sizeof(input));
    memcpy(input, line, size + 1);
    *reply = (Response){0};
    s->connection.io = (SessionIO){.context = reply, .write = capture};
    assert(session_impl_connector_line(s, input, size) == handled);
    s->connection.io = (SessionIO){0};
    assert(!s->core.pending);
}

static void expect(Session *s, const char *line, const char *message) {
    Response reply;
    receive_line(s, line, 1, &reply);
    assert(s->core.active && !strcmp(reply.text, message));
}

static void negotiation(Session *s) {
    Response reply;
    receive_line(s, SYNC_LINE, 0, &reply);
    assert(!reply.written);
    rtbbs(s)->presentation.ui.enabled = 1;
    receive_line(s, "CONNECTOR OPEN " MARKER, 0, &reply);
    assert(!reply.written && !s->connection.connector_token[0]);
    rtbbs(s)->presentation.ui.enabled = 0;
    expect(s, "CONNECTOR OPEN " MARKER, "CONNECTOR READY 1\r\n");
    assert(!strcmp(s->connection.connector_token, MARKER));
    receive_line(s, "CONNECTOR DATA " NONCE NONCE " X", 0, &reply);
    assert(!reply.written);
    expect(s, "LINKSNAP 1", "ERR link denied\r\n");
    expect(s, "CONNECTOR LINKBLOCK " MARKER " 4", "ERR link syntax\r\n");
    expect(s, BLOCK_LINE "4", VAULT_ERROR);
    expect(s, "CONNECTOR TRANSFER " MARKER " MFILEGET 1", VAULT_ERROR);
}

static void sync_state(Session *s) {
    SessionRtbbsState *ui = rtbbs(s);
    int *inputs[] = {NULL,
                     &ui->conversation.talk_select,
                     &ui->mail_state.mail_input,
                     &ui->conversation.memo_input,
                     &ui->presentation.classic_input,
                     &ui->auth.application.step};
    for (int step = 1; step <= 5; step++) {
        *inputs[step] = step;
    }
    s->connection.connector_registration =
        (RegistrationReceipt){.status = REG_PENDING, .automatic = 1, .login = "ln00042"};
    for (int step = 5; step >= 0; step--) {
        Response reply;
        receive_line(s, SYNC_LINE, 1, &reply);
        assert(strstr(reply.text, "CONNECTOR STATE " NONCE " ") == reply.text);
        char field[24];
        snprintf(field, sizeof(field), "\"input\":%d,", step);
        assert(strstr(reply.text, field));
        assert(!!strstr(reply.text, "\"issued_id\":\"ln00042\"") == (step == 5));
        assert(!s->core.user && s->connection.connector_registration.status == REG_NONE);
        if (step) {
            *inputs[step] = 0;
        }
    }
}

static void file_blocks(Session *s) {
    ConnectorBlock *block = &s->connection.connector_block;
    s->core.user = 4;
    expect(s, "CONNECTOR TRANSFER " MARKER " FILEGET 1", VAULT_ERROR);
    expect(s, "CONNECTOR TRANSFER " MARKER " MFILEGETTING 1", VAULT_ERROR);
    expect(s, DATA_LINE "ab", VAULT_ERROR);
    expect(s, BLOCK_LINE "4", "");
    expect(s, DATA_LINE "ab", "");
    assert(block->data && block->size == 4 && block->used == 2);
    expect(s, BLOCK_LINE "2x", VAULT_ERROR);
    assert(!block->data);
    expect(s, BLOCK_LINE "2", "");
    expect(s, DATA_LINE "abc", VAULT_ERROR);
    assert(!block->data);
    expect(s, BLOCK_LINE "1", "");
    expect(s, DATA_LINE "X", VAULT_ERROR);
    assert(!block->data);
    rtbbs(s)->editor.editing = 1;
    rtbbs(s)->editor.draft.op = 'P';
    expect(s, BLOCK_LINE "4", VAULT_ERROR);
    rtbbs(s)->editor.draft.op = 'm';
    expect(s, BLOCK_LINE "14", "");
    expect(s, DATA_LINE "FILEPUTBLOCK x", VAULT_ERROR);
    assert(!block->data);
    rtbbs(s)->editor.editing = 0;
    char header[128];
    snprintf(header, sizeof(header), BLOCK_LINE "%d", CONNECTOR_FILE_BLOCK_MAX + 1);
    expect(s, header, VAULT_ERROR);
    snprintf(header, sizeof(header), BLOCK_LINE "%d", CONNECTOR_FILE_BLOCK_MAX);
    expect(s, header, "");
    expect(s, "CONNECTOR LINKBLOCK " MARKER " 1", "ERR link syntax\r\n");
    assert(!block->data);
}

static void literal_input(Session *s) {
    rtbbs(s)->editor.editing = 1;
    expect(s, LITERAL_LINE, "CONNECTOR LITERAL READY\r\n");
    Response reply;
    receive_line(s, SYNC_LINE, 1, &reply);
    assert(strstr(reply.text, "CONNECTOR STATE ") && s->connection.connector_literal);
    expect(s, "a\tb", "ERR control character\r\n");
    assert(!s->connection.connector_literal);
    expect(s, LITERAL_LINE, "CONNECTOR LITERAL READY\r\n");
    rtbbs(s)->auth.password_mode = 1;
    expect(s, "text", "ERR connector editor state\r\n");
    assert(!s->connection.connector_literal);
    rtbbs(s)->auth.password_mode = 0;
    rtbbs(s)->editor.editing = 0;
}

static void web_block(Session *s) {
    const char tail[] = "|settings.pager|0|0|0|0||||4f4e";
    char header[128];
    snprintf(header, sizeof(header), UPDATE_LINE "%zu", strlen(NONCE) + strlen(tail));
    expect(s, header, "");
    expect(s, "CONNECTOR DATA " MARKER " " NONCE, "");
    assert(!rtbbs(s)->presentation.pager_enabled);
    Response reply;
    char last[128];
    snprintf(last, sizeof(last), DATA_LINE "%s", tail);
    receive_line(s, last, 1, &reply);
    assert(strstr(reply.text, "CONNECTOR UPDATE " NONCE " 1 0 0 0 ") == reply.text);
    assert(!s->connection.connector_block.data && rtbbs(s)->presentation.pager_enabled);
}

static void interrupted_update(Session *s) {
    expect(s, UPDATE_LINE "4", "");
    expect(s, DATA_LINE "ab", "");
    Response reply;
    receive_line(s, SYNC_LINE, 1, &reply);
    assert(!reply.written && !s->connection.connector_block.data);
    assert(!s->core.active && s->core.closing);
}

void session_connector_test(void) {
    Session *s = calloc(1, sizeof(*s));
    SessionRtbbsState *ui = calloc(1, sizeof(*ui));
    if (!s || !ui) {
        abort();
    }
    s->ui_binding.state = ui;
    s->core.active = 1;
    negotiation(s);
    sync_state(s);
    file_blocks(s);
    literal_input(s);
    web_block(s);
    interrupted_update(s);
    free(ui);
    free(s);
}
