/* Inspect RTBBS vault requests before the busy session rejects submission. */
#include "session_internal.h"
#include "vault_commands.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int op;
    int action;
    int structured;
    uint32_t number;
    char title[BOARD_TITLE + 1];
    char body[1024];
    char output[2048];
    unsigned prompts;
} VaultTrace;

static int write_text(void *context, const char *text, size_t length) {
    VaultTrace *trace = context;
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
    VaultTrace *trace = s->connection.io.context;
    trace->prompts++;
}

static void capture(Session *s, OperationRequest *q) {
    VaultTrace *trace = s->connection.io.context;
    assert(!trace->op);
    trace->op = q->op;
    trace->action = q->action;
    trace->structured = s->core.structured;
    trace->number = q->number;
    assert(strlen(q->body) < sizeof(trace->body) && strlen(q->title) < sizeof(trace->title));
    strcpy(trace->title, q->title);
    strcpy(trace->body, q->body);
}

static VaultTrace enter(Session *s, const char *text, int handled) {
    VaultTrace trace = {0};
    char line[1200];
    assert(strlen(text) < sizeof(line));
    strcpy(line, text);
    s->connection.io.context = &trace;
    assert(session_impl_vault_command(s, line) == handled);
    assert(!s->core.structured && !s->core.pending && !strcmp(text, line));
    s->connection.io.context = NULL;
    return trace;
}

static void queries(Session *s) {
    rtbbs(s)->presentation.ui.enabled = 1;
    assert(!enter(s, "FILEBOARDINFO path", 0).op && !enter(s, "FILEBOARDSET path", 0).op);
    assert(!enter(s, "FILEHISTORY ALL 3", 0).op);
    assert(!enter(s, "FILEBOARD", 0).op && !enter(s, "FILECHILDREN Docs", 0).op);
    assert(!enter(s, "FILEBOARDOPTIONS Docs|MENU 3", 0).op);
    assert(!enter(s, "FILERENAME 7 New", 0).op && !enter(s, "FILEUNLOCK Docs", 0).op);
    assert(!enter(s, "FILETYPE 4", 0).op && !enter(s, "FILECOPY ", 0).op);
    assert(!enter(s, "FILEBOARDSIGOP Docs|17", 0).op);
    assert(!enter(s, "files", 0).op && !enter(s, "FILES\t5", 0).op);
    assert(enter(s, "FILEBOARDS", 1).action == VAULT_CMD_BOARDS);
    assert(!enter(s, "FILEBOARDS ", 1).op && !enter(s, "FILECATEGORIES ", 1).op);
    assert(!enter(s, "FILEAUDIT ", 1).op);
    assert(!enter(s, "FILE", 0).op && !enter(s, "FILESTATS 1", 0).op);
    assert(!enter(s, "FILESEARCHFROM", 0).op && !enter(s, "FILESX", 0).op);
    assert(!enter(s, "FILES ", 1).op && !enter(s, "FILE 0", 1).op);
    assert(!enter(s, "FILEAUDIT 2147483647", 1).op);
    assert(!enter(s, "FILESEARCHFROM 2147483647 term", 1).op);
    assert(enter(s, "FILESEARCHFROM 2147483646 term", 1).number == 2147483646u);
    char query[160] = "FILESEARCH ";
    size_t start = strlen(query);
    memset(query + start, 'x', 130);
    assert(!enter(s, query, 1).op);
    query[start + 129] = 0;
    assert(strlen(enter(s, query, 1).body) == 129);
    VaultTrace trace = enter(s, "FILES", 1);
    assert(trace.op == 'Y' && trace.action == VAULT_CMD_LIST && !trace.number && trace.structured);
    assert(enter(s, "FILE 2147483646", 1).action == VAULT_CMD_INFO);
    assert(enter(s, "FILEAUDIT", 1).action == VAULT_CMD_AUDIT);
    assert(enter(s, "FILEBOARDS 5", 1).action == VAULT_CMD_BOARDS);
    assert(enter(s, "FILECATEGORIES", 1).action == VAULT_CMD_CATEGORIES);
    assert(!enter(s, "FILEBOARDS 5 ", 1).op);
    trace = enter(s, "FILESEARCHFROM 3  Keyword", 1);
    assert(trace.action == VAULT_CMD_SEARCH && trace.number == 3 &&
           !strcmp(trace.body, " Keyword"));
    trace = enter(s, "FILESINFROM 4 Archive", 1);
    assert(trace.action == VAULT_CMD_IN && trace.number == 4 && !strcmp(trace.title, "Archive"));
    trace = enter(s, "FILENEWSFROM 9 2026-12-18", 1);
    assert(trace.action == VAULT_CMD_NEWS && trace.number == 9 &&
           !strcmp(trace.body, "2026-12-18"));
    assert(!enter(s, "FILENEWSFROM 9 ", 1).op && !enter(s, "FILESEARCH Bad\tText", 1).op);
    s->connection.legacy_connector = 1;
    assert(!enter(s, "FILES 5", 1).structured);
    s->connection.legacy_connector = 0;
    s->core.board_enabled = 0;
    assert(!enter(s, "FILES", 1).op && !enter(s, "FILEDELETE 3 CONFIRM", 1).op);
    s->core.board_enabled = 1;
}

static void changes(Session *s) {
    assert(!enter(s, "FILEDELETE 3", 1).op && !enter(s, "FILEDELETE 3 CONFIRM ", 1).op);
    assert(!enter(s, "FILEHIDE 3  CONFIRM", 1).op && !enter(s, "FILERESTORE 3 confirm", 1).op);
    VaultTrace trace = enter(s, "FILEDELETE 3 CONFIRM", 1);
    assert(trace.action == VAULT_CMD_DELETE && !trace.structured && trace.number == 3);
    assert(enter(s, "FILEHIDE 3 CONFIRM", 1).action == VAULT_CMD_HIDE);
    assert(enter(s, "FILERESTORE 3 CONFIRM", 1).action == VAULT_CMD_RESTORE);
    trace = enter(s, "FILECATEGORY 7 New Group", 1);
    assert(trace.action == VAULT_CMD_CATEGORY && !strcmp(trace.title, "New Group"));
    assert(!enter(s, "FILECATEGORY 7", 1).op);
    trace = enter(s, "FILEDESC 7", 1);
    assert(trace.action == VAULT_CMD_DESCRIPTION && !*trace.body);
    assert(!enter(s, "FILEDESC 7X", 1).op);
    assert(enter(s, "FILEDESC 7 ", 1).action == VAULT_CMD_DESCRIPTION);
    assert(!enter(s, "FILECATEGORY 7 ", 1).op);
    assert(!enter(s, "FILECATEGORY 7 title\177", 1).op);
    assert(!enter(s, "FILEDESC 7 tab\t", 1).op);
    trace = enter(s, "FILEDESC 7 \200\377", 1);
    assert(trace.action == VAULT_CMD_DESCRIPTION && !strcmp(trace.body, "\200\377"));
    char line[260] = "FILEDESC 7 ";
    size_t start = strlen(line);
    memset(line + start, 'a', 241);
    assert(!enter(s, line, 1).op);
    line[start + 240] = 0;
    assert(strlen(enter(s, line, 1).body) == 240);
    rtbbs(s)->presentation.ui.enabled = 0;
}

static void receipts(Session *s) {
    BoardResult *result = calloc(1, sizeof(*result));
    if (!result) {
        abort();
    }
    VaultTrace trace = {0};
    s->connection.io.context = &trace;
    BatchSelection *batch = &rtbbs(s)->files.batch;
    assert(batch_add_sized(batch, 31, BATCH_CAPACITY, 256));
    batch_downloaded(batch, 31);
    uint32_t next = 0;
    assert(batch_copy_begin(batch, "dest", &next) == 1 && next == 31);
    assert(batch_copy_complete(batch) == 0 && batch->copied[0]);
    result->feedback.batch_match = 1;
    result->feedback.count = 2;
    result->feedback.ids[0] = 7;
    result->feedback.ids[1] = 9;
    assert(session_impl_vault_edit_result(s, result, 0));
    assert(trace.prompts == 1 && !strcmp(trace.output, "BATCH 2 7,9\r\n"));
    assert(batch->count == 2 && batch->ids[0] == 7 && batch->ids[1] == 9);
    assert(!batch->sizes[0] && !batch->done[0] && !batch->copied[0]);
    assert(!batch->copy_at && !strcmp(batch->copy_path, "dest"));
    result->feedback.batch_match = 0;
    assert(batch_copy_begin(batch, "dest", &next) == 1 && next == 7);
    assert(!session_impl_batch_copy_result(s, result, 0));
    rtbbs(s)->files.batch_copying = 1;
    assert(session_impl_batch_copy_result(s, result, 0));
    assert(!batch->copied[0] && !rtbbs(s)->files.batch_copying && trace.prompts == 2);
    assert(batch_copy_begin(batch, "dest", &next) == 1 && next == 7);
    rtbbs(s)->files.batch_copying = 1;
    result->feedback.file_copied = 1;
    assert(session_impl_batch_copy_result(s, result, 0));
    assert(trace.action == VAULT_CMD_COPY && trace.number == 9 && !strcmp(trace.body, "dest"));
    assert(batch->copied[0] && !batch->copied[1] && trace.prompts == 2);
    assert(session_impl_batch_copy_result(s, result, 0));
    assert(batch->copied[1] && !rtbbs(s)->files.batch_copying && trace.prompts == 3);
    result->feedback.file_copied = 0;
    result->feedback.file_guide = 1;
    strcpy(result->draft_title, "Title");
    strcpy(result->draft_body, "Guide");
    assert(session_impl_vault_edit_result(s, result, 0));
    SessionEditor *editor = &rtbbs(s)->editor;
    assert(editor->editing && editor->draft.action == VAULT_CMD_BOARDGUIDE &&
           editor->editor_at == 1);
    assert(!strcmp(editor->draft.body, "Guide") && !strcmp(editor->draft.title, "Title"));
    result->feedback.file_guide = 0;
    assert(!session_impl_vault_edit_result(s, result, 0) && editor->editing);
    result->feedback.file_updated = 1;
    assert(!session_impl_vault_edit_result(s, result, 0));
    assert(!editor->editing && !*editor->draft.body && trace.prompts == 4);
    s->connection.io.context = NULL;
    free(result);
}

/** An oversized receipt stops at the last slot. A shorter page retires old numbers. */
static void child_receipts(Session *s) {
    BoardResult *result = calloc(1, sizeof(*result));
    if (!result) {
        abort();
    }
    VaultTrace trace = {0};
    s->connection.io.context = &trace;
    VaultNavigation *vault = &rtbbs(s)->files.vault;
    vault_navigation_begin(vault, "games");
    assert(vault_navigation_complete(vault, 1));
    result->feedback.child_count = UINT32_MAX;
    result->feedback.child_next = 18;
    strcpy(result->feedback.children[0], "games/a");
    memset(result->feedback.children[15], 'b', 48);
    assert(!session_impl_vault_children_result(s, result, 0) && !trace.prompts);
    result->feedback.file_children = 1;
    assert(session_impl_vault_children_result(s, result, 0));
    assert(vault->count == 16 && vault->next == 18 && trace.prompts == 1);
    assert(!strcmp(vault_children_select(vault, 1), "games/a"));
    assert(strlen(vault_children_select(vault, 16)) == 48 && !vault_children_select(vault, 17));
    result->feedback.child_count = 1;
    result->feedback.child_next = 0;
    strcpy(result->feedback.children[0], "games/c");
    assert(session_impl_vault_children_result(s, result, 0));
    assert(!strcmp(vault_children_select(vault, 1), "games/c"));
    assert(!vault_children_select(vault, 16) && vault->count == 1 && !vault->next);
    result->feedback.child_count = 0;
    assert(session_impl_vault_children_result(s, result, 0));
    assert(!vault_children_select(vault, 1) && vault->child_view && trace.prompts == 3);
    assert(!strcmp(vault_navigation_path(vault), "games"));
    s->connection.io.context = NULL;
    free(result);
}

static void capture_guide(Session *s, OperationRequest *q) {
    VaultTrace *trace = s->connection.io.context;
    const OperationRequest *draft = &rtbbs(s)->editor.draft;
    assert(q->op == 'Y' && q->action == VAULT_CMD_BOARDGUIDE);
    assert(strlen(q->body) == 48 + 1 + 8192);
    assert(!memcmp(q->body, draft->title, 48) && q->body[48] == '|');
    assert(!strcmp(q->body + 49, draft->body));
    trace->op = q->op;
}

static void guide_limits(Session *s) {
    static const SessionUiAdapter observer = {
        .name = "rtbbs", .prepare_request = capture_guide, .emit = emit, .prompt = prompt};
    const SessionUiAdapter *previous = s->ui_binding.active;
    VaultTrace trace = {0};
    s->connection.io.context = &trace;
    s->ui_binding.active = &observer;
    SessionEditor *editor = &rtbbs(s)->editor;
    editor->editing = 1;
    editor->draft.op = 'Y';
    editor->draft.action = VAULT_CMD_BOARDGUIDE;
    memset(editor->draft.title, 'd', 48);
    editor->draft.title[48] = 0;
    memset(editor->draft.body, 'x', 8192);
    editor->draft.body[8192] = 0;
    char save[] = "/SAVE";
    assert(session_impl_editor_input(s, save) && trace.op == 'Y');
    assert(editor->editing && !s->core.pending && strlen(editor->draft.body) == 8192);
    memset(&trace, 0, sizeof(trace));
    strcpy(editor->draft.body + 8192, "y");
    assert(session_impl_editor_input(s, save) && !trace.op);
    assert(!strcmp(trace.output, "ERR profile text\r\n"));
    assert(editor->editing && strlen(editor->draft.body) == 8193);
    s->ui_binding.active = previous;
    s->connection.io.context = NULL;
}

void session_vault_test(void) {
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
    queries(s);
    changes(s);
    receipts(s);
    child_receipts(s);
    guide_limits(s);
    free(state);
    free(s);
}
