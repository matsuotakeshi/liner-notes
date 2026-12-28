/* Drive the RTBBS editor with real drafts and observe requests before enqueue. */
#include "app_limits.h"
#include "session_internal.h"
#include "vault_commands.h"
#include "vault_types.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char output[2048];
    int op;
    int action;
    uint32_t number;
    uint32_t cursor;
    uint32_t mail_revision;
    char body[128];
} EditorTrace;

static int write_text(void *context, const char *text, size_t length) {
    EditorTrace *trace = context;
    size_t used = strlen(trace->output);
    assert(length < sizeof(trace->output) - used);
    memcpy(trace->output + used, text, length);
    trace->output[used + length] = 0;
    return 1;
}

static void emit(Session *s, const char *text) {
    session_impl_queue_text(s, text);
}

static void capture(Session *s, OperationRequest *q) {
    EditorTrace *trace = s->connection.io.context;
    assert(!trace->op && strlen(q->body) < sizeof(trace->body));
    trace->op = q->op;
    trace->action = q->action;
    trace->number = q->number;
    trace->cursor = q->cursor;
    trace->mail_revision = q->mail_revision;
    strcpy(trace->body, q->body);
}

static EditorTrace enter(Session *s, const char *text) {
    EditorTrace trace = {0};
    char line[INPUT_LINE_MAX + 1];
    char scratch[INPUT_LINE_MAX + 2];
    assert(strlen(text) < sizeof(line));
    strcpy(line, text);
    char *input = line;
    s->connection.io.context = &trace;
    int handled =
        session_impl_editor_preinput(s, &input, scratch) || session_impl_editor_input(s, input);
    assert(handled && !s->core.pending);
    s->connection.io.context = NULL;
    return trace;
}

static void mode_changes(Session *s) {
    SessionEditor *e = &rtbbs(s)->editor;
    EditorTrace trace = {0};
    s->connection.io.context = &trace;
    e->editor_at = 7;
    e->editor_input = RT_EDITOR_APPEND;
    e->editor_line = 1;
    char invalid[] = "EDITOR BETA ";
    char beta[] = "EDITOR BETA";
    char line[] = "EDITOR LINE";
    assert(!session_impl_editor_mode_command(s, invalid));
    assert(e->editor_line && e->editor_at == 7 && e->editor_input == RT_EDITOR_APPEND);
    assert(!trace.output[0]);
    assert(session_impl_editor_mode_command(s, beta));
    assert(!e->editor_line && e->editor_at == 1 && !e->editor_input && trace.output[0]);
    e->editor_at = 7;
    assert(session_impl_editor_mode_command(s, line));
    assert(e->editor_line && e->editor_at == 1 && !e->editing);
    s->connection.io.context = NULL;

    e->editing = 1;
    e->draft.op = 'P';
    enter(s, "A");
    enter(s, "Draft");
    assert(e->editor_at == 2 && e->editor_input == RT_EDITOR_APPEND);
    /* Switching to BETA within a draft keeps the current line position. */
    assert(enter(s, "/EDITOR BETA").output[0]);
    assert(!e->editor_line && e->editor_at == 2 && !e->editor_input);
    assert(enter(s, "/E").output[0]);
    assert(e->editor_line && e->editor_at == 1 && !e->editor_input);
    e->editor_at = 2;
    enter(s, "/EDITOR LINE");
    assert(e->editor_at == 1 && e->editing && e->undo_available);
    assert(!strcmp(e->draft.body, "Draft\r\n"));
    enter(s, "/CANCEL");
}

static void line_editing(Session *s) {
    SessionEditor *e = &rtbbs(s)->editor;
    e->editing = e->editor_line = 1;
    e->draft.op = 'P';
    enter(s, "A");
    enter(s, "First");
    enter(s, "MiXeD MiXeD");
    enter(s, "//");
    assert(!strcmp(e->draft.body, "First\r\nMiXeD MiXeD\r\n"));
    enter(s, "S2");
    assert(e->editor_input);
    EditorTrace result = enter(s, "   MiXeD");
    assert(strstr(result.output, "Matches: 2") && !strstr(result.output, "First"));
    assert(!e->editor_input && !strcmp(result.output, enter(s, "S2 MiXeD").output));
    enter(s, "S1");
    enter(s, "  ");
    assert(e->editor_input);
    enter(s, "");
    assert(!e->editor_input && e->undo_available);
    enter(s, "S1");
    result = enter(s, "/CANCEL");
    assert(strstr(result.output, "Matches: 0") && e->editing && !e->editor_input);
    enter(s, "E1");
    enter(s, "W");
    assert(!e->editor_input && !strcmp(e->draft.body, "W\r\nMiXeD MiXeD\r\n"));
    enter(s, "/UNDO");
    assert(!strcmp(e->draft.body, "First\r\nMiXeD MiXeD\r\n"));
    enter(s, "I2");
    enter(s, ".");
    enter(s, "//");
    assert(!strcmp(e->draft.body, "First\r\n.\r\nMiXeD MiXeD\r\n"));
    enter(s, "0");
    enter(s, "WRONG");
    assert(e->editor_confirm && !s->core.pending);
    enter(s, "e");
    assert(!e->editor_confirm && e->editing);
    enter(s, "0");
    enter(s, "q");
    assert(!e->editing && !e->undo_available && !*e->draft.body);
}

static void receive_text(Session *s) {
    SessionEditor *e = &rtbbs(s)->editor;
    e->editing = e->editor_line = 1;
    e->draft.op = 'P';
    s->core.now = 42;
    enter(s, "U");
    assert(e->editor_upload && e->editor_deadline == 3042);
    s->core.now = 57;
    enter(s, "Before");
    assert(e->editor_deadline == 3057);
    enter(s, "//");
    assert(!e->editor_upload && !e->editor_input);
    enter(s, "U");
    enter(s, "bad");
    assert(e->editor_upload_question && !e->editor_upload);
    enter(s, "n");
    enter(s, "After");
    enter(s, "//");
    assert(!strcmp(e->draft.body, "Before\r\nAfter\r\n"));
    enter(s, "U");
    enter(s, "");
    assert(!*e->draft.body && e->editor_upload && e->editor_at == 1);
    enter(s, "//");
    enter(s, "/CANCEL");
}

static void submission(Session *s) {
    SessionEditor *e = &rtbbs(s)->editor;
    e->editing = 1;
    e->editor_line = 0;
    e->draft.op = 'P';
    e->draft_revision = 33;
    assert(!strcmp(enter(s, ".").output, "ERR empty body\r\n"));
    enter(s, "//SAVE");
    enter(s, "..");
    EditorTrace trace = enter(s, "/SAVE");
    assert(trace.op == 'w' && trace.cursor == 33 && e->editing);
    assert(!strcmp(trace.body, "/SAVE\r\n.\r\n"));
    trace = enter(s, "//");
    assert(trace.op == 'P' && e->editing && e->undo_available);
    enter(s, "/CANCEL");
    assert(!e->draft_revision && !e->editing);
    e->editing = 1;
    e->draft.op = 'm';
    rtbbs(s)->mail_state.mail_revision = 12;
    enter(s, "Mail body");
    assert(!enter(s, "/ATTACH 0").op);
    trace = enter(s, "/ATTACH 4");
    assert(trace.op == 'm' && trace.action == 'A' && trace.number == 4 && !trace.cursor);
    trace = enter(s, "/DETACH 4");
    assert(trace.action == 'A' && trace.number == 4 && trace.cursor == 1);
    trace = enter(s, "/SAVE");
    assert(trace.action == 'W' && trace.mail_revision == 12);
    trace = enter(s, ".");
    assert(trace.action == 'S' && trace.mail_revision == 12 && e->editing);
    enter(s, "/CANCEL");
}

static void document_destinations(Session *s) {
    SessionEditor *e = &rtbbs(s)->editor;
    e->editing = 1;
    e->draft.op = 'Y';
    strcpy(e->draft.title, "BIO");
    enter(s, "Profile");
    EditorTrace trace = enter(s, ".");
    assert(trace.op == 'Y' && !strcmp(trace.body, "BIO|Profile\r\n"));
    assert(!strcmp(e->draft.body, "Profile\r\n"));
    enter(s, "/CANCEL");

    e->editing = 1;
    e->draft.op = 'Y';
    e->draft.action = VAULT_CMD_BOARDGUIDE;
    e->draft.number = 7;
    memset(e->draft.title, 'x', VAULT_CATEGORY_BYTES + 1);
    e->draft.title[VAULT_CATEGORY_BYTES + 1] = 0;
    strcpy(e->draft.body, "A|B\r\n");
    trace = enter(s, "/SAVE");
    assert(trace.op == 'Y' && trace.action == VAULT_CMD_BOARDGUIDE && trace.number == 7);
    assert(!memcmp(trace.body, e->draft.title, VAULT_CATEGORY_BYTES));
    assert(!strcmp(trace.body + VAULT_CATEGORY_BYTES, "|A|B\r\n"));
    assert(e->editing && !strcmp(e->draft.body, "A|B\r\n"));
    assert(strlen(e->draft.title) == VAULT_CATEGORY_BYTES + 1);
    memset(e->draft.body, 'x', VAULT_GUIDE_BYTES + 1);
    e->draft.body[VAULT_GUIDE_BYTES + 1] = 0;
    trace = enter(s, ".");
    assert(!trace.op && !strcmp(trace.output, "ERR profile text\r\n"));
    assert(e->editing && strlen(e->draft.body) == VAULT_GUIDE_BYTES + 1);
    enter(s, "/CANCEL");

    e->editing = 1;
    e->draft.op = '?';
    enter(s, "Message");
    assert(!enter(s, "/SAVE").op && e->editing);
    trace = enter(s, ".");
    assert(trace.op == '?' && !rtbbs(s)->conversation.sysop_mail.pending);
    enter(s, "/CANCEL");

    e->editing = 1;
    e->draft.op = ')';
    assert(enter(s, ".").op == ')');
    enter(s, "/CANCEL");

    e->editing = e->editor_line = 1;
    e->draft.op = 'P';
    enter(s, "0");
    trace = enter(s, "/MEMO MiXeD");
    assert(trace.op == '&' && trace.action == 'M' && !strcmp(trace.body, "MiXeD"));
    assert(e->editor_confirm && e->editing);
    enter(s, "0");
    assert(!e->editing);
}

void session_editor_test(void) {
    static const SessionUiAdapter observer = {.prepare_request = capture, .emit = emit};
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
    s->core.user = 1;
    s->core.board_enabled = 1;
    s->core.wake = 1000; /* A busy session keeps the draft available after a rejected submission. */
    state->presentation.ui.language = LANGUAGE_EN;
    mode_changes(s);
    line_editing(s);
    receive_text(s);
    submission(s);
    document_destinations(s);
    free(state);
    free(s);
}
