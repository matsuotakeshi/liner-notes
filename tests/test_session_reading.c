/* Capture requests before worker submission, without opening a database. */
#include "session_internal.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int op;
    int action;
    int structured;
    int scope;
    int unread;
    uint32_t number;
    uint32_t cursor;
    uint32_t article;
    char title[BOARD_TITLE + 1];
    char output[128];
} ReadingTrace;

static void emit(Session *s, const char *text) {
    ReadingTrace *trace = s->connection.io.context;
    assert(strlen(text) < sizeof(trace->output));
    strcpy(trace->output, text);
}

static void capture(Session *s, OperationRequest *request) {
    ReadingTrace *trace = s->connection.io.context;
    assert(!trace->op);
    trace->op = request->op;
    trace->structured = s->core.structured;
    trace->action = request->action;
    trace->scope = request->scope;
    trace->unread = request->notes_unread;
    trace->number = request->number;
    trace->cursor = request->cursor;
    trace->article = request->audit_article;
    assert(strlen(request->title) < sizeof(trace->title));
    strcpy(trace->title, request->title);
}

static ReadingTrace enter(Session *s, const char *text, int handled) {
    ReadingTrace trace = {0};
    char line[256];
    assert(strlen(text) < sizeof(line));
    strcpy(line, text);
    s->connection.io.context = &trace;
    int consumed = session_impl_search_command(s, line) || session_impl_audit_request(s, line) ||
                   session_impl_article_command(s, line);
    assert(consumed == handled);
    assert(!strcmp(text, line) && !s->core.pending);
    s->connection.io.context = NULL;
    return trace;
}

static void routing(Session *s) {
    assert(!enter(s, "BOARDSX", 0).op);
    assert(!enter(s, "BOARD", 0).op);
    assert(!enter(s, "NEXT 3", 0).op);
    assert(!enter(s, "READ", 0).op);
    assert(!enter(s, "NEWEST", 0).op);
    assert(!strcmp(enter(s, "HELP Notes", 1).output, "Notes"));
    assert(!strcmp(enter(s, "NEXTBOARD", 1).output, "ERR no board\r\n"));
    assert(!strcmp(enter(s, "UNREAD", 1).output, "ERR login required\r\n"));
    s->core.board_enabled = 1;
    assert(!strcmp(enter(s, "NEXTBOARD", 1).output, "ERR login required\r\n"));
    assert(!strcmp(enter(s, "NOTES UNREAD", 1).output, "ERR login required\r\n"));
    assert(enter(s, "NOTES", 1).number == 1);
    s->core.user = 1;
    s->core.current = 12;
    assert(enter(s, "NEXTBOARD", 1).op == 'J');
    assert(enter(s, "BOARDS", 1).number == 1);
    assert(enter(s, "BOARD 4", 1).op == 'j');
    assert(!enter(s, "BOARDS 4 5", 1).op);
    assert(enter(s, "LIST", 1).number == 1);
    assert(enter(s, "READ 9", 1).op == 'R');
    assert(!enter(s, "LIST ", 1).op);
    assert(!enter(s, "READ 7x", 1).op);
}

static void navigation(Session *s) {
    rtbbs(s)->presentation.ui.enabled = 1;
    assert(enter(s, "BOARDS 5", 1).action == 'T');
    assert(enter(s, "NEXT", 1).scope && enter(s, "PREV", 1).scope);
    assert(!enter(s, "PARENT", 1).scope && enter(s, "CHILD", 1).number == 12);
    s->connection.legacy_connector = 1;
    assert(!enter(s, "NEXT", 1).scope && !enter(s, "BOARDS", 1).action);
    s->connection.legacy_connector = 0;
    strcpy(s->connection.connector_token, "x");
    assert(!enter(s, "PREV", 1).scope && !enter(s, "BOARDS", 1).action);
    s->connection.connector_token[0] = '\0';
    rtbbs(s)->presentation.ui.enabled = 0;
    assert(!enter(s, "NEXT", 1).scope);
    ReadingTrace trace = enter(s, "NOTES UNREAD 3", 1);
    assert(trace.op == 'O' && trace.unread && trace.number == 3);
    assert(!enter(s, "NOTES UNREAD 0", 1).op);
    assert(enter(s, "TREE", 1).number == 12);
    trace = enter(s, "TREE 3 7", 1);
    assert(trace.op == 'T' && trace.number == 3 && trace.cursor == 7);
    assert(!enter(s, "TREE 3 7 8", 1).op && !enter(s, "TREE 0", 1).op);
    assert(enter(s, "SEEN", 1).number == 12);
    assert(enter(s, "UNSEEN 4", 1).number == 4);
    assert(!enter(s, "NEW 2 3", 1).op);
    trace = enter(s, "UNREAD 0 4", 1);
    assert(trace.op == 'v' && !trace.number && trace.cursor == 4);
    assert(!enter(s, "UNREAD 00 4", 1).op && !enter(s, "UNREAD 0 0", 1).op);
}

static void requests(Session *s) {
    ReadingTrace trace = enter(s, "SEARCHFROM 9 MiXeD Text", 1);
    assert(trace.op == 'f' && trace.cursor == 9 && !strcmp(trace.title, "MiXeD Text"));
    assert(!enter(s, "SEARCHFROM 9", 1).op && !enter(s, "SEARCH a\tb", 1).op);
    assert(!strcmp(enter(s, "SEARCHFROM", 1).output, "ERR search cursor\r\n"));
    assert(!strcmp(enter(s, "SEARCHFROM 0 x", 1).output, "ERR search cursor\r\n"));
    assert(!strcmp(enter(s, "SEARCHFROM 2 ", 1).output, "ERR search query\r\n"));
    trace = enter(s, "SEARCHFROM 2147483647  leading", 1);
    assert(trace.cursor == 2147483647u && !strcmp(trace.title, " leading"));
    assert(!enter(s, "SEARCHFROM 2147483648 words", 1).op);
    assert(!enter(s, "SEARCHFROMX", 0).op);
    trace = enter(s, "AUDIT 10 ARTICLE 4", 1);
    assert(trace.op == 'A' && trace.number == 10 && trace.article == 4);
    assert(!enter(s, "AUDIT ARTICLE 1 ARTICLE 2", 1).op);
    SessionEditor *editor = &rtbbs(s)->editor;
    editor->draft_revision = 5;
    editor->undo_available = 1;
    trace = enter(s, "REPLY 8 With spaces", 1);
    assert(trace.op == 'e' && trace.number == 8 && !strcmp(trace.title, "With spaces"));
    assert(!editor->draft_revision && !editor->undo_available);
    assert(enter(s, "RESPOND Title", 1).number == 12);
    trace = enter(s, "POST Title", 1);
    assert(trace.op == 'e' && !trace.number);
    assert(!enter(s, "POST ", 1).op && !enter(s, "REPLY 9", 1).op);
    s->core.current = 0;
    assert(!strcmp(enter(s, "RESPOND Title", 1).output, "ERR no current article\r\n"));
}

/** Rejected starts must not activate reading or replace an earlier scan. */
static void rejected_scans(Session *s) {
    SessionRtbbsState *ui = rtbbs(s);
    ui->presentation.ui.enabled = 1;
    ui->presentation.ui.language = LANGUAGE_EN;
    ui->presentation.ui.view = UI_ARTICLE;
    ui->presentation.classic_area = CM_BOARD;
    s->core.current = 11;
    ui->reading.scan.board = 3;
    ui->reading.scan.cursor = 71;
    strcpy(ui->reading.scan.title, "saved");
    char board[] = "SCAN DESC ALL * needle";
    char mail[] = "MAIL SCAN ASC";
    for (int route = 0; route < 4; route++) {
        ReadingTrace trace = {0};
        s->connection.io.context = &trace;
        if (route == 0) {
            assert(session_impl_extended_command(s, board));
            assert(trace.cursor == UINT32_MAX && !strcmp(trace.title, "needle"));
        } else if (route == 1) {
            assert(session_impl_classic_commands(s, "P"));
            assert(trace.cursor == 10 && ui->presentation.classic_direction == 1);
        } else if (route == 2) {
            assert(session_impl_mail_command(s, mail));
            assert(trace.cursor == 1);
        } else {
            ui->mail_state.mail.reading = 1;
            ui->mail_state.mail.current = 9;
            assert(session_impl_classic_commands(s, "+1"));
            assert(trace.cursor == 10 && ui->presentation.classic_direction == 0);
        }
        assert(trace.op == (route < 2 ? 'Z' : 'm'));
        assert(trace.structured == (route >= 2) && !s->core.structured);
        assert(!strcmp(trace.output, "ERR board busy\r\n") && !s->core.pending);
        assert(!ui->reading.reader.active && ui->reading.scan.board == 3);
        assert(ui->reading.scan.cursor == 71 && !strcmp(ui->reading.scan.title, "saved"));
        s->connection.io.context = NULL;
    }
}

void session_reading_test(void) {
    static const SessionUiAdapter observer = {
        .prepare_request = capture, .emit = emit, .help = emit};
    Session *s = calloc(1, sizeof(*s));
    SessionRtbbsState *state = calloc(1, sizeof(*state));
    if (!s || !state) {
        abort();
    }
    s->ui_binding.active = &observer;
    s->ui_binding.state = state;
    s->core.active = 1;
    s->core.wake = 1; /* Inspect requests before the worker queue. */
    routing(s);
    navigation(s);
    requests(s);
    rejected_scans(s);
    free(state);
    free(s);
}
