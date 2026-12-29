/* Inspect service requests without executing administrative operations. */
#include "session_internal.h"
#include "vault_commands.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int op;
    int action;
    int scope;
    int all;
    uint32_t number;
    uint32_t cursor;
    char title[BOARD_TITLE + 1];
    char body[1024];
    unsigned prompts;
} ServiceTrace;

static int write_text(void *context, const char *text, size_t length) {
    (void)context;
    (void)text;
    (void)length;
    return 1;
}

static void emit(Session *s, const char *text) {
    session_impl_queue_text(s, text);
}

static void prompt(Session *s) {
    ServiceTrace *trace = s->connection.io.context;
    trace->prompts++;
}

static void capture(Session *s, OperationRequest *q) {
    ServiceTrace *trace = s->connection.io.context;
    assert(!trace->op);
    trace->op = q->op;
    trace->action = q->action;
    trace->scope = q->scope;
    trace->all = q->notes_unread;
    trace->number = q->number;
    trace->cursor = q->cursor;
    assert(strlen(q->body) < sizeof(trace->body) && strlen(q->title) < sizeof(trace->title));
    strcpy(trace->title, q->title);
    strcpy(trace->body, q->body);
}

static ServiceTrace enter(Session *s, const char *text, int handled) {
    ServiceTrace trace = {0};
    char line[1200];
    assert(strlen(text) < sizeof(line));
    strcpy(line, text);
    s->connection.io.context = &trace;
    assert(session_impl_service_command(s, line) == handled);
    assert(!s->core.pending && !strcmp(text, line));
    s->connection.io.context = NULL;
    return trace;
}

static void reports(Session *s) {
    assert(!enter(s, "USERLOGS", 0).op);
    assert(!enter(s, "USERLOG\t7", 0).op && !enter(s, "FILEHISTORY\t7", 0).op);
    assert(!enter(s, "USERSTATSX 1", 0).op && !enter(s, "filehistory", 0).op);
    assert(!enter(s, "USERLOG", 1).all && !enter(s, "USERTABLE", 1).all);
    assert(enter(s, "USERTABLE ALL", 1).all);
    assert(!enter(s, "USERLOG  7", 1).op && !enter(s, "USERTABLE ALL ", 1).op);
    assert(!enter(s, "FILEHISTORY ", 1).op && !enter(s, "FILESTATS  7", 1).op);
    assert(enter(s, "FILEHISTORY", 1).action == VAULT_CMD_HISTORY);
    assert(enter(s, "FILESTATS", 1).action == VAULT_CMD_STATS);
    assert(!enter(s, "FILESTATS ALL", 1).all);
    assert(!enter(s, "FILESTATSX", 0).op);
    ServiceTrace trace = enter(s, "USERLOG ALL 5", 1);
    assert(trace.action == 'U' && trace.all && !trace.number && trace.cursor == 5);
    trace = enter(s, "USERTABLE 7 10", 1);
    assert(trace.action == 'u' && !trace.all && trace.number == 7 && trace.cursor == 10);
    assert(enter(s, "USERSTATS ALL", 1).all);
    assert(!enter(s, "USERSTATS ALL 5", 1).op);
    assert(!enter(s, "USERLOG ", 1).op && !enter(s, "USERTABLE ALL 0", 1).op);
    trace = enter(s, "FILEHISTORY ALL 9", 1);
    assert(trace.op == 'Y' && trace.action == VAULT_CMD_HISTORY && !trace.number);
    assert(!trace.all && trace.cursor == 9 && !strcmp(trace.title, "9"));
    trace = enter(s, "FILESTATS 3", 1);
    assert(trace.action == VAULT_CMD_STATS && trace.number == 3 && !strcmp(trace.title, "0"));
    assert(!enter(s, "FILEHISTORY ALLX", 1).op && !enter(s, "FILESTATS 3 6 9", 1).op);
    trace = enter(s, "FILEHISTORY 0003 0006", 1);
    assert(!trace.all && trace.number == 3 && trace.cursor == 6 && !strcmp(trace.title, "6"));
    trace = enter(s, "FILESTATS ALL 2147483647", 1);
    assert(!trace.all && !trace.number && trace.cursor == 2147483647u);
    assert(!strcmp(trace.title, "2147483647"));
    trace = enter(s, "USERLOG 2147483647 2147483647", 1);
    assert(!trace.all && trace.number == 2147483647u && trace.cursor == 2147483647u);
    assert(!enter(s, "FILESTATS 2147483648", 1).op);
    assert(!enter(s, "FILEHISTORY ALL 2147483648", 1).op);
    assert(!enter(s, "USERTABLE ALL  3", 1).op);
    assert(!enter(s, "USERSTATS 3 1", 1).op);
    assert(enter(s, "BOARDLOG 5", 1).cursor == 5);
    assert(!rtbbs(s)->reading.report.pending);
}

static void management(Session *s) {
    ServiceTrace trace = enter(s, "BOARDLABEL 5   Tag", 1);
    assert(trace.op == BOARD_NOTE_VIEW && trace.scope && !strcmp(trace.title, "Tag"));
    assert(!enter(s, "BOARDLABEL 5 ", 1).scope);
    assert(!enter(s, "BOARDLABEL 5X", 1).op);
    assert(enter(s, "BOARDINFO 7", 1).number == 7);
    assert(!enter(s, "BOARDINFO 7 1", 1).op);
    assert(enter(s, "SIGOP 1 4", 1).cursor == 4);
    trace = enter(s, "SIGOP 1 NONE", 1);
    assert(trace.action == 's' && !trace.cursor);
    assert(!enter(s, "SIGOP 1 0", 1).op);
    assert(!enter(s, "FILEBOARDINFO", 0).op && !enter(s, "FILEBOARDSET", 0).op);
    assert(!enter(s, "FILEBOARD 7", 0).op && !enter(s, "FILEBOARDSETX 7", 0).op);
    trace = enter(s, "FILEBOARDSET  games|name", 1);
    assert(trace.action == VAULT_CMD_BOARDSET && !strcmp(trace.body, " games|name"));
    assert(enter(s, "FILEBOARDINFO games", 1).action == VAULT_CMD_BOARDINFO);
    trace = enter(s, "FILEBOARDINFO ", 1);
    assert(trace.action == VAULT_CMD_BOARDINFO && !*trace.title && !*trace.body);
    assert(!enter(s, "FILEBOARDINFO docs\tbad", 1).op);
    char info[64] = "FILEBOARDINFO ";
    size_t prefix = strlen(info);
    memset(info + prefix, 'p', 49);
    assert(!enter(s, info, 1).op);
    info[prefix + 48] = 0;
    trace = enter(s, info, 1);
    assert(trace.action == VAULT_CMD_BOARDINFO && !strcmp(trace.title, info + prefix));
    assert(!enter(s, "FILEBOARDSET games\tinvalid", 1).op);
    assert(!enter(s, "DISCONNECT 3", 1).op);
    assert(!enter(s, "DISCONNECT 3 CONFIRM ", 1).op);
    trace = enter(s, "DISCONNECT 3 CONFIRM", 1);
    assert(trace.action == 'K' && trace.number == 3);
    assert(!enter(s, "SHUTDOWN NOW", 1).op);
    assert(enter(s, "SHUTDOWN NOW CONFIRM", 1).action == 'S');
    assert(enter(s, "SHUTDOWN CANCEL", 1).action == 'C');
    assert(!enter(s, "SHUTDOWN 86401 Test", 1).op);
    assert(!enter(s, "SHUTDOWN 1 ", 1).op);
    trace = enter(s, "SHUTDOWN 86400 Test", 1);
    assert(trace.action == 'S' && trace.number == 86400 && !strcmp(trace.body, "Test"));
    assert(!enter(s, "ANNOUNCE ", 1).op);
}

static void messages(Session *s) {
    SessionConversation *chat = &rtbbs(s)->conversation;
    SessionEditor *editor = &rtbbs(s)->editor;
    assert(enter(s, "GATHER READ", 1).action == 'G' && !chat->gather.pending);
    ServiceTrace trace = {0};
    s->connection.io.context = &trace;
    BoardResult *result = calloc(1, sizeof(*result));
    if (!result) {
        abort();
    }
    gather_flow_read_submitted(&chat->gather, 1, 1);
    result->service_action = 'G';
    result->service_next = 8;
    assert(session_impl_message_result(s, result, 100));
    session_impl_gather_input(s, "+");
    assert(trace.action == 'G' && trace.cursor == 8 && !chat->gather.pending);
    session_impl_gather_input(s, "Q");
    assert(!chat->gather.mode);
    gather_flow_read_submitted(&chat->gather, 0, 1);
    result->service_next = 0;
    assert(session_impl_message_result(s, result, 200));
    session_impl_gather_input(s, "Test");
    assert(!strcmp(editor->draft.body, "Test\r\n"));
    session_impl_gather_input(s, "/CANCEL");
    assert(!chat->gather.mode && !*editor->draft.body);
    assert(!enter(s, "SYSOPMAIL ", 1).op && !editor->editing);
    enter(s, "SYSOPMAIL Subject", 1);
    assert(editor->editing && !strcmp(editor->draft.title, "Subject"));
    s->connection.io.context = &trace;
    sysop_mail_submitted(&chat->sysop_mail, 1);
    result->service_action = 0;
    assert(session_impl_message_result(s, result, 300));
    assert(editor->editing && !strcmp(editor->draft.title, "Subject"));
    sysop_mail_submitted(&chat->sysop_mail, 1);
    result->service_action = 'M';
    assert(session_impl_message_result(s, result, 400));
    assert(!editor->editing && !*editor->draft.title && trace.prompts == 4);
    assert(!session_impl_message_result(s, result, 400));
    enter(s, "SYSOPMAIL Again", 1);
    assert(!editor->editing);
    free(result);
}

void session_services_test(void) {
    static const SessionUiAdapter observer = {
        .name = "rtbbs", .prepare_request = capture, .emit = emit, .prompt = prompt};
    Session *s = calloc(1, sizeof(*s));
    SessionRtbbsState *state = calloc(1, sizeof(*state));
    if (!s || !state) {
        abort();
    }
    s->ui_binding.state = state;
    s->ui_binding.active = &observer;
    s->connection.io.write = write_text;
    s->core.active = 1;
    s->core.user = 3;
    s->core.board_enabled = 1;
    s->core.wake = 1;
    reports(s);
    management(s);
    messages(s);
    free(state);
    free(s);
}
