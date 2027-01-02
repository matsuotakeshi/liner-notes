/* Inspect the prepared request before the busy Session Core rejects submission. */
#include "session_internal.h"
#include "session_transfer_input.h"
#include "session_batch_request.h"
#include "session_vault_request.h"
#include "session_display.h"
#include "vault_commands.h"
#include "vault_types.h"
#include "transfer_protocol.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int op;
    int action;
    int armed;
    uint32_t number;
    char body[VAULT_CATEGORY_BYTES + 1 + BOARD_TITLE + 1];
    char output[1024];
} TransferTrace;

static void observe_request(Session *s, OperationRequest *request) {
    TransferTrace *trace = s->connection.io.context;
    assert(!trace->op && strlen(request->body) < sizeof(trace->body));
    trace->armed = s->connection.zmodem_start;
    trace->op = request->op;
    trace->action = request->action;
    trace->number = request->number;
    strcpy(trace->body, request->body);
}

static int capture_transfer(void *context, const char *data, size_t bytes) {
    TransferTrace *trace = context;
    size_t used = strlen(trace->output);
    assert(bytes < sizeof(trace->output) - used);
    memcpy(trace->output + used, data, bytes);
    trace->output[used + bytes] = 0;
    return 1;
}

static void emit_transfer(Session *s, const char *message) {
    session_impl_queue_text(s, message);
}

enum { ROUTE_UNHANDLED, ROUTE_TRANSFER, ROUTE_MAIL_BATCH };

/** The two handlers have different positions in the terminal command chain. */
static TransferTrace run_command(Session *s, const char *command, int handler) {
    char line[640];
    assert(strlen(command) < sizeof(line));
    strcpy(line, command);
    TransferTrace trace = {0};
    s->connection.io = (SessionIO){.write = capture_transfer, .context = &trace};
    int result = ROUTE_UNHANDLED;
    if (session_impl_transfer_command(s, line)) {
        result = ROUTE_TRANSFER;
    } else if (session_impl_mail_batch_command(s, line)) {
        result = ROUTE_MAIL_BATCH;
    }
    s->connection.io = (SessionIO){0};
    assert(result == handler && !s->core.pending && !s->connection.zmodem_start);
    if (trace.op) {
        assert(!strcmp(trace.output, "ERR board busy\r\n"));
    }
    return trace;
}

typedef struct {
    const char *payload;
    size_t size;
    int prepared, rejected;
} FrameTrace;

static void observe_frame(Session *s, OperationRequest *q) {
    FrameTrace *trace = s->connection.io.context;
    assert(!trace->prepared);
    trace->prepared = 1;
    if (trace->payload[0] == 'L') {
        assert(q->op == '$' && !strcmp(q->body, trace->payload + 1));
    } else {
        assert(q->op == '^' && q->action == trace->payload[0]);
        assert(q->number == 0x12345678 && q->cursor == 0x9abcdef0);
        assert(q->scope == (int)trace->size - 9);
        assert(!memcmp(q->body, trace->payload + 9, (size_t)q->scope));
    }
}

static int observe_frame_error(void *context, const char *data, size_t bytes) {
    FrameTrace *trace = context;
    static const char error[] = "TERR login required\r\n";
    assert(trace->prepared && !trace->rejected);
    assert(bytes == 5 + sizeof(error) - 1 && !memcmp(data + 5, error, sizeof(error) - 1));
    trace->rejected = 1;
    return 1;
}

/* Feed through the reader. Reject at Session Core before any worker can run. */
static void binary_requests(void) {
    static const SessionUiAdapter observer = {.prepare_request = observe_frame};
    static const struct {
        const char *payload;
        size_t size;
        int accepted;
    } cases[] = {
        {"LFILEGET 7 0", 12, 1},
        {"LFILEGET", 8, 1},
        {"LMFILEGET 7 0", 13, 0},
        {"LADMIN", 6, 0},
        {"LFILE 7", 7, 0},
        {"R\x12\x34\x56\x78\x9a\xbc\xde\xf0", 9, 1},
        {"W\x12\x34\x56\x78\x9a\xbc\xde\xf0\x61\0b", 12, 1},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        Session *s = calloc(1, sizeof(*s));
        assert(s);
        FrameTrace trace = {.payload = cases[i].payload, .size = cases[i].size};
        s->connection.io = (SessionIO){.write = observe_frame_error, .context = &trace};
        s->ui_binding.active = &observer;
        s->core.active = s->core.login_required = s->connection.binary = 1;
        unsigned char wire[64];
        size_t length;
        assert(connector_frame_encode(0, trace.payload, trace.size, CONNECTOR_FRAME_MAX, wire,
                                      sizeof(wire), &length));
        for (size_t j = 0; j + 1 < length; j++) {
            assert(!session_rtbbs_binary_byte(s, wire[j], 100));
            assert(!trace.prepared && !trace.rejected && s->core.active);
        }
        int accepted = cases[i].accepted;
        assert(session_rtbbs_binary_byte(s, wire[length - 1], 100) == (accepted ? 1 : -1));
        assert(trace.prepared == accepted && trace.rejected == accepted);
        assert(s->core.active == accepted && !s->core.pending);
        free(s);
    }
}

/* After decoding, size excludes the header. A queued worker owns its copy
 * even when the next frame immediately reuses the reader buffer. */
static void decoded_file_requests(void) {
    static const struct {
        unsigned char kind;
        size_t size;
        int accepted;
    } cases[] = {
        {'R', 0, 1},   {'R', 1, 0},        {'W', 0, 0},        {'W', 1, 1}, {'W', 768, 1},
        {'W', 769, 0}, {'W', SIZE_MAX, 0}, {'R', SIZE_MAX, 0}, {'D', 1, 0}, {'Q', 0, 0},
    };
    BoardRequest *q = malloc(sizeof(*q));
    assert(q);
    unsigned char data[769];
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        memset(q, 0, sizeof(*q));
        for (size_t j = 0; j < sizeof(data); j++) {
            data[j] = (unsigned char)j;
        }
        ConnectorFrame frame = {cases[i].kind, 42, UINT32_MAX, data, cases[i].size};
        assert(session_transfer_frame_request(&frame, q) == cases[i].accepted);
        if (!cases[i].accepted) {
            continue;
        }
        memset(data, 0xff, sizeof(data));
        assert(q->op == '^' && q->action == frame.kind);
        assert(q->number == 42 && q->cursor == UINT32_MAX && q->scope == (int)frame.size);
        for (size_t j = 0; j < frame.size; j++) {
            assert((unsigned char)q->body[j] == (unsigned char)j);
        }
    }
    free(q);
}

static void decoded_line_requests(void) {
    BoardRequest *q = calloc(1, sizeof(*q));
    assert(q);
    unsigned char data[CONNECTOR_FRAME_MAX];
    memset(data, '7', sizeof(data));
    memcpy(data, "FILEGET ", 8);
    ConnectorFrame frame = {.kind = 'L', .data = data, .size = sizeof(data) - 1};
    assert(session_transfer_frame_request(&frame, q));
    memset(data, 0, sizeof(data));
    assert(q->op == '$' && strlen(q->body) == sizeof(data) - 1);
    assert(!memcmp(q->body, "FILEGET ", 8) && q->body[sizeof(data) - 2] == '7');
    memset(data, '7', sizeof(data));
    memcpy(data, "FILEGET ", 8);
    const size_t rejected[] = {0, sizeof(data), SIZE_MAX};
    for (size_t i = 0; i < sizeof(rejected) / sizeof(*rejected); i++) {
        memset(q, 0, sizeof(*q));
        frame.size = rejected[i];
        assert(!session_transfer_frame_request(&frame, q));
    }
    free(q);
}

static void transfer_input_routes(void) {
    char line[] = "ZMAILUPLOADBATCH Mixed Case";
    RtbbsTransferInput input;
    assert(session_transfer_input(RT_TRANSFER_MAIL_BATCH, line, &input));
    assert(input.mode == MAIL_UPLOAD_BATCH && input.argument == strchr(line, ' ') + 1);
    assert(!session_transfer_input(RT_TRANSFER_DIRECT, line, &input));
    assert(!session_transfer_input(RT_TRANSFER_MAIL_ALIAS, "MAILRESUMEBATCH", &input));
    assert(input.mode == MAIL_UPLOAD_BATCH && input.argument == strchr(line, ' ') + 1);
    assert(session_transfer_input(RT_TRANSFER_MAIL_ALIAS, line + 1, &input));
    assert(input.mode == MAIL_UPLOAD_BATCH && !strcmp(input.argument, "Mixed Case"));

    assert(session_transfer_input(RT_TRANSFER_DIRECT, "ZUPLOADBATCH", &input));
    assert(input.mode == VAULT_UPLOAD_BATCH && !input.argument);
    assert(session_transfer_input(RT_TRANSFER_DIRECT, "ZUPLOADBATCH ", &input));
    assert(input.argument && !*input.argument);
    assert(!session_transfer_input(RT_TRANSFER_PROTOCOL, "UPLOADBATCH", &input));
    assert(!session_transfer_input(RT_TRANSFER_MAIL_LIST, "ZMAILDOWNLOADALL", &input));
    assert(session_transfer_input(RT_TRANSFER_MAIL_ALIAS, "MAILDOWNLOADALL", &input));
    assert(input.mode == MAIL_SEND_BATCH && !input.argument);
}

static void transfer_argument_views(void) {
    char line[] = "ZDOWNLOAD 007 Mixed name";
    RtbbsTransferInput input;
    RtbbsTransferArguments args;
    assert(session_transfer_input(RT_TRANSFER_DIRECT, line, &input));
    assert(session_transfer_arguments(RT_TRANSFER_DIRECT, input, &args));
    const char *name = strstr(line, "Mixed");
    assert(name && args.text == name && args.id == 7);
    assert(session_transfer_input(RT_TRANSFER_PROTOCOL, line + 1, &input));
    assert(!session_transfer_arguments(RT_TRANSFER_PROTOCOL, input, &args));
    assert(session_transfer_input(RT_TRANSFER_DIRECT, "ZUPLOADBATCH ", &input));
    assert(!session_transfer_arguments(RT_TRANSFER_DIRECT, input, &args));
    assert(session_transfer_input(RT_TRANSFER_MAIL_ALIAS, "MAILUPLOAD", &input));
    assert(!session_transfer_arguments(RT_TRANSFER_MAIL_ALIAS, input, &args));
    assert(args.text == name && args.id == 7 && !strcmp(name, "Mixed name"));

    assert(session_transfer_input(RT_TRANSFER_MAIL_LIST, "ZMAILDOWNLOADALL 009", &input));
    assert(session_transfer_arguments(RT_TRANSFER_MAIL_LIST, input, &args));
    assert(args.id == 9 && !*args.text);
    input.argument = "7 extra";
    assert(!session_transfer_arguments(RT_TRANSFER_MAIL_LIST, input, &args));
    input.argument = NULL;
    assert(!session_transfer_arguments(RT_TRANSFER_MAIL_LIST, input, &args));
    assert(args.id == 9 && !*args.text);
}

static void start_commands(Session *s) {
    static const struct {
        const char *command;
        int handler;
        int mode;
        uint32_t id;
        const char *text;
        int mail;
    } cases[] = {
        {"ZDOWNLOAD 2147483646 Alt Name", ROUTE_TRANSFER, 0, VAULT_ID_MAX, "Alt Name", 0},
        {"ZDOWNLOAD 7 ", ROUTE_TRANSFER, 0, 7, "", 0},
        {"ZDOWNLOAD 7  named", ROUTE_TRANSFER, 0, 7, " named", 0},
        {"ZUPLOAD", ROUTE_TRANSFER, 1, 0, "", 0},
        {"ZUPLOAD  name", ROUTE_TRANSFER, 1, 0, " name", 0},
        {"ZUPLOADIN games|Title", ROUTE_TRANSFER, 3, 0, "games|Title", 0},
        {"ZMAILUPLOAD photo", ROUTE_TRANSFER, 4, 0, "photo", 1},
        {"ZMAILDOWNLOAD 12", ROUTE_TRANSFER, 5, 12, "", 1},
        {"ZUPLOADBATCH", ROUTE_TRANSFER, 6, 0, "-", 0},
        {"ZRESUME", ROUTE_TRANSFER, 7, 0, "docs", 0},
        {"ZMAILRESUME", ROUTE_TRANSFER, 8, 0, "", 1},
        {"ZUPLOADBATCHRESUME", ROUTE_TRANSFER, 9, 0, "docs", 0},
        {"ZUPLOADBATCHRESUME games|File", ROUTE_TRANSFER, 9, 0, "games|File", 0},
        {"ZMAILUPLOADBATCH data", ROUTE_MAIL_BATCH, 11, 0, "data", 1},
        {"ZMAILRESUMEBATCH", ROUTE_MAIL_BATCH, 12, 0, "", 1},
    };
    strcpy(rtbbs(s)->files.vault.path, "docs");
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        s->connection.zmodem_protocol = 3;
        TransferTrace trace = run_command(s, cases[i].command, cases[i].handler);
        assert(trace.armed);
        assert(trace.op == '@' && trace.action == cases[i].mail);
        assert(!trace.number && !s->connection.zmodem_start);
        assert(!s->connection.zmodem_protocol && s->connection.zmodem_receive == cases[i].mode);
        assert(s->connection.zmodem_id == cases[i].id);
        assert(!strcmp(s->connection.zmodem_text, cases[i].text));
    }
    rtbbs(s)->files.vault.path[0] = 0;
    assert(run_command(s, "ZRESUME", ROUTE_TRANSFER).op == '@');
    assert(!strcmp(s->connection.zmodem_text, "-"));
    assert(run_command(s, "ZUPLOADBATCHRESUME", ROUTE_TRANSFER).op == '@');
    assert(!strcmp(s->connection.zmodem_text, "-"));
    strcpy(rtbbs(s)->files.vault.path, "docs");
    assert(run_command(s, "ZRESUME -|New|Name", ROUTE_TRANSFER).op == '@');
    assert(!strcmp(s->connection.zmodem_text, "-|New|Name"));
    assert(!strcmp(rtbbs(s)->files.vault.path, "docs"));
    unsigned previous = s->connection.transfer_protocol;
    s->connection.transfer_protocol = 1;
    TransferTrace trace = run_command(s, "ZDOWNLOAD 7", ROUTE_TRANSFER);
    assert(trace.op == '@' && !trace.number && s->connection.zmodem_id == 7);
    assert(!s->connection.zmodem_protocol && s->connection.transfer_protocol == 1);
    s->connection.transfer_protocol = previous;
}

static void argument_limits(Session *s) {
    static const struct {
        const char *prefix;
        size_t limit;
        int handler;
    } cases[] = {
        {"ZUPLOAD ", 80, ROUTE_TRANSFER},         {"ZDOWNLOAD 1 ", 80, ROUTE_TRANSFER},
        {"ZMAILUPLOAD ", 512, ROUTE_TRANSFER},    {"ZMAILDOWNLOAD 5 ", 512, ROUTE_TRANSFER},
        {"ZUPLOADIN ", 48, ROUTE_TRANSFER},       {"ZUPLOADIN a|", 240, ROUTE_TRANSFER},
        {"ZUPLOADBATCH a|", 287, ROUTE_TRANSFER}, {"ZMAILRESUMEBATCH ", 80, ROUTE_MAIL_BATCH},
        {"ZRESUME a|", 287, ROUTE_TRANSFER},      {"ZUPLOADBATCHRESUME ", 48, ROUTE_TRANSFER},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        char line[640];
        size_t prefix = strlen(cases[i].prefix);
        size_t end = prefix + cases[i].limit;
        assert(end + 1 < sizeof(line));
        strcpy(line, cases[i].prefix);
        memset(line + prefix, 'x', cases[i].limit);
        line[end] = 0;
        assert(run_command(s, line, cases[i].handler).op == '@');
        line[end] = 'y';
        line[end + 1] = 0;
        TransferTrace trace = run_command(s, line, cases[i].handler);
        assert(!trace.op);
        const char *error =
            cases[i].handler == ROUTE_MAIL_BATCH ? "ERR command\r\n" : "ERR vault syntax\r\n";
        assert(!strcmp(trace.output, error));
    }
}

static void rejection(Session *s) {
    static const char *const other[] = {"ZDOWNLOAD", "ZMAILDOWNLOAD",     "ZUPLOADIN",
                                        "ZUPLOADx",  "ZMAILRESUMEBATCHx", "BATCHX",
                                        "FILEGETx"};
    for (size_t i = 0; i < sizeof(other) / sizeof(*other); i++) {
        TransferTrace trace = run_command(s, other[i], ROUTE_UNHANDLED);
        assert(!trace.op && !trace.output[0]);
    }
    static const char *const invalid[] = {
        "ZDOWNLOAD 0",      "ZDOWNLOAD 1a",     "ZDOWNLOAD 2147483647",
        "ZMAILDOWNLOAD  1", "ZUPLOADIN |title", "ZUPLOAD bad\tname",
        "ZUPLOADBATCH ",    "ZRESUME ",         "ZUPLOADBATCHRESUME |bad"};
    strcpy(s->connection.zmodem_text, "unchanged");
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); i++) {
        TransferTrace trace = run_command(s, invalid[i], ROUTE_TRANSFER);
        assert(!trace.op && !strcmp(trace.output, "ERR vault syntax\r\n"));
        assert(!strcmp(s->connection.zmodem_text, "unchanged"));
    }
    s->connection.binary_allowed = 0;
    s->core.user = 0;
    assert(!strcmp(run_command(s, "TRANSFER BINARY", ROUTE_TRANSFER).output,
                   "ERR binary negotiation\r\n"));
    assert(!strcmp(run_command(s, "ZDOWNLOAD 0", ROUTE_TRANSFER).output, "ERR login required\r\n"));
    assert(!strcmp(run_command(s, "ZMAILUPLOADBATCH", ROUTE_MAIL_BATCH).output,
                   "ERR login required\r\n"));
    s->core.user = 1;
    TransferTrace trace = run_command(s, "ZUPLOAD", ROUTE_TRANSFER);
    assert(!trace.op &&
           !strcmp(trace.output, ui_text(&rtbbs(s)->presentation.ui, MSG_ZMODEM_UNAVAILABLE)));
    s->connection.binary_allowed = 1;
}

static void transfer_capabilities(Session *s) {
    const char *unavailable = ui_text(&rtbbs(s)->presentation.ui, MSG_ZMODEM_UNAVAILABLE);
    for (unsigned flags = 0; flags < 4; flags++) {
        s->connection.binary_allowed = (flags & 1) != 0;
        s->connection.zmodem_available = (flags & 2) != 0;
        TransferTrace upload = run_command(s, "ZUPLOAD", ROUTE_TRANSFER);
        if (flags == 3) {
            assert(upload.op == '@');
        } else {
            assert(!upload.op && !strcmp(upload.output, unavailable));
        }
        TransferTrace frame = run_command(s, "TRANSFER BINARY", ROUTE_TRANSFER);
        if (s->connection.binary_allowed) {
            assert(frame.op == '@');
        } else {
            assert(!frame.op && !strcmp(frame.output, "ERR binary negotiation\r\n"));
        }
    }
}

static void match_request(void) {
    OperationRequest *q = calloc(1, sizeof(*q));
    if (!q) {
        abort();
    }
    q->board = 42;
    q->op = '?';
    strcpy(q->title, "docs");
    strcpy(q->body, "MiXeD*.txt");
    assert(!session_batch_match_request(q, NULL, q->body));
    assert(!session_batch_match_request(q, q->title, ""));
    assert(!session_vault_pair(q, q->title, SIZE_MAX, q->body, 10));
    assert(!session_vault_pair(q, q->title, 4, q->body, SIZE_MAX));
    assert(q->op == '?' && !q->action && !strcmp(q->body, "MiXeD*.txt"));
    assert(session_batch_match_request(q, q->title, q->body));
    assert(q->op == 'Y' && q->action == VAULT_CMD_MATCH);
    assert(q->board == 42 && !strcmp(q->title, "docs") && !strcmp(q->body, "docs|MiXeD*.txt"));
    assert(session_vault_pair(q, "-", 1, q->body, 0) && !strcmp(q->body, "-|"));
    free(q);
}

static void copy_request(void) {
    BatchSelection batch = {0};
    assert(batch_add(&batch, 7, 2) && batch_add(&batch, 9, 2));
    uint32_t next;
    assert(batch_copy_begin(&batch, "dest/sub", &next) == 1);
    next = batch_copy_complete(&batch);
    assert(next == 9);
    static OperationRequest request;
    request.board = 42;
    strcpy(request.body, "old");
    session_batch_copy_request(&request, &batch, next);
    assert(request.op == 'Y' && request.action == VAULT_CMD_COPY);
    assert(request.board == 42 && request.number == 9 && !strcmp(request.body, "dest/sub"));
    assert(batch.copy_at == 1 && batch.copied[0] && !batch.copied[1]);
    /* Web passes the destination inside the same request it will submit. */
    request.number = 101;
    assert(session_batch_start_copy(&request, &batch, request.body) == 1);
    assert(request.board == 42 && request.number == 9 && !strcmp(request.body, "dest/sub"));
    assert(batch_copy_complete(&batch) == 0);
    request.op = '?';
    request.action = 0;
    request.number = 101;
    assert(session_batch_start_copy(&request, &batch, request.body) == 0);
    assert(session_batch_start_copy(&request, &batch, "bad\npath") == -1);
    assert(request.op == '?' && !request.action && request.number == 101 && request.board == 42);
    assert(batch.copied[0] && batch.copied[1] && !strcmp(batch.copy_path, "dest/sub"));
    batch_reset(&batch);
    assert(!strcmp(request.body, "dest/sub"));
}

static void batch_input_views(void) {
    static const struct {
        const char *suffix;
        RtbbsBatchAction action;
        uint32_t id;
    } cases[] = {
        {NULL, RT_BATCH_LIST, 0},           {"LIST", RT_BATCH_LIST, 0},
        {"SEND", RT_BATCH_SEND, 0},         {"CLEAR", RT_BATCH_CLEAR, 0},
        {"ADD 0007", RT_BATCH_ADD, 7},      {"REMOVE 2147483646", RT_BATCH_REMOVE, VAULT_ID_MAX},
        {"", RT_BATCH_INVALID, 0},          {"ADD 2147483647", RT_BATCH_INVALID, 0},
        {"REMOVE 7 ", RT_BATCH_INVALID, 0}, {"MATCH", RT_BATCH_INVALID, 0},
        {"COPY", RT_BATCH_INVALID, 0},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        RtbbsBatchInput result = session_batch_input(cases[i].suffix);
        assert(result.action == cases[i].action && result.id == cases[i].id && !result.text);
    }
    char match[] = "MATCH  Mixed*";
    char copy[] = "COPY docs/sub";
    RtbbsBatchInput pattern = session_batch_input(match);
    RtbbsBatchInput path = session_batch_input(copy);
    assert(pattern.action == RT_BATCH_MATCH && !pattern.id && pattern.text == match + 6);
    assert(path.action == RT_BATCH_COPY && !path.id && path.text == copy + 5);
    assert(!strcmp(pattern.text, " Mixed*") && !strcmp(path.text, "docs/sub"));
    RtbbsBatchInput blank = session_batch_input("MATCH ");
    assert(blank.action == RT_BATCH_MATCH && blank.text && !*blank.text);
}

static void batch_routing(Session *s) {
    run_command(s, "BATCHX", ROUTE_UNHANDLED);
    run_command(s, "BATCH\tLIST", ROUTE_UNHANDLED);
    s->core.user = 0;
    TransferTrace trace = run_command(s, "BATCH ", ROUTE_TRANSFER);
    assert(!strcmp(trace.output, "ERR login required\r\n"));
    s->core.user = 1;
    trace = run_command(s, "BATCH", ROUTE_TRANSFER);
    assert(!strcmp(trace.output, "BATCH 0 -\r\n"));
    const char *invalid[] = {"BATCH ",      "BATCH  LIST",  "BATCH LIST ",       "BATCH SEND ",
                             "BATCH MATCH", "BATCH MATCH ", "BATCH MATCHX file", "BATCH COPY"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        trace = run_command(s, invalid[i], ROUTE_TRANSFER);
        assert(!trace.op &&
               !strcmp(trace.output, ui_text(&rtbbs(s)->presentation.ui, MSG_BATCH_ERROR)));
    }
    trace = run_command(s, "BATCH MATCH  *.ZIP", ROUTE_TRANSFER);
    assert(trace.action == VAULT_CMD_MATCH && !strcmp(trace.body, "docs| *.ZIP"));
    trace = run_command(s, "BATCH MATCH a|b", ROUTE_TRANSFER);
    assert(trace.action == VAULT_CMD_MATCH && !strcmp(trace.body, "docs|a|b"));
    assert(!run_command(s, "BATCH MATCH a\tb", ROUTE_TRANSFER).op);

    char *path = rtbbs(s)->files.vault.path;
    memset(path, 'p', VAULT_CATEGORY_BYTES);
    path[VAULT_CATEGORY_BYTES] = 0;
    char line[sizeof("BATCH MATCH ") + BOARD_TITLE + 1] = "BATCH MATCH ";
    char *pattern = line + strlen(line);
    memset(pattern, '*', BOARD_TITLE);
    trace = run_command(s, line, ROUTE_TRANSFER);
    assert(trace.op == 'Y' && trace.action == VAULT_CMD_MATCH);
    assert(!memcmp(trace.body, path, VAULT_CATEGORY_BYTES));
    assert(trace.body[VAULT_CATEGORY_BYTES] == '|');
    assert(!strcmp(trace.body + VAULT_CATEGORY_BYTES + 1, pattern));
    pattern[BOARD_TITLE] = '*';
    assert(!run_command(s, line, ROUTE_TRANSFER).op);
    strcpy(path, "docs");
}

static void batch_commands(Session *s) {
    BatchSelection *batch = &rtbbs(s)->files.batch;
    TransferTrace trace = run_command(s, "BATCH ADD 7", ROUTE_TRANSFER);
    assert(!strcmp(trace.output, "BATCH 1 7\r\nBATCH FILE 7 PENDING\r\n"));
    run_command(s, "BATCH ADD 7", ROUTE_TRANSFER);
    run_command(s, "BATCH ADD 3", ROUTE_TRANSFER);
    assert(batch->count == 2);
    batch_downloaded(batch, 7);
    const char *invalid[] = {"BATCH ADD",     "BATCH ADD ",           "BATCH ADD 0",
                             "BATCH ADD  3",  "BATCH ADD 2147483647", "BATCH REMOVE 7 ",
                             "BATCH REMOVE7", "BATCH REMOVE 0",       "BATCH REMOVE 2147483647",
                             "BATCH CLEAR 0", "BATCH REMOVE 007x",    "BATCH CLEAR ",
                             "BATCH ADD +5",  "BATCH REMOVE\t7",      "BATCH remove 7",
                             "BATCH COPY "};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        trace = run_command(s, invalid[i], ROUTE_TRANSFER);
        assert(!trace.op &&
               !strcmp(trace.output, ui_text(&rtbbs(s)->presentation.ui, MSG_BATCH_ERROR)));
        assert(batch->count == 2 && batch->ids[0] == 7 && batch->done[0] && batch->ids[1] == 3);
    }
    trace = run_command(s, "BATCH ADD 0007", ROUTE_TRANSFER);
    assert(!strcmp(trace.output, "BATCH 2 7,3\r\nBATCH FILE 7 DONE\r\nBATCH FILE 3 PENDING\r\n"));
    trace = run_command(s, "BATCH REMOVE 2147483646", ROUTE_TRANSFER);
    assert(!strcmp(trace.output, "BATCH 2 7,3\r\nBATCH FILE 7 DONE\r\nBATCH FILE 3 PENDING\r\n"));
    trace = run_command(s, "BATCH MATCH *.txt", ROUTE_TRANSFER);
    assert(trace.op == 'Y' && trace.action == VAULT_CMD_MATCH && !strcmp(trace.body, "docs|*.txt"));
    trace = run_command(s, "BATCH COPY other", ROUTE_TRANSFER);
    assert(trace.op == 'Y' && trace.action == VAULT_CMD_COPY && trace.number == 7);
    assert(!rtbbs(s)->files.batch_copying && !strcmp(trace.body, "other"));
    assert(batch_copy_complete(batch) == 3);
    trace = run_command(s, "BATCH COPY other", ROUTE_TRANSFER);
    assert(trace.op == 'Y' && trace.action == VAULT_CMD_COPY && trace.number == 3);
    assert(!strcmp(trace.body, "other") && batch->copy_at == 1 && batch->copied[0]);
    assert(!run_command(s, "BATCH COPY ", ROUTE_TRANSFER).op);
    assert(batch->copy_at == 1 && batch->copied[0] && !batch->copied[1]);
    trace = run_command(s, "BATCH LIST", ROUTE_TRANSFER);
    assert(!strcmp(trace.output, "BATCH 2 7,3\r\nBATCH FILE 7 DONE\r\nBATCH COPY 7 DONE\r\n"
                                 "BATCH FILE 3 PENDING\r\n"));
    s->connection.transfer_protocol = 1;
    assert(!run_command(s, "BATCH SEND", ROUTE_TRANSFER).op);
    s->connection.transfer_protocol = 2;
    trace = run_command(s, "BATCH SEND", ROUTE_TRANSFER);
    assert(trace.op == '@' && !trace.action && s->connection.zmodem_receive == 2);
    assert(!trace.number && !s->connection.zmodem_start);
    assert(s->connection.zmodem_id == 1 && !strcmp(s->connection.zmodem_text, "3"));
    batch_downloaded(batch, 3);
    assert(!strcmp(run_command(s, "BATCH SEND", ROUTE_TRANSFER).output, "BATCH COMPLETE\r\n"));
    assert(!*s->connection.zmodem_text);
    run_command(s, "BATCH REMOVE 7", ROUTE_TRANSFER);
    assert(batch->count == 1 && batch->ids[0] == 3 && batch->done[0]);
    assert(!strcmp(run_command(s, "BATCH CLEAR", ROUTE_TRANSFER).output, "BATCH 0 -\r\n"));
}

static void raw_commands(Session *s) {
    assert(run_command(s, "TRANSFER BINARY", ROUTE_TRANSFER).op == '@');
    TransferTrace trace = run_command(s, "FILEGET 4", ROUTE_TRANSFER);
    assert(trace.op == '$' && !strcmp(trace.body, "FILEGET 4"));
    trace = run_command(s, "FILEPUTBLOCK 3 0 MixedCase", ROUTE_TRANSFER);
    assert(trace.op == '$' && !strcmp(trace.body, "FILEPUTBLOCK 3 0 MixedCase"));
    trace = run_command(s, "MFILEPUTBLOCK 3 0 MixedCase", ROUTE_TRANSFER);
    assert(trace.op == BOARD_MAIL_TRANSFER && !strcmp(trace.body, "FILEPUTBLOCK 3 0 MixedCase"));
    /* The raw adapter delegates the entire MFILE family to the mail worker.
     * The connector has a separate syntax gate before submitting anything. */
    trace = run_command(s, "MFILE  +007", ROUTE_TRANSFER);
    assert(trace.op == BOARD_MAIL_TRANSFER && !strcmp(trace.body, "FILE  +007"));
    trace = run_command(s, "MFILE 0", ROUTE_TRANSFER);
    assert(trace.op == BOARD_MAIL_TRANSFER && !strcmp(trace.body, "FILE 0"));
    run_command(s, "FILE 7", ROUTE_UNHANDLED);
    /* Metadata and administrative helper queries are not raw transfer verbs. */
    assert(!session_transfer_line("ADMIN").op);
    assert(!session_transfer_line("FILE 7").op);
    assert(!session_transfer_line("FILEGETTING 1").op);
    trace = run_command(s, "MFILEGETTING 1", ROUTE_TRANSFER);
    assert(trace.op == BOARD_MAIL_TRANSFER && !strcmp(trace.body, "FILEGETTING 1"));
    run_command(s, "FILEGETTING 1", ROUTE_UNHANDLED);
    run_command(s, "FILEGET\t1", ROUTE_UNHANDLED);
    s->core.board_enabled = 0;
    trace = run_command(s, "MFILEGET 4", ROUTE_TRANSFER);
    assert(trace.op == BOARD_MAIL_TRANSFER && !strcmp(trace.body, "FILEGET 4"));
    assert(!strcmp(run_command(s, "FILEGET 4", ROUTE_TRANSFER).output, "ERR no board\r\n"));
    rtbbs(s)->presentation.ui.enabled = 1;
    assert(!strcmp(run_command(s, "MFILEGET 4", ROUTE_TRANSFER).output, "ERR vault client\r\n"));
}

static void request_categories(void) {
    const TransferMode modes[] = {
        VAULT_DOWNLOAD,    VAULT_UPLOAD,           VAULT_SEND_BATCH,     VAULT_UPLOAD_IN,
        MAIL_UPLOAD,       MAIL_DOWNLOAD,          VAULT_UPLOAD_BATCH,   VAULT_RESUME,
        MAIL_RESUME,       VAULT_RESUME_BATCH,     MAIL_SEND_BATCH,      MAIL_UPLOAD_BATCH,
        MAIL_RESUME_BATCH, ZHOST_RECEIVE_PERSONAL, ZHOST_RECEIVE_BINARY, ZHOST_SEND_BINARY};
    for (unsigned i = 0; i < sizeof(modes) / sizeof(*modes); i++) {
        assert((unsigned)modes[i] == i);
        int mail = i == 4 || i == 5 || i == 8 || (i >= 10 && i <= 12);
        int expected = i >= 13 ? BOARD_BINARY_PERSONAL
                       : mail  ? BOARD_BINARY_MAIL
                               : BOARD_BINARY_VAULT;
        assert(session_transfer_action(modes[i]) == expected);
    }
}

/* A connector token suppresses the external menu renderer for this fixture.
 * Check the existing fallback and page state after the worker accepts a start. */
static void transfer_ready_test(Session *s) {
    static const struct {
        TransferMode mode;
        MessageId ready;
    } cases[] = {
        {VAULT_DOWNLOAD, MSG_ZMODEM_READY},
        {VAULT_SEND_BATCH, MSG_ZMODEM_BATCH_READY},
        {MAIL_SEND_BATCH, MSG_ZMODEM_BATCH_READY},
        {VAULT_UPLOAD_BATCH, MSG_ZMODEM_BATCH_UPLOAD_READY},
        {VAULT_RESUME_BATCH, MSG_ZMODEM_BATCH_UPLOAD_READY},
        {MAIL_UPLOAD_BATCH, MSG_ZMODEM_BATCH_UPLOAD_READY},
        {MAIL_RESUME_BATCH, MSG_ZMODEM_BATCH_UPLOAD_READY},
    };
    BoardResult *completion = calloc(1, sizeof(*completion));
    assert(completion);
    completion->binary_enter = 1;
    s->connection.connector_token[0] = 'a';
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        TransferTrace trace = {0};
        s->connection.io = (SessionIO){.write = capture_transfer, .context = &trace};
        rtbbs(s)->reading.reader.active = 1;
        rtbbs(s)->presentation.page_offset = 2;
        s->connection.zmodem_protocol = 0;
        s->connection.zmodem_receive = cases[i].mode;
        s->connection.zmodem_start = 1;
        assert(session_impl_transfer_result(s, completion, 0));
        assert(s->connection.zmodem && !s->connection.zmodem_start);
        assert(!rtbbs(s)->reading.reader.active && !rtbbs(s)->presentation.page_offset);
        assert(!strcmp(trace.output, ui_text(&rtbbs(s)->presentation.ui, cases[i].ready)));
        assert(!session_impl_transfer_result(s, completion, 0));
        s->connection.zmodem = 0;
        s->connection.io = (SessionIO){0};
    }
    free(completion);
}

static void transfer_prompt_test(void) {
    static const struct {
        TransferMode mode;
        DisplayScreen screen;
    } personal[] = {
        {ZHOST_RECEIVE_PERSONAL, DISPLAY_TRANSFER_PERSONAL_READY},
        {ZHOST_RECEIVE_BINARY, DISPLAY_GUIDE_PERSONAL_BINARY_READY},
        {ZHOST_SEND_BINARY, DISPLAY_GUIDE_PERSONAL_SEND_READY},
    };
    for (size_t i = 0; i < sizeof(personal) / sizeof(*personal); i++) {
        for (unsigned protocol = 0; protocol < 8; protocol++) {
            assert(session_display_transfer_ready(TRANSFER_PROMPTS_MMM, personal[i].mode,
                                                  protocol) == personal[i].screen);
        }
    }
    assert(session_display_transfer_ready(TRANSFER_PROMPTS_MMM, VAULT_RESUME_BATCH, 0) ==
           DISPLAY_TRANSFER_ZMODEM_READY);
    assert(session_display_transfer_ready(TRANSFER_PROMPTS_CLASSIC, VAULT_RESUME_BATCH, 0) ==
           DISPLAY_TRANSFER_BATCH_RECEIVE_READY);
    assert(session_display_transfer_ready(TRANSFER_PROMPTS_MMM, MAIL_RESUME_BATCH, 0) ==
           DISPLAY_TRANSFER_BATCH_RECEIVE_READY);
    assert(session_display_transfer_ready(TRANSFER_PROMPTS_MMM, VAULT_SEND_BATCH, 0) ==
           DISPLAY_TRANSFER_BATCH_SEND_READY);
    assert(session_display_transfer_ready(TRANSFER_PROMPTS_CLASSIC, MAIL_SEND_BATCH, 2) ==
           DISPLAY_TRANSFER_READY);
}

/* The low-level continuation arms before submitting. Once the result has
 * been dispatched, a rejected start has no future completion to consume. */
static void rejected_mail_continuation(Session *s) {
    BoardResult *completion = calloc(1, sizeof(*completion));
    assert(completion);
    TransferTrace trace = {0};
    s->connection.io = (SessionIO){.write = capture_transfer, .context = &trace};
    completion->feedback.mail_batch = 1;
    completion->feedback.count = 2;
    completion->feedback.ids[0] = 7;
    completion->feedback.ids[1] = 3;
    SessionResultView view = {.status = SESSION_RESULT_IGNORED};
    session_rtbbs_result(s, completion, view, 0, 0);
    assert(!trace.op && !trace.output[0] && !s->connection.zmodem_start);
    view.status = SESSION_RESULT_OK;
    session_rtbbs_result(s, completion, view, 0, 0);
    assert(trace.armed && trace.op == '@' && trace.action == BOARD_BINARY_MAIL);
    assert(!s->core.pending && !s->connection.zmodem_start && !s->connection.zmodem);
    assert(!strcmp(trace.output, "ERR board busy\r\nPROMPT"));
    assert(!session_impl_transfer_result(s, completion, 0));
    s->connection.io = (SessionIO){0};
    free(completion);
}

static void mail_batch_start(Session *s) {
    BoardResult *completion = calloc(1, sizeof(*completion));
    assert(completion);
    TransferTrace trace = {0};
    s->connection.io = (SessionIO){.write = capture_transfer, .context = &trace};
    s->connection.zmodem_start = 0;
    s->connection.zmodem_id = 27;
    strcpy(s->connection.zmodem_text, "previous");
    assert(!session_impl_mail_batch_result(s, completion, 0));
    assert(!trace.op && !s->connection.zmodem_start && s->connection.zmodem_id == 27);
    completion->feedback.mail_batch = 1;
    assert(session_impl_mail_batch_result(s, completion, 0));
    assert(!trace.op && !strcmp(s->connection.zmodem_text, "previous"));
    completion->feedback.count = BATCH_CAPACITY + 1;
    assert(session_impl_mail_batch_result(s, completion, 0));
    assert(!trace.op && !*s->connection.zmodem_text);
    assert(!s->connection.zmodem_start && s->connection.zmodem_id == 27);
    completion->feedback.count = 2;
    completion->feedback.ids[0] = 7;
    completion->feedback.ids[1] = 3;
    rtbbs(s)->mail_state.mail_batch_protocol = 3;
    assert(session_impl_mail_batch_result(s, completion, 0));
    assert(trace.op == '@' && trace.action == BOARD_BINARY_MAIL);
    /* A continuation preserves the armed state when submission is busy. */
    assert(trace.armed && !trace.number && !strcmp(trace.output, "ERR board busy\r\n"));
    assert(!s->core.pending && s->connection.zmodem_start);
    assert(s->connection.zmodem_receive == 10 && s->connection.zmodem_protocol == 3);
    assert(!s->connection.zmodem_id && !strcmp(s->connection.zmodem_text, "7,3"));
    s->connection.io = (SessionIO){0};
    free(completion);
}

/* Routing borrows the caller's text. Only the worker request owns a copy. */
static void transfer_routing(void) {
    assert(!session_transfer_line("ADMIN").op);
    assert(!session_transfer_line("FILE 7").op);
    assert(!session_transfer_line("FILEGETX 7").op);
    SessionTransferLine bare = session_transfer_line("FILEFETCH");
    assert(bare.op == '$' && !strcmp(bare.body, "FILEFETCH"));

    char mail[] = "MFILEunknown 7";
    SessionTransferLine route = session_transfer_line(mail);
    assert(route.op == BOARD_MAIL_TRANSFER && route.body == mail + 1);

    char line[] = "FILEGETBLOCK 7 5";
    route = session_transfer_line(line);
    assert(route.op == '$' && route.body == line);
    BoardRequest *q = calloc(1, sizeof(*q));
    assert(q);
    q->session = 37;
    q->user_epoch = 21;
    q->zcontrol = 8;
    q->scope = 3;
    session_transfer_assign(q, route);
    line[0] = 'x';
    assert(q->op == '$' && !strcmp(q->body, "FILEGETBLOCK 7 5"));
    assert(q->session == 37 && q->user_epoch == 21 && q->zcontrol == 8 && q->scope == 3);
    free(q);
}

/* Helper lines share the actor, but not the session's board grants or reply mode. */
static void helper_requests(void) {
    Session *s = calloc(1, sizeof(*s));
    BoardRequest *q = malloc(sizeof(*q));
    assert(s && q);
    session_core_init(&s->core, 81, 7, 1, 1);
    s->core.user = 21;
    s->core.user_epoch = 6;
    s->core.structured = 1;
    s->core.board_grants[1] = 17;
    s->core.vault_grants[1024] = 13;
    s->connection.zmodem_protocol = 2;

    memset(q, 0x55, sizeof(*q));
    assert(session_transfer_helper_request(s, 42, "FILE  +007", q));
    assert(q->op == 'Y' && q->action == VAULT_CMD_INFO && q->number == 7 && !*q->body);
    assert(q->session == 81 && q->slot == 7 && q->user == 21 && q->user_epoch == 6);
    assert(q->zcontrol == 42 && q->scope == 3 && !q->structured);
    assert(!q->board_grants[1] && !q->vault_grants[1] && q->vault_grants[1024] == 13);

    s->core.vault_grants[1024] = 0;
    s->core.user_epoch++;
    assert(session_transfer_helper_request(s, 43, "ADMIN", q));
    assert(q->op == 'z' && !q->action && !q->number && q->user_epoch == 7);
    assert(q->zcontrol == 43 && !q->vault_grants[1024]);
    assert(session_transfer_helper_request(s, 43, "MFILEGET 9", q));
    assert(q->op == BOARD_MAIL_TRANSFER && !strcmp(q->body, "FILEGET 9"));
    assert(session_transfer_helper_request(s, 43, "FILEGET 2", q));
    assert(q->op == '$' && !strcmp(q->body, "FILEGET 2"));
    assert(!session_transfer_helper_request(s, 43, "ADMIN ", q));
    assert(!session_transfer_helper_request(s, 43, "FILE 0", q));
    assert(!session_transfer_helper_request(s, 43, "FILE 7x", q));

    /* A new helper on the same slot must not inherit the rejected request,
     * protocol scope or ownership of the previous transfer. */
    s->connection.zmodem_protocol = 0;
    s->core.user_epoch++;
    s->core.vault_grants[1] = 42;
    assert(session_transfer_helper_request(s, 44, "FILEGET 8", q));
    assert(q->session == 81 && q->slot == 7 && q->user == 21 && q->user_epoch == 8);
    assert(q->zcontrol == 44 && q->scope == 1 && q->vault_grants[1] == 42);
    assert(q->op == '$' && !q->action && !q->number && !strcmp(q->body, "FILEGET 8"));
    assert(!s->core.pending && s->core.board_grants[1] == 17);
    free(q);
    free(s);
}

static void receipt_prompt(Session *s) {
    assert(!s->connection.zmodem && !s->connection.zmodem_start);
    session_impl_queue_text(s, "PROMPT");
}

/* The connector suppresses menu templates. Check the legacy notice followed
 * by exactly one prompt, including protocol and recovery precedence. */
static void transfer_receipts(Session *s) {
    static const struct {
        TransferMode mode;
        unsigned protocol;
        int success;
        int recovery;
        const char *message;
    } cases[] = {
        {VAULT_DOWNLOAD, 0, 1, 0, "\r\nFile #7 sent (4294967296 bytes).\r\n"},
        {VAULT_UPLOAD, 0, 1, 0, "\r\nFile #7 published (4294967296 bytes).\r\n"},
        {VAULT_UPLOAD_BATCH, 0, 1, 0, "Uploaded 7 files, 4294967296 bytes total.\r\n"},
        {MAIL_SEND_BATCH, 0, 1, 0, "\r\nBatch sent: 7 files (4294967296 bytes total).\r\n"},
        {MAIL_UPLOAD, 0, 1, 0,
         "Private mail file #7 ready (4294967296 bytes). Use /ATTACH id in the mail editor.\r\n"},
        {MAIL_RESUME_BATCH, 0, 1, 0,
         "Private mail batch ready: 7 files (4294967296 bytes). Use MAILFILES for IDs.\r\n"},
        {MAIL_DOWNLOAD, PROTOCOL_MLINK, 1, 0,
         "M-LINK transfer completed: 7 (4294967296 bytes)\r\n"},
        {MAIL_DOWNLOAD, PROTOCOL_XMODEM, 0, 0, "XMODEM transfer failed or cancelled.\r\n"},
        {MAIL_DOWNLOAD, PROTOCOL_XMODEM, 0, 2,
         "No interrupted transfer in this board. Check the original destination.\r\n"},
        {MAIL_DOWNLOAD, PROTOCOL_XMODEM, 1, 2, "\r\nFile #7 sent (4294967296 bytes).\r\n"},
        {VAULT_UPLOAD, 0, 0, 0, "\r\nTransfer failed or cancelled; success was not confirmed.\r\n"},
    };
    assert(*s->connection.connector_token);
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        TransferTrace trace = {0};
        s->connection.io = (SessionIO){.write = capture_transfer, .context = &trace};
        s->connection.zmodem = 1;
        s->connection.zmodem_start = 1;
        s->connection.zmodem_receive = cases[i].mode;
        s->connection.zmodem_protocol = cases[i].protocol;
        session_rtbbs_zmodem_finish(s, cases[i].success, 7, UINT64_C(4294967296),
                                    cases[i].recovery);
        size_t length = strlen(cases[i].message);
        assert(!strncmp(trace.output, cases[i].message, length));
        assert(!strcmp(trace.output + length, "PROMPT"));
        s->connection.io = (SessionIO){0};
    }
}

static void transfer_error_screens(void) {
    const DisplayScreen expected[] = {DISPLAY_TRANSFER_FAILED,
                                      DISPLAY_TRANSFER_RECOVERY,
                                      DISPLAY_TRANSFER_RESUME_NO_PENDING,
                                      DISPLAY_TRANSFER_RESUME_MISMATCH,
                                      DISPLAY_TRANSFER_RESUME_RECEIVER,
                                      DISPLAY_TRANSFER_TIMEOUT};
    for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
        assert(session_display_transfer_error((int)i) == expected[i]);
    }
    assert(session_display_transfer_error(-1) == DISPLAY_TRANSFER_RECOVERY);
    assert(session_display_transfer_error(6) == DISPLAY_TRANSFER_RECOVERY);
}

void session_transfer_test(void) {
    binary_requests();
    decoded_file_requests();
    decoded_line_requests();
    transfer_error_screens();
    transfer_routing();
    helper_requests();
    static const SessionUiAdapter observer = {
        .prepare_request = observe_request, .emit = emit_transfer, .prompt = receipt_prompt};
    Session *s = calloc(1, sizeof(*s));
    SessionRtbbsState *ui = calloc(1, sizeof(*ui));
    if (!s || !ui) {
        abort();
    }
    s->ui_binding.state = ui;
    s->ui_binding.active = &observer;
    s->core.active = s->core.board_enabled = 1;
    s->core.user = 1;
    /* Keep pending clear but reject enqueue, so a failed start must disarm the transfer. */
    s->core.wake = 1;
    s->connection.binary_allowed = s->connection.zmodem_available = 1;
    s->connection.connector_token[0] = 'a';
    ui->presentation.ui.language = LANGUAGE_EN;
    rejected_mail_continuation(s);
    transfer_input_routes();
    transfer_argument_views();
    start_commands(s);
    argument_limits(s);
    rejection(s);
    transfer_capabilities(s);
    match_request();
    copy_request();
    batch_input_views();
    batch_routing(s);
    batch_commands(s);
    raw_commands(s);
    request_categories();
    transfer_ready_test(s);
    transfer_prompt_test();
    mail_batch_start(s);
    transfer_receipts(s);
    free(ui);
    free(s);
}
