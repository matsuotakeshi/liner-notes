/* Observe RTBBS requests before enqueue, then deliver controlled mail completions. */
#include "session_internal.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int op;
    int action;
    int descending;
    uint32_t number;
    uint32_t cursor;
    uint32_t revision;
    char username[33];
    char title[81];
    char output[256];
    unsigned prompts;
} MailTrace;

static int write_text(void *context, const char *text, size_t length) {
    MailTrace *trace = context;
    size_t used = strlen(trace->output);
    assert(length < sizeof(trace->output) - used);
    memcpy(trace->output + used, text, length);
    trace->output[used + length] = 0;
    return 1;
}

static void emit(Session *s, const char *text) {
    session_impl_queue_text(s, text);
}

static void prompt(Session *s) {
    MailTrace *trace = s->connection.io.context;
    trace->prompts++;
}

static void capture(Session *s, OperationRequest *q) {
    MailTrace *trace = s->connection.io.context;
    assert(!trace->op);
    trace->op = q->op;
    trace->action = q->action;
    trace->descending = q->descending;
    trace->number = q->number;
    trace->cursor = q->cursor;
    trace->revision = q->mail_revision;
    assert(strlen(q->title) < sizeof(trace->title) &&
           strlen(q->username) < sizeof(trace->username));
    strcpy(trace->title, q->title);
    strcpy(trace->username, q->username);
}

static MailTrace enter(Session *s, const char *text, int handled) {
    MailTrace trace = {0};
    char line[256];
    assert(strlen(text) < sizeof(line));
    strcpy(line, text);
    s->connection.io.context = &trace;
    assert(session_impl_mail_command(s, line) == handled);
    assert(!s->core.pending && !strcmp(text, line));
    s->connection.io.context = NULL;
    return trace;
}

static void listing(Session *s) {
    SessionMailState *state = &rtbbs(s)->mail_state;
    assert(!enter(s, "L", 0).op);
    assert(!strcmp(enter(s, "MAIL", 1).output, "ERR login required\r\n"));
    assert(!state->mail_mode);
    s->core.user = 1;
    MailTrace trace = enter(s, "MAIL SEARCHFROM 12 MiXeD words", 1);
    assert(trace.op == 'm' && trace.action == 'L' && trace.number == MAIL_LIST_SEARCH);
    assert(state->mail_mode && trace.cursor == 12 && !strcmp(trace.title, "MiXeD words"));
    assert(!enter(s, "NEWSFROM 5 2025-02-29", 1).op);
    assert(!enter(s, "SEARCHFROM 7", 1).op);
    assert(!enter(s, "SEARCHFROM 2147483647 words", 1).op);
    assert(!enter(s, "NEWSFROM 0 2024-02-29", 1).op);
    assert(!enter(s, "SEARCHFROM 7 ", 1).op);
    trace = enter(s, "+", 1);
    assert(trace.cursor == 12 && !strcmp(trace.title, "MiXeD words"));
    trace = enter(s, "NEWSFROM 3 2024-02-29", 1);
    assert(trace.number == MAIL_LIST_NEWS && trace.cursor == 3);
    trace = enter(s, "SENT", 1);
    assert(trace.number == MAIL_LIST_SENT && !trace.cursor && !*trace.title);
    trace = enter(s, "SCAN DESC", 1);
    assert(trace.action == 'f' && trace.descending && trace.cursor == UINT32_MAX);
    assert(!rtbbs(s)->reading.reader.active);
    assert(!enter(s, "LIST OTHER", 0).op);
}

static void compose(Session *s) {
    SessionMailState *state = &rtbbs(s)->mail_state;
    enter(s, "E", 1);
    assert(!enter(s, "", 1).op && state->mail_input);
    enter(s, "GET", 1);
    assert(!enter(s, "Bad\tTitle", 1).op && state->mail_input);
    MailTrace trace = enter(s, "SCAN DESC", 1);
    assert(trace.action == 'B' && !strcmp(trace.username, "GET"));
    assert(!strcmp(trace.title, "SCAN DESC") && !state->mail_input);
    enter(s, "SEND Alice", 1);
    trace = enter(s, "/CANCEL", 1);
    assert(!trace.op && !state->mail_input && !*rtbbs(s)->editor.draft.username);
    trace = enter(s, "MAIL SEND Alice Case Preserved", 1);
    assert(trace.action == 'B' && !strcmp(trace.title, "Case Preserved"));
    assert(!strcmp(trace.username, "Alice"));
    trace = enter(s, "DRAFT DELETE 4294967295", 1);
    assert(trace.action == 'C' && trace.revision == UINT32_MAX);
    assert(!enter(s, "DRAFT DELETE 4294967296", 1).op);
    assert(!enter(s, "DROP 1", 1).op);
    assert(enter(s, "DROP 1 CONFIRM", 1).action == 'X');
}

static void reading(Session *s) {
    MailNavigation *mail = &rtbbs(s)->mail_state.mail;
    mail->current = 9;
    assert(!enter(s, "K", 1).op && mail->delete_id == 9);
    assert(!enter(s, "YES", 1).op && !mail->delete_id);
    assert(!enter(s, "DELETE 11", 1).op && mail->delete_id == 11);
    MailTrace trace = enter(s, "y", 1);
    assert(trace.action == 'D' && trace.number == 11 && !mail->delete_id);
    assert(!enter(s, "y", 0).op);
    trace = enter(s, "R", 1);
    assert(trace.action == 'Q' && trace.number == 9);
    trace = enter(s, "REPLY 12 Re: Test", 1);
    assert(trace.action == 'Q' && trace.number == 12 && !strcmp(trace.title, "Re: Test"));
    assert(enter(s, "9", 1).action == 'R');
    assert(!enter(s, "READ 9x", 1).op);
    assert(!enter(s, "DELETE 9 CONFIRM", 1).op && !mail->delete_id);
    trace = enter(s, "G", 1);
    assert(trace.op == '}' && trace.action == 'M' && trace.number == 9);
    enter(s, "/LEAVE", 1);
    assert(!rtbbs(s)->mail_state.mail_mode && rtbbs(s)->presentation.ui.view == UI_HOME);
}

static void complete(Session *s, BoardResult *result) {
    MailTrace trace = {0};
    s->connection.io.context = &trace;
    SessionMailState *state = &rtbbs(s)->mail_state;
    state->mail_pending = 1;
    assert(session_impl_mail_result(s, result, (SessionResultView){0}));
    assert(!state->mail_pending && trace.prompts == 1);
    assert(!session_impl_mail_result(s, result, (SessionResultView){0}));
    assert(trace.prompts == 1);
    s->connection.io.context = NULL;
}

static void drafts(Session *s) {
    BoardResult *result = calloc(1, sizeof(*result));
    if (!result) {
        abort();
    }
    SessionEditor *editor = &rtbbs(s)->editor;
    result->mail_action = 'O';
    result->mail_to = 3;
    result->mail_revision = 5;
    strcpy(result->draft_title, "Subject");
    strcpy(result->draft_body, "Draft\r\n");
    complete(s, result);
    assert(editor->editing && !strcmp(editor->draft.title, "Subject"));
    editor->undo_available = 1;
    result->mail_action = 'S';
    complete(s, result);
    assert(editor->editing && editor->undo_available && !strcmp(editor->draft.body, "Draft\r\n"));
    result->mail_id = 6;
    complete(s, result);
    assert(!editor->editing && !*editor->draft.body);
    result->mail_action = 'O';
    complete(s, result);
    assert(editor->editing && rtbbs(s)->mail_state.mail_revision == 5);
    editor->undo_available = 1;
    result->mail_action = 'W';
    complete(s, result);
    assert(!editor->editing && !*editor->draft.title && !editor->undo_available);
    assert(!rtbbs(s)->mail_state.mail_revision);
    free(result);
}

void session_mail_test(void) {
    static const SessionUiAdapter observer = {
        .prepare_request = capture, .emit = emit, .prompt = prompt};
    Session *s = calloc(1, sizeof(*s));
    SessionRtbbsState *state = calloc(1, sizeof(*state));
    if (!s || !state) {
        abort();
    }
    s->ui_binding.state = state;
    s->ui_binding.active = &observer;
    s->connection.io.write = write_text;
    s->connection.legacy_connector = 1;
    s->core.active = 1;
    s->core.board_enabled = 1;
    s->core.wake = 1; /* Keep the real worker queue idle during request inspection. */
    listing(s);
    compose(s);
    reading(s);
    drafts(s);
    free(state);
    free(s);
}
