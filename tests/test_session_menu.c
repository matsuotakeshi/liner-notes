/* Observe command routing before a busy session can enqueue an operation. */
#include "session_internal.h"
#include "session_display.h"
#include "vault_commands.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    unsigned prompts, menus, writes;
    int op, action, structured;
    uint32_t number, cursor;
    char reply[256], title[81], body[81];
} MenuTrace;

static void capture_menu_request(Session *s, OperationRequest *q) {
    MenuTrace *trace = s->connection.io.context;
    assert(!trace->op);
    trace->op = q->op;
    trace->action = q->action;
    trace->number = q->number;
    trace->cursor = q->cursor;
    trace->structured = s->core.structured;
    assert(strlen(q->title) < sizeof(trace->title) && strlen(q->body) < sizeof(trace->body));
    strcpy(trace->title, q->title);
    strcpy(trace->body, q->body);
}

static void emit_menu(Session *s, const char *text) {
    MenuTrace *trace = s->connection.io.context;
    assert(strlen(trace->reply) + strlen(text) < sizeof(trace->reply));
    strcat(trace->reply, text);
}

static void count_prompt(Session *s) {
    MenuTrace *trace = s->connection.io.context;
    trace->prompts++;
}

static void count_menu(Session *s, int explicit_request) {
    MenuTrace *trace = s->connection.io.context;
    assert(explicit_request);
    trace->menus++;
}

static MenuTrace enter_line(Session *s, const char *input) {
    MenuTrace trace = {0};
    s->connection.io.context = &trace;
    /* Detect any accidental use of bytes after the terminating NUL. */
    char line[96];
    assert(strlen(input) + 8 < sizeof(line));
    strcpy(line, input);
    strcpy(line + strlen(input) + 1, "unused");
    session_impl_command(s, line);
    assert(!s->core.pending);
    s->connection.io.context = NULL;
    return trace;
}

/* Exercise the command chain, including classic aliases that re-enter it. */
static void test_menu_priority(Session *s) {
    SessionRtbbsState *state = rtbbs(s);
    s->core.member_mode = 1;
    s->core.user = 0;
    s->core.current = 42;
    state->presentation.ui.enabled = 1;
    MenuTrace trace = enter_line(s, "W");
    assert(!trace.op && !strcmp(trace.reply, "ERR login required\r\n"));
    trace = enter_line(s, "R");
    assert(!trace.op && !strcmp(trace.reply, "ERR command\r\n"));
    trace = enter_line(s, "G");
    assert(trace.op == '!' && trace.action == 'G');
    trace = enter_line(s, "L");
    assert(trace.op == '!' && trace.action == 'u');
    assert(!state->presentation.ui.input);

    trace = enter_line(s, "POST");
    assert(trace.op == 'e' && trace.action == '?' && !trace.number);
    assert(state->presentation.classic_area == CM_BOARD && trace.prompts == 1);
    trace = enter_line(s, "REPLY");
    assert(trace.op == 'e' && trace.action == '?' && trace.number == 42);
    assert(!state->presentation.ui.input);
    trace = enter_line(s, "R");
    assert(!trace.op && state->presentation.ui.input == UI_REPLY && trace.prompts == 1);

    memset(state, 0, sizeof(*state));
    state->presentation.ui.enabled = 1;
    s->core.user = 1;
    trace = enter_line(s, ">");
    assert(trace.op == 'N' && trace.number == 42);
    trace = enter_line(s, "<");
    assert(trace.op == 'B' && trace.number == 42);
    trace = enter_line(s, "2");
    assert(trace.op == 'R' && trace.number == 2);
    state->presentation.ui.next = 9;
    trace = enter_line(s, "+");
    assert(trace.op == 'L' && trace.number == 9);
    s->core.current = 0;
    trace = enter_line(s, "REPLY");
    assert(!trace.op && !strcmp(trace.reply, "ERR no current article\r\n"));
    trace = enter_line(s, "POST");
    assert(!trace.op && state->presentation.ui.input == UI_POST);
    memset(state, 0, sizeof(*state));
    s->core.member_mode = 0;
}

static void test_reader_menu(Session *s) {
    SessionRtbbsState *state = rtbbs(s);
    state->reading.reader.active = 1;
    state->reading.check.active = 1;
    state->reading.scan.op = 'Z';
    s->core.current = 12;
    MenuTrace trace = enter_line(s, "-2");
    assert(trace.op == 'Z' && trace.cursor == 10 && state->reading.scan.descending);
    assert(!trace.prompts);
    trace = enter_line(s, "+0");
    assert(trace.prompts == 1 && !strcmp(trace.reply, "ERR relative distance\r\n"));
    assert(state->reading.reader.active && state->reading.scan.cursor == 10);
    trace = enter_line(s, "F");
    assert(state->reading.reader.automatic && !trace.prompts);
    trace = enter_line(s, "STOP");
    assert(!state->reading.reader.active && !state->reading.reader.automatic);
    assert(!trace.op && trace.prompts == 1);
    strcpy(state->presentation.page, "remaining text");
    state->reading.reader.active = 1;
    trace = enter_line(s, "Q");
    assert(!state->reading.reader.active && !state->reading.check.active);
    assert(!state->presentation.page[0] && !strcmp(trace.reply, "CANCELLED\r\n"));
}

static void test_game_menu(Session *s) {
    SessionRtbbsState *state = rtbbs(s);
    state->presentation.ui.enabled = 1;
    state->mail_state.mail_mode = 1;
    MenuTrace trace = enter_line(s, "GAMES");
    assert(state->presentation.game_menu && !state->mail_state.mail_mode);
    assert(trace.op == '}' && trace.action == 'J' && !trace.number);
    assert(trace.structured && !s->core.structured);
    trace = enter_line(s, "26");
    assert(trace.action == 'J' && trace.number == 26 && !trace.structured);
    trace = enter_line(s, "0");
    assert(!state->presentation.game_menu && trace.menus == 1 && trace.prompts == 1);
}

/** The GAME list overrides the default even for a connector. A launch inherits it. */
static void test_door_response_mode(Session *s) {
    SessionRtbbsState *state = rtbbs(s);
    int saved = state->presentation.ui.enabled;
    for (int initial = 0; initial < 2; initial++) {
        for (int menu = 0; menu < 2; menu++) {
            for (int connector = 0; connector < 2; connector++) {
                s->core.structured = initial;
                s->connection.legacy_connector = connector;
                state->presentation.ui.enabled = !connector;
                state->presentation.game_menu = menu;
                MenuTrace trace = {0};
                s->connection.io.context = &trace;
                char games[] = "GAME", launch[] = "DOOR 1";
                assert(session_impl_door_command(s, games));
                assert(trace.op == '}' && !trace.number && trace.structured == (initial || menu));
                assert(s->core.structured == initial && !s->core.pending);
                memset(&trace, 0, sizeof(trace));
                assert(session_impl_door_command(s, launch));
                assert(trace.op == '}' && trace.number == 1 && trace.structured == initial);
                assert(s->core.structured == initial && !s->core.pending);
                s->connection.io.context = NULL;
            }
        }
    }
    state->presentation.ui.enabled = saved;
    state->presentation.game_menu = 0;
    s->connection.legacy_connector = 0;
    s->core.structured = 0;
}

static void test_menu_input(Session *s) {
    Ui *ui = &rtbbs(s)->presentation.ui;
    ui->language = LANGUAGE_EN;
    ui->input = UI_POST;
    MenuTrace trace = enter_line(s, "/CANCEL");
    assert(!ui->input && !strcmp(trace.reply, "CANCELLED\r\n"));
    ui->input = UI_SEARCH_INPUT;
    trace = enter_line(s, "MENU");
    assert(trace.menus == 1 && !ui->input && ui->enabled && ui->language == LANGUAGE_EN);
}

static void test_vault_menu(Session *s) {
    SessionFiles *files = &rtbbs(s)->files;
    rtbbs(s)->presentation.ui.enabled = 0;
    files->vault_mode = 1;
    strcpy(files->vault.path, "main/sub");
    MenuTrace trace = enter_line(s, "CD ..");
    assert(trace.action == VAULT_CMD_BOARDINFO && !strcmp(trace.title, "main"));
    trace = enter_line(s, "DIR");
    assert(trace.action == VAULT_CMD_CHILDREN && !strcmp(trace.body, "main/sub"));
    vault_children_begin(&files->vault);
    vault_children_row(&files->vault, 1, "main/sub/dir");
    trace = enter_line(s, "1");
    assert(trace.action == VAULT_CMD_BOARDINFO && !strcmp(trace.title, "main/sub/dir"));
    trace = enter_line(s, "2");
    assert(!trace.op && !strcmp(trace.reply, "ERR board number\r\n"));
    files->vault.next = 8;
    trace = enter_line(s, "+");
    assert(trace.action == VAULT_CMD_CHILDREN && trace.number == 8 && !trace.prompts);
    assert(!strcmp(trace.body, "main/sub") && !*trace.title && !trace.cursor);
    files->vault.path[0] = 0;
    trace = enter_line(s, "+");
    assert(trace.action == VAULT_CMD_CHILDREN && trace.number == 8 && !strcmp(trace.body, "-"));
    strcpy(files->vault.path, "main/sub");
    trace = enter_line(s, "U Case");
    assert(trace.op == '@' && !strcmp(s->connection.zmodem_text, "main/sub|Case"));
    trace = enter_line(s, "U");
    assert(trace.op == '@' && !strcmp(s->connection.zmodem_text, "main/sub|"));
}

static int capture_output(void *context, const char *text, size_t size) {
    MenuTrace *trace = context;
    size_t used = strlen(trace->reply);
    assert(size < sizeof(trace->reply) - used);
    memcpy(trace->reply + used, text, size);
    trace->reply[used + size] = 0;
    trace->writes++;
    return 1;
}

static void test_output_routes(Session *s) {
    MenuTrace trace = {0};
    SessionRtbbsState *state = rtbbs(s);
    s->connection.io = (SessionIO){.context = &trace, .write = capture_output};
    s->ui_binding.active = session_ui_rtbbs();
    state->presentation.ui.language = LANGUAGE_EN;
    session_rtbbs_help(s, "aDmInFiles");
    assert(!strcmp(trace.reply, "ERR admin required\r\nEND HELP\r\n"));
    trace = (MenuTrace){0};
    session_rtbbs_help_inline(s, "SiGoP", 0);
    assert(!strcmp(trace.reply, "ERR admin required\r\n"));
    trace = (MenuTrace){0};
    session_rtbbs_emit(s, "NEXTBOARD NONE\r\n");
    assert(!strcmp(trace.reply, "NEXTBOARD NONE\r\n"));

    trace = (MenuTrace){0};
    state->presentation.ui.enabled = 1;
    state->presentation.ui.view = UI_ARTICLE;
    state->presentation.classic_area = CM_BOARD;
    s->connection.legacy_connector = 1;
    s->connection.binary = 1;
    session_rtbbs_prompt(s);
    assert(!trace.writes);
    s->connection.binary = 0;
    session_rtbbs_prompt(s);
    assert(trace.writes == 1 && !strncmp(trace.reply, "READ ", 5));

    trace = (MenuTrace){0};
    s->connection.legacy_connector = 0;
    OperationPage *page = calloc(1, sizeof(*page));
    assert(page);
    page->kind = OPERATION_PAGE_TREE;
    page->data.tree.count = DISPLAY_LIST_MAX + 1;
    assert(!session_rtbbs_catalog_display(s, page) && !trace.writes);
    page->kind = OPERATION_PAGE_MEMBERS;
    page->data.members.count = DISPLAY_LIST_MAX + 1;
    assert(session_rtbbs_catalog_display(s, page) && trace.writes == 1);
    assert(state->presentation.ui.view == UI_ARTICLE);
    free(page);
    s->connection.io = (SessionIO){0};
    memset(state, 0, sizeof(*state));
}

void session_menu_test(void) {
    static const SessionUiAdapter observer = {.name = "rtbbs",
                                              .prepare_request = capture_menu_request,
                                              .emit = emit_menu,
                                              .prompt = count_prompt,
                                              .menu = count_menu};
    Session *s = calloc(1, sizeof(*s));
    SessionRtbbsState *ui = calloc(1, sizeof(*ui));
    if (!s || !ui) {
        abort();
    }
    s->ui_binding.state = ui;
    s->core.active = s->core.board_enabled = 1;
    test_output_routes(s);
    s->ui_binding.active = &observer;
    s->core.user = 1;
    s->core.wake = 1;
    s->connection.binary_allowed = s->connection.zmodem_available = 1;
    test_menu_priority(s);
    test_reader_menu(s);
    test_game_menu(s);
    test_door_response_mode(s);
    test_menu_input(s);
    test_vault_menu(s);
    free(ui);
    free(s);
}
