/* Classic RTBBS dialogues run before the general menu and command handlers. */
#include "session_internal.h"
#include "session_transfer_keys.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char output[512];
    unsigned prompts, menus;
    int op, action, descending;
    uint32_t cursor;
} ClassicTrace;

static int write_text(void *context, const char *bytes, size_t length) {
    ClassicTrace *trace = context;
    size_t used = strlen(trace->output);
    assert(length < sizeof(trace->output) - used);
    memcpy(trace->output + used, bytes, length);
    trace->output[used + length] = 0;
    return 1;
}

static void emit(Session *s, const char *message) {
    session_impl_queue_text(s, message);
}

static void prompt(Session *s) {
    ClassicTrace *trace = s->connection.io.context;
    trace->prompts++;
}

static void menu(Session *s, int explicit_request) {
    ClassicTrace *trace = s->connection.io.context;
    assert(explicit_request);
    trace->menus++;
}

static void capture(Session *s, OperationRequest *q) {
    ClassicTrace *trace = s->connection.io.context;
    assert(!trace->op);
    trace->op = q->op;
    trace->action = q->action;
    trace->cursor = q->cursor;
    trace->descending = q->descending;
}

static ClassicTrace enter(Session *s, const char *line, int expected) {
    ClassicTrace trace = {0};
    s->connection.io.context = &trace;
    int handled = session_impl_classic_commands(s, line);
    assert(handled == expected && !s->core.pending);
    s->connection.io.context = NULL;
    return trace;
}

static void shortcut_sets(void) {
    static const struct {
        TransferKeySet keys;
        const char *letters;
        unsigned protocols[7];
    } cases[] = {
        {TRANSFER_KEYS_CLASSIC, "SCXYGZM", {6, 1, 7, 2, 3, 0, 4}},
        {TRANSFER_KEYS_VS, "XYGZM", {1, 2, 3, 0, 4}},
        {TRANSFER_KEYS_WWIV, "XYZG", {1, 2, 0, 3}},
        {TRANSFER_KEYS_KTBBS, "XYZM", {1, 2, 0, 4}},
        {TRANSFER_KEYS_NET_COCK, "XYZ", {1, 2, 0}},
        {(TransferKeySet)-1, "", {0}},
        {TRANSFER_KEYS_COUNT, "", {0}},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        for (unsigned byte = 0; byte < 256; byte++) {
            unsigned selected = 99;
            const char *match = byte ? strchr(cases[i].letters, (int)byte) : NULL;
            int valid = session_transfer_key(cases[i].keys, (char)byte, &selected);
            assert(valid == (match != NULL));
            assert(selected == (match ? cases[i].protocols[match - cases[i].letters] : 99));
        }
    }
}

static void download_keys(Session *s) {
    SessionRtbbsState *state = rtbbs(s);
    static const struct {
        const char *key;
        unsigned protocol;
    } cases[] = {{"S", 6}, {"C", 1}, {"X", 7}, {"Y", 2}, {"G", 3}, {"Z", 0}, {"M", 4}};
    s->connection.binary_allowed = s->connection.zmodem_available = 1;
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        state->files.file_selected = 17;
        state->presentation.classic_input = CI_FILE_ACTION;
        s->connection.transfer_protocol = 5;
        enter(s, cases[i].key, 1);
        assert(s->connection.transfer_protocol == cases[i].protocol);
    }
    state->presentation.classic_input = CI_FILE_ACTION;
    enter(s, "XX", 1);
    assert(state->presentation.classic_input == CI_FILE_ACTION);
    assert(s->connection.transfer_protocol == 4);
}

static void page_lines(Session *s) {
    SessionPresentation *p = &rtbbs(s)->presentation;
    p->classic_area = CM_MAIN;
    assert(enter(s, "I", 1).menus == 1 && p->classic_area == CM_SETTINGS);
    const char *invalid[] = {"", "00", "0x", "4", "98", "5 ", "-1", "4294967296"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        enter(s, "4", 1);
        assert(p->classic_input == CI_ROWS);
        ClassicTrace trace = enter(s, invalid[i], 1);
        assert(!strcmp(trace.output, "ERR rows 0 or 5..97\r\n") && trace.prompts == 1);
        assert(!p->pager_enabled && s->connection.rows == 24);
    }
    enter(s, "4", 1);
    assert(!strcmp(enter(s, "5", 1).output, "PAGER ON\r\n"));
    assert(p->pager_enabled && s->connection.rows == 8);
    enter(s, "4", 1);
    assert(!strcmp(enter(s, "97", 1).output, "PAGER ON\r\n"));
    assert(p->pager_enabled && s->connection.rows == 100);
    enter(s, "4", 1);
    assert(!strcmp(enter(s, "0", 1).output, "PAGER OFF\r\n"));
    assert(!p->pager_enabled && s->connection.rows == 100 && !p->classic_input);
}

static void priorities(Session *s) {
    SessionRtbbsState *state = rtbbs(s);
    state->presentation.ui.input = UI_POST;
    enter(s, "Q", 0);
    state->presentation.ui.input = 0;
    state->mail_state.mail_mode = 1;
    state->mail_state.mail.delete_id = 2;
    enter(s, "MENU", 0);
    enter(s, "Q", 0);
    assert(state->mail_state.mail_mode && !state->presentation.classic_input);
    state->mail_state.mail.delete_id = 0;
    enter(s, "MENU", 0);
    assert(!state->mail_state.mail_mode && state->presentation.classic_area == CM_MAIN);
    enter(s, "O", 1);
    assert(state->presentation.classic_input == CI_EXIT);
    assert(!strcmp(enter(s, "N", 1).output, "CANCELLED\r\n"));
    assert(!s->core.closing && !state->presentation.classic_input);
    state->files.batch_screen = 1;
    state->files.file_selected = 8;
    state->reading.profile_walk.active = 1;
    state->presentation.classic_input = CI_FILE_DELETE;
    assert(!strcmp(enter(s, "/CANCEL", 1).output, "CANCELLED\r\n"));
    assert(!state->files.batch_screen && !state->files.file_selected);
    assert(!state->reading.profile_walk.active && !state->presentation.classic_input);
    assert(!strcmp(enter(s, "$", 1).output, "ERR admin required\r\n"));
    s->core.sigop = 1;
    assert(!strcmp(enter(s, "$", 1).output, "ERR admin required\r\n"));
    state->presentation.classic_area = CM_BOARD;
    assert(enter(s, "$", 1).menus == 1 && state->presentation.classic_area == CM_ADMIN);
    s->core.sigop = 0;
}

static void reading(Session *s) {
    SessionRtbbsState *state = rtbbs(s);
    state->presentation.classic_area = CM_BOARD;
    state->presentation.ui.view = UI_ARTICLE;
    s->core.current = 10;
    state->mail_state.mail.current = 22;
    ClassicTrace trace = enter(s, "-3", 1);
    assert(trace.op == 'Z' && trace.action == 4 && trace.descending && trace.cursor == 7);
    trace = enter(s, "L", 1);
    assert(trace.cursor == 10 && trace.descending);
    state->mail_state.mail_mode = 1;
    state->mail_state.mail.reading = 1;
    trace = enter(s, "+2", 1);
    assert(trace.op == 'm' && trace.action == 'f' && !trace.descending && trace.cursor == 24);
    trace = enter(s, "F", 1);
    assert(trace.cursor == 23 && !state->reading.reader.automatic);
    trace = enter(s, "-0", 1);
    assert(!trace.op && !strcmp(trace.output, "ERR relative distance\r\n"));
}

void session_classic_test(void) {
    static const SessionUiAdapter observer = {
        .prepare_request = capture, .emit = emit, .menu = menu, .prompt = prompt};
    Session *s = calloc(1, sizeof(*s));
    SessionRtbbsState *state = calloc(1, sizeof(*state));
    if (!s || !state) {
        abort();
    }
    s->ui_binding.state = state;
    s->ui_binding.active = &observer;
    s->connection.io.write = write_text;
    s->connection.columns = 80;
    s->connection.rows = 24;
    s->connection.legacy_connector = 1;
    s->core.active = s->core.board_enabled = 1;
    s->core.user = 1;
    /* Observe requests before the busy check, without running a worker. */
    s->core.wake = 1;
    state->presentation.ui.enabled = 1;
    state->presentation.ui.language = LANGUAGE_EN;
    priorities(s);
    page_lines(s);
    reading(s);
    state->mail_state.mail_mode = 0;
    state->mail_state.mail.reading = 0;
    shortcut_sets();
    download_keys(s);
    free(state);
    free(s);
}
