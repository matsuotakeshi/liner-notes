/* CONNECTOR UPDATE frames stop at a busy queue. No worker or live account is needed. */
#include "session_internal.h"
#include "transfer_protocol.h"
#include "vault_commands.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NONCE "0123456789abcdef0123456789abcdef"
#define SYNTAX "ERR connector update syntax\r\n"
#define BUSY "ERR board busy\r\n"
#define LOGIN "ERR login required\r\n"

typedef struct {
    char data[512];
    unsigned writes;
} Reply;

static int capture_reply(void *context, const char *text, size_t size) {
    Reply *reply = context;
    assert(!reply->writes && size < sizeof(reply->data));
    memcpy(reply->data, text, size);
    reply->data[size] = 0;
    reply->writes++;
    return 1;
}

/** Compare the whole envelope and the hex-encoded message, including CRLF. */
static void check_update(const Reply *reply, int ok, unsigned id, unsigned revision, int audit,
                         const char *message) {
    char expected[sizeof(reply->data)];
    int header = snprintf(expected, sizeof(expected), "CONNECTOR UPDATE " NONCE " %d %u %u %d ", ok,
                          id, revision, audit);
    assert(header > 0 && (size_t)header + 2 * strlen(message) + 3 <= sizeof(expected));
    size_t used = (size_t)header;
    for (const unsigned char *p = (const unsigned char *)message; *p; p++) {
        snprintf(expected + used, 3, "%02x", (unsigned)*p);
        used += 2;
    }
    memcpy(expected + used, "\r\n", 3);
    assert(reply->writes == 1 && !strcmp(reply->data, expected));
}

static void check_reply(const Reply *reply, int ok, const char *message) {
    check_update(reply, ok, 0, 0, 0, message);
}

static void send_update(Session *s, const char *fields, int ok, const char *message) {
    char payload[2 * 8193 + 128];
    int length = snprintf(payload, sizeof(payload), NONCE "|%s", fields);
    assert(length > 0 && (size_t)length < sizeof(payload));
    Reply reply = {0};
    s->connection.io = (SessionIO){.write = capture_reply, .context = &reply};
    session_impl_web_update(s, payload);
    s->connection.io = (SessionIO){0};
    check_reply(&reply, ok, message);
    assert(s->core.active && s->core.pending);
    assert(!s->connection.connector_update_nonce[0]);
    assert(s->connection.connector_menu_mode == -1);
    assert(!s->connection.connector_finish_editor && !s->connection.connector_batch_update);
}

static void frame_order(Session *s) {
    /* Splitting precedes the availability check. Decoding follows it. */
    s->connection.door = 1;
    send_update(s, "board.seen|0|1", 0, SYNTAX);
    send_update(s, "board.seen|00|1|0|0||||", 0, "ERR connector busy\r\n");
    send_update(s, "board.retitle|0|1|0|0||||00", 0, "ERR connector busy\r\n");
    s->connection.door = 0;
    send_update(s, "board.seen|00|1|0|0||||", 0, SYNTAX);
    send_update(s, "board.seen|0|01|0|0||||", 0, BUSY);
    send_update(s, "board.seen|0|01|00|0||||", 0, SYNTAX);
    send_update(s, "board.seen|0|01|0|00||||", 0, SYNTAX);
    send_update(s, "board.seen|0|1|0|0|||||", 0, SYNTAX);
}

static void invalid_frames(Session *s) {
    static const char *const invalid[] = {
        "board.seen|0|1",
        "board.seen|1025|1|0|0||||",
        "board.seen|0|4294967296|0|0||||",
        "board.seen|0|1|0|2||||",
        "board.seen|0|1|0|0|1|||",
        "board.seen|0|1|0|0||61||",
        "board.seen|0|1|0|0|||61|",
        "board.retitle|0|1|0|0||||",
        "board.retitle|0|1|0|0||||0",
        "board.retitle|0|1|0|0||||00",
        "board.retitle|0|1|0|0||||610062",
        "board.retitle|0|1|0|0||||61A0",
        "board.retitle|0|1|0|0||||614A",
        "article|1|0|0|0|||4100|420d0a",
        "mail|0|0|0|0||610062|41|420d0a",
        "mail|0|0|0|0||412d|41|420d0a",
        "board.retitle|0|1|0|0||||GG",
        "board.retitle|0|1|0|0||||FF",
        "board.retitle|0|1|0|0||||610d0a",
        "board.retitle|0|1|0|0||||c080",
        "board.retitle|0|1|0|0||||e381",
        "board.retitle|0|1|0|0||||eda080",
        "board.retitle|0|1|0|0||||f4908080",
        "article|1|0|0|0|||41|42",
        "article|1|0|0|0|||41|420d",
        "article|1|0|0|0|||41|420a",
        "article|1|0|0|0|||41|420d0a43",
        "article|1|0|0|0|||41|420a430d0a",
        "article|1|0|0|0|||41|420d430d0a",
        "article|1|0|0|0|||41|4209430d0a",
        "article|1|0|0|0|||41|420d0ac29f0d0a",
        "article|1|0|0|0|||41|420d0ae3810d0a",
        "article|1|0|0|0|||410d0a|420d0a",
        "mail|0|0|0|0|2,2|61|41|420d0a",
        "mail|0|0|0|0|2,|61|41|420d0a",
        "mail|0|0|0|0|,2|61|41|420d0a",
        "mail|0|0|0|0|2,,3|61|41|420d0a",
        "mail|0|0|0|0|2,03,002|61|41|420d0a",
        "mail|0|0|0|0|3,0|61|41|420d0a",
        "mail|0|0|0|0|3, 4|61|41|420d0a",
        "mail|0|0|0|0|3,4x|61|41|420d0a",
        "mail|0|0|0|0|3,2147483647|61|41|420d0a",
        "mail|0|0|0|0|1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17|61|41|420d0a",
        "admin.level|0|1|0|1||||36",
        "admin.move|0|1|0|1||||",
        "admin.group|0|1|101|0||||",
        "admin.group_move|0|101|1|1||||",
        "admin.board_group|0|1|2|1||||30",
        "admin.file_name|0|0|0|0|||617c62|41",
        "admin.application_set|0|1|0|0|||626164|41",
        "admin.application_set|0|0|0|0|||68616e646c65|41",
        "admin.profile|0|7|0|0|||7379736f706e6f7465|41",
        "profile.visibility|0|0|0|0|||62696f|78",
        "profile.visibility|0|0|0|0|||62696f|70726976617465",
        "file.rename|0|1|0|0||||",
        "file.batch_match|0|0|0|0|||617c62|2a",
        "file.batch_match|0|0|0|0|||61|617c62",
        "file.batch_match|0|0|0|0|||61|",
        "file.batch_match|0|0|0|0||||2a",
        "mail.notify|0|0|0|0||||6f6e",
        "topic.post|0|2|0|0||||61",
        "conference.create|0|0|0|0||||61",
        "settings.menu|0|0|0|0||||42",
        "settings.unknown|0|0|0|0||||",
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); i++) {
        send_update(s, invalid[i], 0, SYNTAX);
    }
}

static void confirmation(Session *s) {
    static const char *const names[] = {
        "board.withdraw",  "board.draft_delete", "admin.hide",
        "admin.restore",   "admin.approve",      "admin.reject",
        "admin.suspend",   "admin.delete_user",  "admin.board_delete_tree",
        "mail.delete",     "mail.drop",          "file.delete",
        "file.restore",    "file.upload_cancel", "mail.upload_cancel",
        "admin.disconnect"};
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++) {
        for (int confirmed = 0; confirmed <= 1; confirmed++) {
            char fields[128];
            int n = snprintf(fields, sizeof(fields), "%s|0|2|0|%d||||", names[i], confirmed);
            assert(n > 0 && (size_t)n < sizeof(fields));
            send_update(s, fields, 0, confirmed ? BUSY : SYNTAX);
        }
    }
    send_update(s, "admin.announce|0|0|0|1||||41", 0, BUSY);
    send_update(s, "admin.announce|0|2|0|1||||41", 0, SYNTAX);
    send_update(s, "admin.announce|0|0|0|0||||41", 0, SYNTAX);
    send_update(s, "admin.announce|0|0|0|1||||", 0, SYNTAX);
    send_update(s, "admin.disconnect|0|2|0|1||||41", 0, SYNTAX);
    send_update(s, "admin.disconnect|0|0|0|1||||", 0, SYNTAX);
    send_update(s, "admin.shutdown_cancel|0|0|0|1||||", 0, BUSY);
    send_update(s, "admin.shutdown_cancel|0|1|0|1||||", 0, SYNTAX);
    send_update(s, "admin.shutdown_cancel|0|0|0|1||||41", 0, SYNTAX);
    send_update(s, "admin.shutdown_can|0|0|0|1||||", 0, SYNTAX);
    send_update(s, "admin.shutdown|0|86400|0|1||||41", 0, BUSY);
    send_update(s, "admin.shutdown|0|86401|0|1||||41", 0, SYNTAX);
    send_update(s, "admin.shutdown_now|0|0|0|0||||", 0, SYNTAX);
    send_update(s, "admin.shutdown_now|0|0|0|1||||", 0, BUSY);
    send_update(s, "board.seen|0|2|0|1||||", 0, SYNTAX);
}

static void local_settings(Session *s) {
    SessionRtbbsState *ui = rtbbs(s);
    s->core.user = 0;
    /* Only known local settings check login before validating arguments. */
    send_update(s, "settings.dimensions|0|19|5|0||||", 0, LOGIN);
    send_update(s, "settings.lang|0|0|0|1||||6a61", 0, LOGIN);
    send_update(s, "settings.protocolx|0|0|0|0||||", 0, SYNTAX);
    send_update(s, "settings.load|0|0|0|0||||78", 0, SYNTAX);
    send_update(s, "settings.save|0|0|0|0||||", 0, LOGIN);
    s->core.user = 4;
    send_update(s, "settings.load|0|0|0|0||||", 0, BUSY);
    send_update(s, "settings.save|0|0|0|0||||", 0, BUSY);
    send_update(s, "settings.buffer_clear|0|0|0|1||||", 0, BUSY);
    send_update(s, "settings.dimensions|0|20|5|0||||", 1, "PREFERENCES UPDATED\r\n");
    send_update(s, "settings.dimensions|0|19|6|0||||", 0, SYNTAX);
    send_update(s, "settings.dimensions|0|80|24|0||||78", 0, SYNTAX);
    assert(s->connection.columns == 20 && s->connection.rows == 5);
    send_update(s, "settings.lang|0|0|0|0||||4a41", 1, "PREFERENCES UPDATED\r\n");
    send_update(s, "settings.lang|0|0|1|0||||656e", 0, SYNTAX);
    assert(ui->presentation.ui.language == LANGUAGE_JA);
    send_update(s, "settings.checkmode|0|0|0|0||||4155544f", 1, "PREFERENCES UPDATED\r\n");
    send_update(s, "settings.checkmode|0|0|0|0||||6d616e75616c", 0, SYNTAX);
    assert(ui->reading.check.automatic);
    send_update(s, "settings.checkmode|0|0|0|0||||4d414e55414c", 1, "PREFERENCES UPDATED\r\n");
    send_update(s, "settings.checkmode|0|0|0|0||||4155544f20", 0, SYNTAX);
    assert(!ui->reading.check.automatic);
    send_update(s, "settings.checkmode|0|0|0|0||||4155544f", 1, "PREFERENCES UPDATED\r\n");
    send_update(s, "settings.protocol|0|0|0|0||||584d4f44454d", 1, "PREFERENCES UPDATED\r\n");
    send_update(s, "settings.protocol|0|1|0|0||||5a4d4f44454d", 0, SYNTAX);
    send_update(s, "settings.protocol|0|0|0|0||||7a6d6f64656d", 0, SYNTAX);
    assert(s->connection.transfer_protocol == PROTOCOL_XMODEM);
}

static void editor_mode(Session *s) {
    SessionEditor *editor = &rtbbs(s)->editor;
    editor->editor_input = RT_EDITOR_APPEND;
    editor->editor_at = 5;
    send_update(s, "settings.editor|0|0|0|0||||6c696e65", 0, SYNTAX);
    send_update(s, "settings.editor|0|0|0|0||||4c494e4520", 0, SYNTAX);
    assert(!editor->editor_line && editor->editor_input == RT_EDITOR_APPEND &&
           editor->editor_at == 5);
    send_update(s, "settings.editor|0|0|0|0||||4c494e45", 1, "PREFERENCES UPDATED\r\n");
    assert(editor->editor_line && !editor->editor_input && editor->editor_at == 1);
    editor->editor_input = RT_EDITOR_INSERT;
    editor->editor_at = 5;
    send_update(s, "settings.editor|0|0|0|0||||42455441", 1, "PREFERENCES UPDATED\r\n");
    assert(!editor->editor_line && !editor->editor_input && editor->editor_at == 1);
    assert(!editor->editing);
}

static void state_checks(Session *s) {
    s->connection.door = 1;
    send_update(s, "board.seen|0|1|0|0||||", 0, "ERR connector busy\r\n");
    s->connection.door = 0;
    s->core.user = 0;
    send_update(s, "file.batch_add|0|3|0|0||||", 0, LOGIN);
    send_update(s, "settings.pager|0|0|0|0||||4f4e", 0, LOGIN);
    send_update(s, "mail.delete|0|1|0|1||||", 0, LOGIN);
    assert(!rtbbs(s)->presentation.pager_enabled && !rtbbs(s)->files.batch.count);
    s->core.user = 4;
    s->core.board_enabled = 0;
    send_update(s, "board.seen|0|1|0|0||||", 0, "ERR no board\r\n");
    send_update(s, "mail.delete|0|1|0|1||||", 0, BUSY);
    s->core.board_enabled = 1;
    send_update(s, "settings.pager|0|0|0|0||||4f4e", 1, "PREFERENCES UPDATED\r\n");
    send_update(s, "settings.pager|0|0|0|0||||78", 0, SYNTAX);
    assert(rtbbs(s)->presentation.pager_enabled);
    /* Web waits for an accepted change. Neither a busy worker nor invalid
     * spelling changes the visible menu. */
    send_update(s, "settings.menu|0|0|0|0||||424547494e4e4552", 0, BUSY);
    send_update(s, "settings.menu|0|0|0|0||||5354414e44415244", 0, BUSY);
    send_update(s, "settings.menu|0|0|0|0||||455850455254", 0, BUSY);
    send_update(s, "settings.menu|0|0|0|0||||657870657274", 0, SYNTAX);
    send_update(s, "settings.menu|0|0|0|0||||45585045525420", 0, SYNTAX);
    assert(!rtbbs(s)->presentation.menu_mode);
    send_update(s, "file.batch_add|0|3|0|0||||", 1, "BATCH UPDATED\r\n");
    assert(rtbbs(s)->files.batch.count == 1 && rtbbs(s)->files.batch.ids[0] == 3);
    BatchSelection *batch = &rtbbs(s)->files.batch;
    send_update(s, "file.batch_copy|0|0|0|0||||646f6373", 0, SYNTAX);
    assert(!batch->copy_path[0]);
    send_update(s, "file.batch_copy|0|0|0|1||||646f6373", 0, BUSY);
    assert(!strcmp(batch->copy_path, "docs") && !batch->copied[0]);
    assert(!batch_copy_complete(batch));
    send_update(s, "file.batch_clear|0|3|0|0||||", 0, SYNTAX);
    send_update(s, "file.batch_add|0|0|0|0||||", 0, SYNTAX);
    send_update(s, "file.batch_add|0|2147483647|0|0||||", 0, SYNTAX);
    send_update(s, "file.batch_remove|0|0|0|0||||", 0, SYNTAX);
    send_update(s, "file.batch_remove|0|2147483647|0|0||||", 0, SYNTAX);
    send_update(s, "file.batch_remove|0|2147483646|0|0||||", 1, "BATCH UPDATED\r\n");
    send_update(s, "file.batch_add|0|3|0|0||||", 1, "BATCH UPDATED\r\n");
    assert(batch->count == 1 && batch->ids[0] == 3 && batch->copied[0]);
    send_update(s, "file.batch_copy|0|0|0|1||||", 0, SYNTAX);
    assert(!strcmp(batch->copy_path, "docs") && batch->copied[0]);
    send_update(s, "file.batch_copy|0|0|0|1||||646f6373", 1, "BATCH COPY COMPLETE\r\n");
    assert(batch->copied[0] && !batch->done[0]);
    send_update(s, "file.batch_copy|0|0|0|1||||6e6577", 0, BUSY);
    assert(!strcmp(batch->copy_path, "new") && !batch->copied[0]);
    send_update(s, "file.batch_clear|0|0|0|1||||", 0, SYNTAX);
    assert(rtbbs(s)->files.batch.count == 1);
    send_update(s, "file.batch_clear|0|0|0|0||||", 1, "BATCH UPDATED\r\n");
    assert(!rtbbs(s)->files.batch.count);
    rtbbs(s)->conversation.chatting = 1;
    rtbbs(s)->conversation.talk_lost = 1;
    send_update(s, "chat_send|0|0|0|0||||61", 0, "CHAT ERROR target\r\n");
    rtbbs(s)->conversation.talk_lost = 0;
    send_update(s, "chat_send|0|0|0|0||||61", 0, BUSY);
    rtbbs(s)->conversation.chatting = 0;
}

/** Keep the menu unchanged on rejection and consume each completion only once. */
static void menu_completion(Session *s) {
    OperationResult *result = calloc(1, sizeof(*result));
    if (!result) {
        abort();
    }
    for (int success = 0; success <= 1; success++) {
        Reply reply = {0};
        s->connection.io = (SessionIO){.context = &reply, .write = capture_reply};
        s->connection.connector_menu_mode = 2;
        strcpy(s->connection.connector_update_nonce, NONCE);
        SessionResultView view = {.status = success ? SESSION_RESULT_OK : SESSION_RESULT_FAILED};
        assert(session_impl_web_update_result(s, result, view));
        assert(s->connection.connector_menu_mode == -1 && !s->connection.connector_update_nonce[0]);
        assert(rtbbs(s)->presentation.menu_mode == (success ? 2 : 0));
        assert(!session_impl_web_update_result(s, result, view));
        check_reply(&reply, success, "");
        s->connection.io = (SessionIO){0};
    }
    free(result);
}

/** Only a successful MATCH receipt can replace the caller's current selection. */
static void match_completion(Session *s) {
    OperationResult *result = calloc(1, sizeof(*result));
    if (!result) {
        abort();
    }
    BatchSelection *batch = &rtbbs(s)->files.batch;
    assert(batch_add_sized(batch, 31, BATCH_CAPACITY, 256));
    batch_downloaded(batch, 31);
    uint32_t next = 0;
    assert(batch_copy_begin(batch, "dest", &next) == 1 && next == 31);
    assert(batch_copy_complete(batch) == 0 && batch->copied[0]);
    result->feedback.count = 2;
    result->feedback.ids[0] = 9;
    result->feedback.ids[1] = 7;
    for (int step = 0; step < 3; step++) {
        Reply reply = {0};
        s->connection.io = (SessionIO){.context = &reply, .write = capture_reply};
        strcpy(s->connection.connector_update_nonce, NONCE);
        s->connection.connector_batch_update = WEB_BATCH_MATCH;
        result->feedback.batch_match = step != 1;
        SessionResultView view = {.status = step ? SESSION_RESULT_OK : SESSION_RESULT_FAILED};
        assert(session_impl_web_update_result(s, result, view));
        assert(!s->connection.connector_batch_update && !s->connection.connector_update_nonce[0]);
        assert(!strcmp(batch->copy_path, "dest"));
        if (step == 2) {
            check_reply(&reply, 1, "BATCH UPDATED\r\n");
            assert(batch->count == 2 && batch->ids[0] == 9 && batch->ids[1] == 7);
            assert(!batch->sizes[0] && !batch->done[0] && !batch->copied[0] && !batch->copy_at);
        } else {
            check_reply(&reply, step, "");
            assert(batch->count == 1 && batch->ids[0] == 31 && batch->sizes[0] == 256);
            assert(batch->done[0] && batch->copied[0] && batch->copy_at == 1);
        }
        s->connection.io = (SessionIO){0};
    }
    free(result);
}

/** A busy continuation must keep the first receipt and leave the second file retryable. */
static void copy_completion(Session *s) {
    OperationResult *result = calloc(1, sizeof(*result));
    if (!result) {
        abort();
    }
    BatchSelection *batch = &rtbbs(s)->files.batch;
    batch_reset(batch);
    assert(batch_add(batch, 11, BATCH_CAPACITY) && batch_add(batch, 17, BATCH_CAPACITY));
    batch_downloaded(batch, 17);
    assert(s->core.pending);
    for (int step = 0; step < 4; step++) {
        uint32_t next;
        assert(batch_copy_begin(batch, "dest", &next) == 1);
        assert(next == (step == 3 ? 17u : 11u));
        Reply reply = {0};
        s->connection.io = (SessionIO){.context = &reply, .write = capture_reply};
        strcpy(s->connection.connector_update_nonce, NONCE);
        s->connection.connector_batch_update = WEB_BATCH_COPY;
        result->feedback.file_copied = step != 1;
        SessionResultView view = {.status = step ? SESSION_RESULT_OK : SESSION_RESULT_FAILED};
        assert(session_impl_web_update_result(s, result, view));
        assert(!session_impl_web_update_result(s, result, view));
        assert(!s->connection.connector_batch_update && !s->connection.connector_update_nonce[0]);
        assert(!batch->done[0] && batch->done[1] && !strcmp(batch->copy_path, "dest"));
        assert(batch->copied[0] == (step >= 2) && batch->copied[1] == (step == 3));
        if (step < 2) {
            check_reply(&reply, step, "");
        } else if (step == 2) {
            check_reply(&reply, 0, BUSY);
        } else {
            check_reply(&reply, 1, "BATCH COPY COMPLETE\r\n");
        }
        s->connection.io = (SessionIO){0};
    }
    free(result);
}

static void vault_value_limits(Session *s) {
    static const struct {
        const char *prefix;
        size_t bytes;
    } cases[] = {
        {"file.desc|0|7|0|0||||", 240},
        {"file.rename|0|7|0|0||||", 100},
        {"admin.file_name|0|0|0|0|||61|", 80},
        {"file.batch_match|0|0|0|0|||61|", 80},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        char fields[544];
        size_t start = strlen(cases[i].prefix);
        size_t end = start + 2 * cases[i].bytes;
        assert(end + 2 < sizeof(fields));
        strcpy(fields, cases[i].prefix);
        memset(fields + start, '6', end - start);
        fields[end] = 0;
        send_update(s, fields, 0, BUSY);
        strcpy(fields + end, "66");
        send_update(s, fields, 0, SYNTAX);
    }
}

static void vault_path_limits(Session *s) {
    char path[99] = {0};
    memset(path, '6', 98); /* 49 hex-encoded bytes */
    for (size_t skip = 0; skip <= 2; skip += 2) {
        char fields[160];
        const char *reply = skip ? BUSY : SYNTAX;
        snprintf(fields, sizeof(fields), "file.category|0|7|0|0||||%s", path + skip);
        send_update(s, fields, 0, reply);
        snprintf(fields, sizeof(fields), "file.copy|0|7|0|0||||%s", path + skip);
        send_update(s, fields, 0, reply);
        snprintf(fields, sizeof(fields), "admin.file_name|0|0|0|0|||%s|41", path + skip);
        send_update(s, fields, 0, reply);
        snprintf(fields, sizeof(fields), "file.batch_match|0|0|0|0|||%s|2a", path + skip);
        send_update(s, fields, 0, reply);
    }
}

static void guide_limits(Session *s) {
    SessionEditor *editor = &rtbbs(s)->editor;
    editor->editing = 1;
    editor->draft.op = 'Y';
    editor->draft.action = VAULT_CMD_BOARDGUIDE;
    strcpy(editor->draft.title, "games");
    char fields[2 * 8193 + 64] = "editing|0|0|0|0|||41|";
    char *body = fields + strlen(fields);
    /* 128 hex-encoded lines of 62 letters and CRLF. */
    for (int i = 0; i < 128; i++) {
        memset(body, '4', 124);
        memcpy(body + 124, "0d0a", 4);
        body += 128;
    }
    *body = 0;
    send_update(s, fields, 0, BUSY);
    strcpy(body - 4, "610d0a");
    send_update(s, fields, 0, SYNTAX);
    assert(editor->editing && !strcmp(editor->draft.title, "games"));
    editor->editing = 0;
    memset(&editor->draft, 0, sizeof(editor->draft));
}

/** Only the saved editor may choose the target. Rejected submissions keep it open. */
static void editing_frames(Session *s) {
    SessionRtbbsState *ui = rtbbs(s);
    SessionEditor *editor = &ui->editor;
    editor->editing = 1;
    editor->draft.op = 'm';
    editor->draft.number = 7;
    editor->draft.cursor = 19;
    send_update(s, "editing|0|0|0|0|1,2||41|420d0a", 0, BUSY);
    send_update(s, "editing|0|0|0|1|1,2||41|420d0a", 0, BUSY);
    send_update(s, "editing|0|0|0|1|||41|", 0, SYNTAX);
    send_update(s, "editing|1|0|0|0|||41|420d0a", 0, SYNTAX);
    send_update(s, "editing|0|2|0|0|||41|420d0a", 0, SYNTAX);
    assert(editor->draft.number == 7 && editor->draft.cursor == 19);

    editor->draft.op = '?';
    send_update(s, "editing|0|0|0|0|||41|420d0a", 0, BUSY);
    send_update(s, "editing|0|0|0|1|||41|420d0a", 0, SYNTAX);
    send_update(s, "editing|0|0|0|0|1||41|420d0a", 0, SYNTAX);
    assert(!ui->conversation.sysop_mail.pending);

    for (const char *op = "()Y"; *op; op++) {
        editor->draft.op = *op;
        send_update(s, "editing|0|0|0|0|||41|", 0, BUSY);
        send_update(s, "editing|0|0|0|0|1||41|420d0a", 0, SYNTAX);
    }
    editor->draft.op = 'P';
    send_update(s, "editing|0|0|0|0|||41|420d0a", 0, BUSY);
    send_update(s, "editing|0|0|0|1|||41|420d0a", 0, BUSY);
    send_update(s, "editing|0|0|0|0|1||41|420d0a", 0, SYNTAX);
    assert(editor->editing && editor->draft.op == 'P');
    editor->editing = 0;
    memset(&editor->draft, 0, sizeof(editor->draft));
}

static void accepted_frames(Session *s) {
    static const char *const fields[] = {
        "admin.move|0|1|2|1||||",
        "admin.level|0|1|0|1||||35",
        "admin.application_set|0|1|0|0|||66726f6d626273|41",
        "admin.application_set|0|1|0|0|||68616e646c65|41",
        "admin.application_set|0|7|0|0|||7379736f706e6f7465|41",
        "admin.profile|0|7|0|0|||68616e646c65|41",
        "admin.file_name|0|0|0|0|||646f6373|41",
        "admin.file_sigop|0|0|0|1|||646f6373|31",
        "admin.board_group|0|1|2|1||||33",
        "board.retitle|0|1|0|0||||e38182",
        "board.retitle|0|1|0|0||||614a",
        "mail|0|0|0|0||6162|41|420d0a",
        "mail|0|0|0|0||615f2d30|41|420d0a",
        "board.draft_delete|0|4294967295|0|1||||",
        "mail.draft_delete|0|4294967295|0|1||||",
        "mail.notify|0|0|0|0||||4f4646",
        "file.batch_match|0|0|0|0|||646f6373|2a",
        "profile.visibility|0|0|0|0|||62696f|50524956415445",
        "profile.visibility|0|0|0|0|||6269727468646179|4d4f4e5448444159",
        "topic.post|0|0|0|0||||61",
        "conference.post|0|1|0|0||||61",
        "article|1|0|0|0|||41|420d0a",
        "article|1|0|0|0|||41|0d0a",
        "article|1|0|0|0|||e38182|0d0ae381820d0a0d0af09f8c800d0a",
        "mail|0|0|0|0|1,2|61|41|420d0a",
        "mail|0|0|0|0|2147483646,0002,1|61|41|420d0a",
        "mail|0|0|0|0|1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16|61|41|420d0a",
        "chat.receive|0|0|0|0||||4f4e",
        "chat.mute|0|0|0|0||||61",
    };
    for (size_t i = 0; i < sizeof(fields) / sizeof(*fields); i++) {
        send_update(s, fields[i], 0, BUSY);
    }
}

/** A failed submission keeps the draft for retry. A successful mail clears it
 * and returns the worker's ID and revision, even when the audit write failed. */
static void editor_completion(Session *s) {
    SessionRtbbsState *ui = rtbbs(s);
    OperationResult *result = calloc(1, sizeof(*result));
    assert(result);
    strcpy(ui->editor.draft.body, "draft");
    ui->editor.editing = ui->editor.undo_available = 1;
    ui->editor.editor_input = RT_EDITOR_APPEND;
    ui->editor.draft_revision = 31;
    ui->mail_state.mail_revision = 42;
    result->selected = 7;
    result->draft_revision = 19;
    result->service_action = 'M';
    for (int sent = 0; sent <= 1; sent++) {
        Reply reply = {0};
        s->connection.io = (SessionIO){.context = &reply, .write = capture_reply};
        strcpy(s->connection.connector_update_nonce, NONCE);
        s->connection.connector_finish_editor = 1;
        ui->conversation.sysop_mail.pending = 1;
        SessionResultView view = {.status = sent ? SESSION_RESULT_OK : SESSION_RESULT_FAILED};
        if (sent) {
            result->mail_id = 99;
            result->mail_revision = 53;
            result->feedback.audit_failed = 1;
        }
        assert(session_impl_web_update_result(s, result, view));
        assert(!s->connection.connector_finish_editor && !s->connection.connector_update_nonce[0]);
        assert(!ui->conversation.sysop_mail.pending);
        if (!sent) {
            check_update(&reply, 0, 7, 19, 0, "");
            assert(ui->editor.editing && ui->editor.undo_available);
            assert(!strcmp(ui->editor.draft.body, "draft"));
            assert(ui->editor.draft_revision == 31 && ui->mail_state.mail_revision == 42);
        } else {
            check_update(&reply, 1, 99, 53, 1, "");
            assert(!ui->editor.editing && !ui->editor.undo_available);
            assert(!*ui->editor.draft.body && ui->editor.editor_input == RT_EDITOR_IDLE);
            assert(!ui->editor.draft_revision && !ui->mail_state.mail_revision);
        }
        assert(!session_impl_web_update_result(s, result, view));
        s->connection.io = (SessionIO){0};
    }
    free(result);
}

static void conference_completion(Session *s) {
    OperationResult *result = calloc(1, sizeof(*result));
    assert(result);
    result->selected = 23;
    result->page.kind = OPERATION_PAGE_CONFERENCE;
    ConferenceReply *page = &result->page.data.conference;
    page->room = 11;
    page->position = 37;
    for (int step = 0; step < 3; step++) {
        Reply reply = {0};
        s->connection.io = (SessionIO){.context = &reply, .write = capture_reply};
        strcpy(s->connection.connector_update_nonce, NONCE);
        page->action = step == 1 ? CONFERENCE_CREATE : CONFERENCE_POST;
        page->status = step ? CONFERENCE_OK : CONFERENCE_STORAGE;
        SessionResultView view = {.status = step ? SESSION_RESULT_OK : SESSION_RESULT_FAILED};
        assert(session_impl_web_update_result(s, result, view));
        unsigned id = !step ? 23 : step == 1 ? 11 : 37;
        check_update(&reply, !!step, id, 0, 0, step ? "" : "ERR conference storage\r\n");
        s->connection.io = (SessionIO){0};
    }
    free(result);
}

void web_update_test(void) {
    Session *s = calloc(1, sizeof(*s));
    SessionRtbbsState *ui = calloc(1, sizeof(*ui));
    if (!s || !ui) {
        abort();
    }
    s->ui_binding.state = ui;
    s->connection.connector_menu_mode = -1;
    s->core.active = 1;
    s->core.pending = 1;
    s->core.user = 4;
    s->core.board_enabled = 1;
    s->core.board = 2;
    local_settings(s);
    editor_mode(s);
    frame_order(s);
    invalid_frames(s);
    vault_path_limits(s);
    vault_value_limits(s);
    guide_limits(s);
    editing_frames(s);
    accepted_frames(s);
    confirmation(s);
    state_checks(s);
    menu_completion(s);
    match_completion(s);
    copy_completion(s);
    editor_completion(s);
    conference_completion(s);
    Reply reply = {0};
    s->connection.io = (SessionIO){.write = capture_reply, .context = &reply};
    char malformed[] = "wrong|board.seen|0|1|0|0||||";
    session_impl_web_update(s, malformed);
    assert(!s->core.active && s->core.closing && !reply.writes);
    free(ui);
    free(s);
}
