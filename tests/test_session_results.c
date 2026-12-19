/* Verify result priority without a live connection or worker. */
#include "session_internal.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char text[1024];
    unsigned prompts;
} ResultTrace;

static int write_text(void *context, const char *text, size_t length) {
    ResultTrace *trace = context;
    size_t used = strlen(trace->text);
    assert(length < sizeof(trace->text) - used);
    memcpy(trace->text + used, text, length);
    trace->text[used + length] = 0;
    return 1;
}

static void emit(Session *s, const char *text) {
    session_impl_queue_text(s, text);
}

static void prompt(Session *s) {
    ResultTrace *trace = s->connection.io.context;
    trace->prompts++;
}

static void early_results(Session *s, OperationResult *r) {
    ResultTrace *trace = s->connection.io.context;
    PreferenceLifecycle *preferences = &rtbbs(s)->presentation.preferences;
    assert(preference_exit_begin(preferences, s->core.user, PREF_EXIT_LOGOUT));
    strcpy(r->text, "save failed");
    r->service_action = 'E';
    r->service_number = 2;
    r->mail_id = 8;
    SessionResultView view = {.status = SESSION_RESULT_IGNORED};
    session_rtbbs_result(s, r, view, 1, 1);
    view.status = SESSION_RESULT_REVOKED;
    session_rtbbs_result(s, r, view, 2, 0);
    assert(!trace->prompts && !*trace->text && preferences->exit_action == PREF_EXIT_LOGOUT);
    view.status = SESSION_RESULT_FAILED;
    session_rtbbs_result(s, r, view, 3, 1);
    assert(trace->prompts == 1 && preferences->exit_action == PREF_EXIT_LOGOUT);
    trace->text[0] = 0;
    session_rtbbs_result(s, r, view, 4, 0);
    assert(trace->prompts == 2 && !strcmp(trace->text, "save failed"));
    assert(preferences->exit_action == PREF_EXIT_NONE);
    view.status = SESSION_RESULT_OK;
    session_rtbbs_result(s, r, view, 5, 0);
    assert(trace->prompts == 3 && rtbbs(s)->presentation.ui.input == UI_REPLY);
    r->service_number = 1;
    session_rtbbs_result(s, r, view, 6, 0);
    assert(trace->prompts == 4 && rtbbs(s)->presentation.ui.input == UI_POST);
    assert(!rtbbs(s)->mail_state.mail.current);
}

static void connections(Session *s, OperationResult *r) {
    ResultTrace *trace = s->connection.io.context;
    *trace = (ResultTrace){0};
    memset(r, 0, sizeof(*r));
    r->page.kind = OPERATION_PAGE_CONNECTIONS;
    r->page.data.connections.count = 1;
    r->page.data.connections.rows[0].id = 42;
    strcpy(r->page.data.connections.rows[0].login, "sample");
    SessionResultView view = {.status = SESSION_RESULT_OK, .page = &r->page};
    r->mail_id = 11;
    rtbbs(s)->files.vault.selecting = 1;
    strcpy(rtbbs(s)->files.vault.selection, "docs");
    rtbbs(s)->files.file_selected = 9;
    rtbbs(s)->mail_state.mail_mode = 1;
    r->feedback.file_board_info = 1;
    session_rtbbs_result(s, r, view, 7, 0);
    assert(trace->prompts == 1 && !*trace->text);
    assert(!strcmp(rtbbs(s)->files.vault.path, "docs") && rtbbs(s)->files.vault_mode);
    assert(!rtbbs(s)->files.file_selected && !rtbbs(s)->mail_state.mail_mode);
    assert(rtbbs(s)->mail_state.mail.current == 11);
    s->core.admin = 1;
    s->core.user = 0;
    session_rtbbs_result(s, r, view, 8, 0);
    assert(trace->prompts == 2 && !*trace->text);
    s->core.user = 3;
    session_rtbbs_result(s, r, view, 9, 0);
    assert(trace->prompts == 3 && strstr(trace->text, "CONNECTION 42 sample "));
    assert(strstr(trace->text, "END CONNECTIONS\r\n"));
    trace->text[0] = 0;
    r->page.data.connections.count = CONNECTION_MAX + 1;
    session_rtbbs_result(s, r, view, 10, 0);
    assert(trace->prompts == 4 && !strcmp(trace->text, "ERR connection report\r\n"));
}

void session_results_test(void) {
    static const SessionUiAdapter observer = {.name = "rtbbs", .emit = emit, .prompt = prompt};
    Session *s = calloc(1, sizeof(*s));
    SessionRtbbsState *state = calloc(1, sizeof(*state));
    OperationResult *r = calloc(1, sizeof(*r));
    if (!s || !state || !r) {
        abort();
    }
    ResultTrace trace = {0};
    s->ui_binding.state = state;
    s->ui_binding.active = &observer;
    s->connection.io.context = &trace;
    s->connection.io.write = write_text;
    s->core.active = 1;
    s->core.user = 3;
    early_results(s, r);
    connections(s, r);
    free(r);
    free(state);
    free(s);
}
