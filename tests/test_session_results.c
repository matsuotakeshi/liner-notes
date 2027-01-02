/* Verify result priority without a live connection or worker. */
#include "chat.h"
#include "session_big_model.h"
#include "session_erika_k.h"
#include "session_internal.h"
#include "session_mmm_internal.h"
#include "session_net_cock.h"
#include "session_vs.h"
#include "session_wani_bbs.h"
#include "session_wwiv.h"
#include "transfer_mode.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char text[1024];
    unsigned prompts;
    unsigned notifications;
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

static void observe_mail(Session *s, uint32_t user, int deny, uint32_t revision) {
    ResultTrace *trace = s->connection.io.context;
    trace->notifications++;
    assert(user == s->core.user && deny == s->core.mail_notify_deny);
    assert(revision == s->core.mail_notify_revision);
    session_rtbbs_mail_notify(s, user, deny, revision);
}

static void mail_preference_result(Session *s, OperationResult *r) {
    ResultTrace trace = {0};
    SessionUiAdapter adapter = *session_ui_rtbbs();
    adapter.mail_notify = observe_mail;
    SessionUiConfig config = session_ui_default();
    config.adapters[0] = &adapter;
    SessionIO io = {.context = &trace, .write = write_text};
    assert(session_init_ui(s, io, 91, 2, 1, 1, 0, LANGUAGE_EN, &config));
    s->core.user = 3;
    NotificationState *state = &rtbbs(s)->conversation.notifications;
    state->mail.arrivals = 2;
    r->session = 91;
    r->slot = 2;
    r->mail_notify_user = 3;
    r->mail_notify_revision = 8;
    r->mail_notify_deny = 1;
    session_result(s, r, 10);
    assert(trace.notifications == 1 && state->mail.denied && !state->mail.arrivals);
    assert(state->mail.revision == 8);
    r->mail_notify_deny = 0;
    r->mail_notify_revision = 7;
    session_result(s, r, 11);
    assert(trace.notifications == 1 && state->mail.denied);
    r->mail_notify_revision = 9;
    r->feedback.failed = 1;
    session_result(s, r, 12);
    assert(trace.notifications == 1 && state->mail.denied && s->core.mail_notify_revision == 8);

    /* Login clears the old view, then restores the accepted account snapshot. */
    r->feedback.failed = 0;
    r->auth = 4;
    r->mail_notify_user = 4;
    r->mail_notify_revision = 1;
    r->mail_notify_deny = 1;
    session_result(s, r, 13);
    assert(s->core.user == 4 && s->core.mail_notify_revision == 1);
    assert(state->mail.revision == 1 && state->mail.denied);
    session_dispose(s);
    memset(r, 0, sizeof(*r));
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

static void mmm_board_results(Session *s, OperationResult *r) {
    MmmUi *m = mmm_state(s);
    const SessionUiAdapter *ui = s->ui_binding.active;
    SessionResultView view = {.status = SESSION_RESULT_OK, .page = &r->page};
    m->job = JOB_BOARD;
    m->article = 17;
    m->search_next = 12;
    m->search_responses = 1;
    strcpy(m->search, "Previous");
    r->service_action = '1';
    r->board_grant = 19;
    r->board_has_children = 1;
    ui->result(s, r, view, 10, 0);
    assert(m->job == JOB_NONE && m->board_has_children && m->article == 17);
    assert(m->input == INPUT_BOARD_PASSWORD && m->lock == 19);
    assert(m->search_next == 12 && m->search_responses && !strcmp(m->search, "Previous"));

    m->input = INPUT_NONE;
    m->action = OPEN_BOARD_MENU;
    m->job = JOB_BOARD;
    r->service_action = 0;
    ui->result(s, r, view, 10, 0);
    assert(m->screen == BOARD_SCREEN && !m->article);
    assert(!m->search_next && !m->search_responses && !*m->search);

    m->job = JOB_NEW_PAGE;
    m->continuous = 1;
    m->stream_at = 4;
    m->stream_seen = 31;
    r->page.data.articles.count = 2;
    r->page.data.articles.rows[0].id = 42;
    r->page.data.articles.rows[1].id = 89;
    r->page.data.articles.next = 98;
    ui->result(s, r, view, 11, 0);
    assert(m->job == JOB_NONE && !m->row_count && m->stream_at == 4);
    m->job = JOB_NEW_PAGE;
    r->page.kind = OPERATION_PAGE_ARTICLES;
    ui->result(s, r, view, 12, 0);
    assert(m->row_count == 2 && m->rows[0] == 42 && m->rows[1] == 89);
    assert(!m->stream_at && m->stream_next == 98 && m->stream_seen == 31);

    view.status = SESSION_RESULT_FAILED;
    m->job = JOB_STREAM_SEEN;
    ui->result(s, r, view, 13, 0);
    assert(!m->stream_seen && !m->continuous && m->stream_paused);
    m->stream_is_board = m->topics = 1;
    m->job = JOB_UNLOCK;
    ui->result(s, r, view, 14, 0);
    assert(!m->stream_paused && !m->stream_is_board && !m->topics);
}

static void mmm_composition_results(Session *s, OperationResult *r) {
    MmmUi *m = mmm_state(s);
    const SessionUiAdapter *ui = s->ui_binding.active;
    SessionResultView view = {.status = SESSION_RESULT_OK};
    m->job = JOB_PREPARE;
    m->post_parent = 13;
    m->note_board = 7;
    m->mail_to = 12;
    strcpy(m->body, "previous text");
    s->core.board = 5;
    ui->result(s, r, view, 15, 0);
    assert(m->input == INPUT_TITLE && !m->mail_to && !m->body[0]);
    assert(m->post_parent == 13 && m->note_board == 5);

    m->job = JOB_NOTE_DRAFT;
    r->draft_loaded = 1;
    r->board = 8;
    r->draft_parent = 11;
    r->draft_revision = 15;
    strcpy(r->draft_title, "title");
    strcpy(r->draft_body, "body");
    ui->result(s, r, view, 16, 0);
    assert(m->input == INPUT_EDITOR && m->note_draft_revision == 15);
    assert(m->note_board == 8 && m->post_parent == 11);
    assert(!strcmp(m->title, "title") && !strcmp(m->body, "body"));

    m->job = JOB_TRANSFER;
    s->connection.zmodem_start = 1;
    r->binary_enter = 1;
    view.status = SESSION_RESULT_FAILED;
    ui->result(s, r, view, 17, 0);
    assert(!s->connection.zmodem_start && !s->connection.zmodem);
    r->feedback.checkpoint_saved = 1;
    m->job = JOB_OFF;
    ui->result(s, r, view, 18, 0);
    assert(!s->core.closing);
    view.status = SESSION_RESULT_OK;
    m->job = JOB_OFF;
    ui->result(s, r, view, 19, 0);
    assert(s->core.closing);
}

static void composition_line_test(Session *s, const SessionUiAdapter *ui) {
    memset(s, 0, sizeof(*s));
    s->ui_binding.active = ui;
    s->ui_binding.state = calloc(1, ui->state_size);
    assert(s->ui_binding.state);
    MmmUi *m = mmm_state(s);
    m->input = INPUT_TITLE;
    ui->line(s, (char[]){"Title"}, 5);
    if (ui == session_ui_ktbbs()) {
        assert(m->input == INPUT_KTBBS_CONFIRM);
        ui->line(s, (char[]){"Y"}, 1);
    }
    assert(m->input == INPUT_BODY && m->insert_at == 1 && !strcmp(m->title, "Title"));
    ui->line(s, (char[]){"MiXeD"}, 5);
    assert(m->insert_at == 2 && !strcmp(m->body, "MiXeD\r\n"));
    if (ui == session_ui_ktbbs()) {
        ui->line(s, (char[]){"//"}, 2);
    } else {
        ui->line(s, (char[]){"."}, 1);
    }
    assert(m->input == INPUT_EDITOR);
    mmm_ui_editor(s, (char[]){"i 1"});
    assert(m->input == INPUT_BODY && m->insert_at == 1);
    ui->line(s, (char[]){"first"}, 5);
    assert(!strcmp(m->body, "first\r\nMiXeD\r\n"));
    m->input = INPUT_EDITOR;
    mmm_ui_editor(s, (char[]){"q"});
    assert(m->input == INPUT_NONE && !m->title[0] && !m->body[0] && !m->undo);
    free(s->ui_binding.state);
}

static void sysop_composition_test(Session *s, const SessionUiAdapter *ui) {
    memset(s, 0, sizeof(*s));
    s->ui_binding.active = ui;
    s->ui_binding.state = calloc(1, ui->state_size);
    assert(s->ui_binding.state);
    int *sysop = ui == session_ui_wwiv() ? &wwiv_state(s)->sysop_mail : &erika_state(s)->sysop_mail;
    *sysop = 1;
    MmmUi *m = mmm_state(s);
    m->input = INPUT_EDITOR;
    strcpy(m->title, "question");
    mmm_ui_editor(s, (char[]){"w"});
    assert(*sysop && !s->core.pending && !m->job && m->input == INPUT_EDITOR);
    strcpy(m->body, "message");
    /* The inactive session rejects submission. Keep the text and recipient mode. */
    mmm_ui_editor(s, (char[]){"w"});
    assert(*sysop && !s->core.pending && !m->job && m->input == INPUT_EDITOR);
    assert(!strcmp(m->title, "question") && !strcmp(m->body, "message"));
    free(s->ui_binding.state);
}

static void draft_restore_test(Session *s, OperationResult *r, const SessionUiAdapter *ui,
                               MmmJob job) {
    memset(s, 0, sizeof(*s));
    memset(r, 0, sizeof(*r));
    s->ui_binding.active = ui;
    s->ui_binding.state = calloc(1, ui->state_size);
    assert(s->ui_binding.state);
    s->core.user = 3;
    MmmUi *m = mmm_state(s);
    m->mail_to = m->mail_revision = m->mail_parent = 4;
    m->attachments = (MailAttachments){.count = 1, .ids = {27}};
    m->undo = 1;
    strcpy(m->undo_body, "undo");
    strcpy(m->title, "previous");
    strcpy(m->body, "old text");
    r->board = 13;
    r->draft_parent = 18;
    r->draft_revision = 28;
    strcpy(r->draft_title, "subject");
    strcpy(r->draft_body, "first\nsecond");

    SessionResultView view = {.status = SESSION_RESULT_OK};
    m->job = job;
    ui->result(s, r, view, 1, 0);
    assert(m->input == INPUT_NONE && !strcmp(m->body, "old text"));
    assert(m->undo && m->mail_to == 4 && m->attachments.count == 1);

    r->draft_loaded = 1;
    m->job = job;
    view.status = SESSION_RESULT_FAILED;
    ui->result(s, r, view, 2, 0);
    assert(m->input == INPUT_NONE && !strcmp(m->title, "previous"));
    assert(m->undo && m->mail_revision == 4 && m->attachments.ids[0] == 27);

    m->job = job;
    view.status = SESSION_RESULT_OK;
    ui->result(s, r, view, 3, 0);
    memset(r, 0, sizeof(*r));
    assert(m->job == JOB_NONE && m->input == INPUT_EDITOR);
    assert(!m->undo && !m->undo_body[0] && !m->attachments.count && !m->attachments.ids[0]);
    assert(!m->mail_to && !m->mail_revision && !m->mail_parent);
    assert(m->note_board == 13 && m->post_parent == 18 && m->note_draft_revision == 28);
    assert(!strcmp(m->title, "subject") && !strcmp(m->body, "first\nsecond"));
    free(s->ui_binding.state);
}

static void mmm_results_test(Session *s, OperationResult *r, const SessionUiAdapter *ui) {
    memset(s, 0, sizeof(*s));
    memset(r, 0, sizeof(*r));
    s->ui_binding.active = ui;
    s->ui_binding.state = calloc(1, ui->state_size);
    assert(s->ui_binding.state);
    mmm_board_results(s, r);
    mmm_composition_results(s, r);
    free(s->ui_binding.state);
}

/* A pending job owns the selection. Do not advance past a rejected stream read. */
static void busy_note_requests(Session *s, const SessionUiAdapter *ui) {
    memset(s, 0, sizeof(*s));
    s->ui_binding.active = ui;
    s->ui_binding.state = calloc(1, ui->state_size);
    assert(s->ui_binding.state);
    ResultTrace trace = {0};
    s->connection.io = (SessionIO){.context = &trace, .write = write_text};
    s->core.active = s->core.pending = 1;
    s->core.user = 3;
    MmmUi *m = mmm_state(s);
    m->job = JOB_READ;
    m->page_start = 7;
    m->board_target = 5;
    m->post_parent = 17;
    mmm_index_page(s, 11);
    mmm_ui_board(s, 9);
    mmm_ui_prepare_post(s, 0);
    assert(m->page_start == 7 && m->board_target == 5 && m->post_parent == 17);
    m->continuous = 1;
    m->rows[0] = 12;
    m->row_count = 1;
    mmm_stream_step(s);
    assert(m->stream_paused && !m->continuous && !m->stream_at);
    assert(s->core.pending && m->job == JOB_READ);

    /* A refused start cannot replace a paused board scan. A line resume
     * must retain the pending receipt, even when its submission is busy. */
    m->screen = NEW_SCREEN;
    m->stream_is_board = 1;
    m->stream_next = 22;
    m->stream_seen = 66;
    m->stream_seen_board = 8;
    assert(!mmm_start_new_scan(s, 1));
    assert(!m->continuous && m->stream_paused && m->stream_is_board);
    assert(mmm_service_line(s, (char[]){"c"}));
    assert(m->continuous && !m->stream_paused && m->stream_is_board);
    mmm_stream_step(s);
    assert(m->stream_paused && !m->continuous && m->stream_is_board);
    assert(m->stream_seen == 66 && m->stream_seen_board == 8);
    assert(!m->stream_at && m->stream_next == 22 && m->rows[0] == 12);
    assert(s->core.pending && m->job == JOB_READ);
    s->connection.io = (SessionIO){0};
    free(s->ui_binding.state);
}

static void mmm_input_test(Session *s, const SessionUiAdapter *ui) {
    memset(s, 0, sizeof(*s));
    s->ui_binding.active = ui;
    s->ui_binding.state = calloc(1, ui->state_size);
    assert(s->ui_binding.state);
    MmmUi *m = s->ui_binding.state;
    m->input = INPUT_TITLE;
    ui->line(s, (char[]){"Mixed Case"}, 10);
    assert(!strcmp(m->title, "Mixed Case") && m->input == INPUT_BODY && m->insert_at == 1);
    ui->line(s, (char[]){"w"}, 1);
    ui->line(s, (char[]){"Line Two"}, 8);
    ui->line(s, (char[]){"."}, 1);
    assert(m->input == INPUT_EDITOR && !strcmp(m->body, "w\r\nLine Two\r\n"));
    ui->line(s, (char[]){"r 2 Two II"}, 10);
    assert(!strcmp(m->body, "w\r\nLine II\r\n"));
    ui->line(s, (char[]){"d !2"}, 4);
    assert(!strcmp(m->body, "Line II\r\n"));
    ui->line(s, (char[]){"i 1"}, 3);
    assert(m->input == INPUT_BODY && m->insert_at == 1 && !m->numbered);
    ui->line(s, (char[]){"Start"}, 5);
    ui->line(s, (char[]){"."}, 1);
    assert(!strcmp(m->body, "Start\r\nLine II\r\n"));
    ui->line(s, (char[]){"a"}, 1);
    assert(m->input == INPUT_BODY && m->insert_at == 3 && m->numbered);
    ui->line(s, (char[]){"."}, 1);
    ui->line(s, (char[]){"q"}, 1);
    assert(m->input == INPUT_NONE && !m->body[0] && !m->title[0]);

    m->screen = OPEN_SCREEN;
    ui->key(s, '\'');
    assert(m->input == INPUT_FIND && m->search_responses);
    s->core.pending = 1;
    m->article = 8;
    m->root = 3;
    ui->line(s, (char[]){"Mixed Case"}, 10);
    assert(m->input == INPUT_NONE && m->search_next == 7 && m->search_responses);
    assert(m->browse_root == 3 && m->descending && !strcmp(m->search, "Mixed Case"));
    ui->key(s, 'F');
    assert(m->search_next == 7 && m->search_responses);
    ui->key(s, 'b');
    assert(m->input == INPUT_NOTE && !m->search_responses);
    assert(!m->search_next && !strcmp(m->search, "Mixed Case"));
    m->screen = INDEX_SCREEN;
    m->input = INPUT_NONE;
    ui->key(s, 'f');
    ui->line(s, (char[]){"Title"}, 5);
    assert(!m->search_responses && m->search_next == UINT32_MAX && !m->browse_root);
    assert(!strcmp(m->search, "Title"));
    char query[82];
    memset(query, 'x', sizeof(query) - 1);
    query[81] = 0;
    ui->key(s, 'f');
    ui->line(s, query, 81);
    assert(m->input == INPUT_NONE && !strcmp(m->search, "Title"));
    query[80] = 0;
    ui->key(s, 'f');
    ui->line(s, query, 80);
    assert(m->input == INPUT_NONE && !strcmp(m->search, query));
    s->core.pending = 0;
    m->input = INPUT_NONE;
    m->screen = NEW_SCREEN;
    m->stream_paused = 1;
    ui->key(s, 'C');
    assert(m->continuous && !m->stream_paused);
    free(s->ui_binding.state);
}

static int ignore_telegram(void *context, const ChatEvent *event) {
    (void)context;
    (void)event;
    return 1;
}

typedef struct {
    unsigned private_count, public_count;
} DeliveryTrace;

static int receive_chat(void *context, const ChatEvent *event) {
    DeliveryTrace *trace = context;
    if (event->kind == 'I') {
        assert(!strcmp(event->text, "private"));
        trace->private_count++;
    } else if (event->kind == 'S' && !event->replay) {
        assert(!strcmp(event->text, "public"));
        trace->public_count++;
    }
    return 1;
}

static int accept_output(void *context, const char *text, size_t length) {
    (void)context;
    (void)text;
    (void)length;
    return 1;
}

static void chat_completion(Session *s, OperationResult *r, uint64_t now) {
    if (s->ui_binding.active == session_ui_rtbbs()) {
        rtbbs(s)->conversation.chat_pending = 1;
        assert(session_impl_chat_result(s, r, now));
    } else {
        mmm_chat_result(s, r, now);
    }
}

/* A reused line must not receive an earlier generation's private text,
 * including as public speech when both participants have joined the room. */
static void chat_delivery_test(Session *s, OperationResult *r, const SessionUiAdapter *ui) {
    memset(s, 0, sizeof(*s));
    memset(r, 0, sizeof(*r));
    s->ui_binding.active = ui;
    s->ui_binding.state = calloc(1, ui->state_size);
    assert(s->ui_binding.state);
    s->connection.io.write = accept_output;
    s->core.active = 1;
    s->core.id = 21;
    s->core.user = 3;
    r->chat_action = 'J';
    strcpy(r->chat_login, "sender");
    strcpy(r->chat_name, "Sender");
    chat_completion(s, r, 1000);
    DeliveryTrace trace = {0};
    assert(chat_join(23, 4, "first", "First", receive_chat, &trace));
    r->chat_action = 'D';
    r->chat_target = 23;
    r->chat_generation = chat_target_generation(21, 23);
    assert(r->chat_generation);
    strcpy(r->text, "private");
    chat_disconnect(23);
    assert(chat_join(23, 5, "next", "Next", receive_chat, &trace));
    chat_completion(s, r, 2000);
    assert(!trace.private_count && !trace.public_count);
    r->chat_generation = chat_target_generation(21, 23);
    chat_completion(s, r, 2000);
    assert(trace.private_count == 1 && !trace.public_count);
    r->chat_action = 'S';
    strcpy(r->text, "public");
    chat_completion(s, r, 60000);
    assert(trace.private_count == 1 && trace.public_count == 1);
    chat_disconnect(23);
    chat_disconnect(21);
    free(s->ui_binding.state);
}

/* KTBBS resolves a typed line at selection, before the message is entered. */
static void ktbbs_recipient_test(Session *s, KtbbsUi *k) {
    ChatPreferences prefs = {0};
    s->core.id = 21;
    assert(chat_register(21, s->core.user, "from", "Sender", ignore_telegram, NULL, &prefs));
    assert(chat_register(23, 4, "first", "First", ignore_telegram, NULL, &prefs));
    uint64_t generation = chat_target_generation(21, 23);
    assert(generation);
    ktbbs_line(s, (char[]){"T #23"});
    assert(k->question == KT_TELEGRAM_TEXT && k->destination.connection == 23);
    chat_disconnect(23);
    assert(chat_register(23, 5, "next", "Next", ignore_telegram, NULL, &prefs));
    assert(chat_target_generation(21, 23) != generation);
    assert(k->destination.generation == generation);
    ktbbs_line(s, (char[]){""});
    assert(k->question == KT_READY);
    ktbbs_line(s, (char[]){"T"});
    ktbbs_line(s, (char[]){"23"});
    assert(k->question == KT_TELEGRAM_TEXT && k->destination.connection == 23);
    assert(k->destination.generation == chat_target_generation(21, 23));
    ktbbs_line(s, (char[]){""});
    assert(k->question == KT_READY);
    chat_disconnect(23);
    chat_disconnect(21);
}

static void ktbbs_route_test(Session *s) {
    memset(s, 0, sizeof(*s));
    const SessionUiAdapter *ui = session_ui_ktbbs();
    s->ui_binding.active = ui;
    s->ui_binding.state = calloc(1, ui->state_size);
    assert(s->ui_binding.state);
    s->core.active = 1;
    s->core.user = 3;
    KtbbsUi *k = s->ui_binding.state;
    k->shared.screen = MAIL_SCREEN;
    k->mail_id = 38;
    ktbbs_line(s, (char[]){"  k"});
    assert(k->question == KT_MAIL_DELETE_CONFIRM && k->delete_id == 38);
    /* A pending confirmation consumes T, even though it normally opens telegrams. */
    ktbbs_line(s, (char[]){"T"});
    assert(k->question == KT_READY && k->shared.screen == MAIL_SCREEN);
    ktbbs_line(s, (char[]){"K #72"});
    assert(k->question == KT_MAIL_DELETE_CONFIRM && k->delete_id == 72);
    ktbbs_line(s, (char[]){"0"});
    assert(k->question == KT_READY && k->shared.screen == MAIL_SCREEN);
    ktbbs_line(s, (char[]){"T"});
    assert(k->question == KT_TELEGRAM_TO);
    ktbbs_line(s, (char[]){"0"});
    ktbbs_recipient_test(s, k);
    k->shared.screen = FILER_SCREEN;
    k->upload_protocol = 1;
    ktbbs_line(s, (char[]){"0"});
    assert(!k->upload_protocol && k->shared.screen == FILER_SCREEN);
    ktbbs_line(s, (char[]){"S"});
    assert(k->question == KT_FILE_TEXT);
    ktbbs_line(s, (char[]){"0"});
    ktbbs_line(s, (char[]){"D"});
    assert(k->question == KT_FILE_ID);
    ktbbs_line(s, (char[]){"0"});
    k->shared.screen = MAIN_SCREEN;
    ktbbs_line(s, (char[]){"K"});
    assert(k->question == KT_DELETE_ID);
    free(s->ui_binding.state);
}

static void wani_route_test(Session *s) {
    memset(s, 0, sizeof(*s));
    const SessionUiAdapter *ui = session_ui_wani_bbs();
    s->ui_binding.active = ui;
    s->ui_binding.state = calloc(1, ui->state_size);
    assert(s->ui_binding.state);
    s->core.active = 1;
    s->core.user = 3;
    WaniUi *u = s->ui_binding.state;
    u->common.screen = MAIL_SCREEN;
    wani_line(s, (char[]){"passwd"});
    assert(wani_secret(s) && !wani_ready(s));
    char answer[] = "topic -w";
    wani_line(s, answer);
    assert(!answer[0] && !strcmp(u->change.old_password, "topic -w"));
    assert(u->password_step == 2 && !u->topic_step);
    wani_line(s, (char[]){"/CANCEL"});
    assert(wani_ready(s) && !u->change.old_password[0] && u->common.screen == MAIL_SCREEN);
    wani_line(s, (char[]){"topic -w"});
    assert(!wani_ready(s) && !wani_secret(s) && u->topic_step == 1);
    u->topic_step = 0;
    wani_line(s, (char[]){"topic -d"});
    assert(!wani_ready(s) && !wani_secret(s) && u->topic_step == 2);
    u->topic_step = 0;
    u->common.screen = OPEN_SCREEN;
    u->mode = WANI_VIEW_FLAT;
    u->view = WANI_ARTICLE;
    u->traversal = 1;
    u->opening = 1;
    u->unread = 1;
    u->range_active = 1;
    strcpy(u->query, "term");
    wani_line(s, (char[]){"Z"});
    assert(u->view == WANI_HOME_BOARD && u->common.screen == BOARD_SCREEN);
    assert(!u->traversal && !u->opening && !u->unread && !u->range_active && !u->query[0]);
    free(s->ui_binding.state);
}

static void batch_disconnect_test(Session *s) {
    MmmUi *m = mmm_state(s);
    BatchSelection *files = &m->files;
    ResultTrace trace = {0};
    s->connection.io.context = &trace;
    s->connection.io.write = write_text;
    s->core.active = 1;
    for (unsigned flags = 0; flags < 16; flags++) {
        trace.text[0] = 0;
        s->connection.zmodem_start = 1;
        s->connection.zmodem = 1;
        batch_reset(files);
        assert(batch_add(files, 31, BATCH_CAPACITY));
        assert(batch_add(files, 99, BATCH_CAPACITY));
        s->connection.zmodem_receive = MAIL_SEND_BATCH;
        session_transfer_receipt(s, 31);
        assert(!files->done[0]);
        s->connection.zmodem_receive = VAULT_SEND_BATCH;
        if (flags & 1) {
            session_transfer_receipt(s, 99);
        }
        if (flags & 2) {
            session_transfer_receipt(s, 31);
        }
        m->close_after_batch = (flags & 4) != 0;
        s->core.closing = 0;
        session_zmodem_finish(s, (flags & 8) != 0, 99, 123, 0);
        assert(!s->connection.zmodem && !s->connection.zmodem_start);
        assert(s->core.closing == (flags == 15));
        assert(!m->close_after_batch);
        assert(files->count == 2 && files->done[0] == ((flags & 2) != 0));
        assert(files->done[1] == (flags & 1));
        s->core.closing = 0;
        session_zmodem_finish(s, 1, 99, 123, 0);
        assert(!s->core.closing);
    }
    /* A personal transfer cannot consume a vault batch's request to disconnect,
     * even if all files in that batch already have receipts. */
    const TransferMode personal[] = {ZHOST_RECEIVE_PERSONAL, ZHOST_RECEIVE_BINARY,
                                     ZHOST_SEND_BINARY};
    batch_reset(files);
    assert(batch_add(files, 31, BATCH_CAPACITY));
    batch_downloaded(files, 31);
    for (size_t i = 0; i < sizeof(personal) / sizeof(personal[0]); i++) {
        for (int ok = 0; ok <= 1; ok++) {
            trace.text[0] = 0;
            m->close_after_batch = 1;
            s->connection.zmodem_start = s->connection.zmodem = 1;
            s->connection.zmodem_receive = personal[i];
            session_zmodem_finish(s, ok, 31, 0, 5);
            assert(!s->connection.zmodem && !s->connection.zmodem_start);
            assert(!s->core.closing && m->close_after_batch);
            assert(files->count == 1 && files->ids[0] == 31 && files->done[0]);
        }
    }
    m->close_after_batch = 0;
    batch_reset(files);
    s->connection.io.context = NULL;
    s->connection.io.write = NULL;
    s->connection.zmodem_receive = 0;
    s->core.active = 0;
}

static void net_cock_input_test(Session *s, OperationResult *r) {
    memset(s, 0, sizeof(*s));
    memset(r, 0, sizeof(*r));
    const SessionUiAdapter *ui = session_ui_net_cock();
    s->ui_binding.active = ui;
    s->ui_binding.state = calloc(1, ui->state_size);
    assert(s->ui_binding.state);
    s->core.user = 3;
    NetCockUi *u = s->ui_binding.state;
    batch_disconnect_test(s);
    net_cock_line(s, (char[]){"4"});
    assert(u->menu == NC_CHAT_MENU);
    net_cock_line(s, (char[]){"0"});
    assert(u->menu == NC_MAIN_MENU);
    s->core.admin = 1;
    net_cock_line(s, (char[]){"6"});
    assert(u->menu == NC_CHAT_MENU);
    net_cock_line(s, (char[]){"0"});
    net_cock_line(s, (char[]){"3"});
    assert(u->menu == NC_MAIL_MENU);
    net_cock_line(s, (char[]){"2"});
    assert(u->common.screen == MAIL_SCREEN && u->input == NC_MAIL_TO);
    net_cock_line(s, (char[]){"/cancel"});
    assert(u->input == NC_IDLE && u->common.screen == MAIL_SCREEN);
    net_cock_line(s, (char[]){"Q"});
    assert(u->common.screen == MAIN_SCREEN && u->menu == NC_MAIN_MENU);

    u->input = NC_SUBSCRIPTION;
    net_cock_line(s, (char[]){"0"});
    assert(u->input == NC_SUBSCRIPTION);
    net_cock_line(s, (char[]){"Q"});
    assert(u->input == NC_IDLE);
    u->common.screen = OPEN_SCREEN;
    u->selected = 9;
    net_cock_line(s, (char[]){"D"});
    assert(u->input == NC_DELETE);
    net_cock_line(s, (char[]){"Q"});
    assert(u->input == NC_IDLE && u->common.screen == OPEN_SCREEN && u->selected == 9);

    u->continuous = u->scanning = u->restore_mode = u->common.close_after_batch = 1;
    u->back_action = NC_HISTORY_PARENT;
    u->pending_history = 9;
    SessionResultView failed = {.status = SESSION_RESULT_FAILED};
    net_cock_result(s, JOB_NET_HEADER, r, failed);
    assert(!u->continuous && !u->scanning && !u->restore_mode && !u->back_action);
    assert(u->common.close_after_batch && !u->history_count && u->selected == 9);
    net_cock_result(s, JOB_TRANSFER, r, failed);
    assert(!u->common.close_after_batch);
    free(s->ui_binding.state);
}

static void mmm_service_test(Session *s, OperationResult *r) {
    memset(s, 0, sizeof(*s));
    memset(r, 0, sizeof(*r));
    const SessionUiAdapter *ui = session_ui_mmm();
    s->ui_binding.active = ui;
    s->ui_binding.state = calloc(1, ui->state_size);
    assert(s->ui_binding.state);
    MmmUi *m = mmm_state(s);
    assert(!mmm_ui_term_command(s, (char[]){"size"}, (char[]){"19 24"}));
    assert(!mmm_ui_term_command(s, (char[]){"privacy"}, (char[]){"handle invalid"}));
    assert(!mmm_ui_term_command(s, (char[]){"findfield"}, (char[]){"handle"}));
    assert(!s->core.pending && !m->profile_scope);
    OperationPage *page = calloc(1, sizeof(*page));
    assert(page);
    page->kind = OPERATION_PAGE_MAIL;
    page->data.mail.next = 29;
    SessionResultView result = {.status = SESSION_RESULT_OK, .page = page};
    r->mail_action = 'O';
    r->mail_to = 3;
    r->mail_parent = 42;
    r->mail_revision = 7;
    r->mail_attachments.count = 1;
    r->mail_attachments.ids[0] = 13;
    strcpy(r->draft_title, "Title");
    strcpy(r->draft_body, "Text");
    mmm_mail_result(s, r, result);
    assert(m->input == INPUT_EDITOR && m->mail_to == 3 && m->mail_parent == 42);
    assert(m->mail_revision == 7 && !strcmp(m->title, "Title") && !strcmp(m->body, "Text"));
    assert(m->attachments.count == 1 && m->attachments.ids[0] == 13 && !m->service_next);
    r->mail_action = 'S';
    mmm_mail_result(s, r, (SessionResultView){0});
    assert(m->input == INPUT_NONE && !m->mail_revision && !m->attachments.count);
    page->kind = OPERATION_PAGE_FILE_TEXT;
    page->data.file_text.next = 44;
    page->data.file_text.size = sizeof(page->data.file_text.text) + 1;
    m->service_next = 17;
    mmm_file_result(s, r, page, 0);
    assert(m->service_next == 17);
    free(page);
    free(s->ui_binding.state);
}

static int count_output(void *context, const char *text, size_t length) {
    assert(length == strlen(text));
    *(size_t *)context += length;
    return 1;
}

/* The shared service handles the reply and the active UI remembers the target. */
static void service_selection_test(Session *s, OperationResult *r, const SessionUiAdapter *ui) {
    memset(s, 0, sizeof(*s));
    memset(r, 0, sizeof(*r));
    size_t bytes = 0;
    s->connection.io = (SessionIO){.context = &bytes, .write = count_output};
    s->ui_binding.active = ui;
    s->ui_binding.state = calloc(1, ui->state_size);
    assert(s->ui_binding.state);
    s->core.active = 1;
    s->core.user = 3;
    session_dimensions(s, 80, 24);
    MmmUi *m = mmm_state(s);
    m->screen = MAIL_SCREEN;
    m->job = JOB_MAIL;
    r->content = (OperationContent){.kind = 2, .id = 13, .parent = 8};
    SessionResultView view = {.status = SESSION_RESULT_OK, .content = &r->content, .body = "mail"};
    mmm_result(s, r, view, 1, 0);
    const uint32_t *selected = &m->selected_file;
    if (ui == session_ui_vs()) {
        VsUi *vs = s->ui_binding.state;
        assert(vs->mail_reading && vs->current == 13);
    } else {
        NetCockUi *net = s->ui_binding.state;
        assert(net->selected == 13 && net->last_read == 13 && net->parent == 8);
    }
    assert(bytes && m->job == JOB_NONE);

    m->screen = FILER_SCREEN;
    m->job = JOB_FILES;
    r->page.kind = OPERATION_PAGE_FILE_DETAIL;
    r->page.data.file_detail.entry.id = 21;
    view = (SessionResultView){.status = SESSION_RESULT_OK, .page = &r->page};
    mmm_result(s, r, view, 2, 0);
    assert(*selected == 21 && !m->files.count);
    m->job = JOB_FILE_ADD;
    r->page.data.file_detail.entry.id = 34;
    r->page.data.file_detail.entry.size = 89;
    mmm_result(s, r, view, 3, 0);
    assert(*selected == 34 && m->files.count == 1);
    assert(m->files.ids[0] == 34 && m->files.sizes[0] == 89);

    /* A rejected detail or a list must not replace the implicit download target. */
    r->page.data.file_detail.entry.id = 55;
    view.status = SESSION_RESULT_FAILED;
    m->job = JOB_FILE_ADD;
    mmm_result(s, r, view, 4, 0);
    assert(*selected == 34 && m->files.count == 1);
    view.status = SESSION_RESULT_OK;
    m->job = JOB_FILES;
    view.page = NULL;
    mmm_result(s, r, view, 5, 0);
    assert(*selected == 34 && m->files.count == 1);
    memset(&r->page, 0, sizeof(r->page));
    r->page.kind = OPERATION_PAGE_FILES;
    r->page.data.files.next = 89;
    view.page = &r->page;
    m->job = JOB_FILES;
    mmm_result(s, r, view, 6, 0);
    assert(*selected == 34 && m->service_next == 89 && m->files.count == 1);
    s->connection.io = (SessionIO){0};
    free(s->ui_binding.state);
}

static void big_model_preferences_test(Session *s, OperationResult *r) {
    memset(s, 0, sizeof(*s));
    memset(r, 0, sizeof(*r));
    size_t bytes = 0;
    s->connection.io = (SessionIO){.context = &bytes, .write = count_output};
    s->ui_binding.active = session_ui_big_model();
    BigModelUi *ui = calloc(1, sizeof(*ui));
    assert(ui);
    s->ui_binding.state = ui;
    s->core.active = 1;
    s->core.user = 3;
    session_dimensions(s, 80, 24);
    SessionResultView view = {.status = SESSION_RESULT_OK};

    /* Login carries a menu mode even without a terminal settings record. */
    ui->shared.job = JOB_AUTH;
    r->auth = 3;
    r->menu_mode = MEMBER_MENU_EXPERT;
    mmm_result(s, r, view, 1, 0);
    assert(ui->quiet && ui->shared.screen == MAIN_SCREEN && bytes);
    r->auth = 0;
    r->menu_mode = MEMBER_MENU_STANDARD;
    r->pager = 1;
    ui->shared.job = JOB_PREF;
    mmm_result(s, r, view, 2, 0);
    assert(ui->quiet && !ui->shared.pager);
    r->preferences = 1;
    ui->shared.job = JOB_PREF;
    mmm_result(s, r, view, 3, 0);
    assert(!ui->quiet && ui->shared.pager);

    /* The save receipt uses service_number, independently of menu_mode. */
    r->service_number = MEMBER_MENU_EXPERT;
    ui->shared.job = JOB_BIG_MODEL_MENU;
    mmm_result(s, r, view, 4, 0);
    assert(ui->quiet && ui->shared.job == JOB_NONE);
    r->service_number = MEMBER_MENU_STANDARD;
    ui->shared.job = JOB_BIG_MODEL_MENU;
    view.status = SESSION_RESULT_FAILED;
    mmm_result(s, r, view, 5, 0);
    assert(ui->quiet && ui->shared.job == JOB_NONE);
    s->connection.io = (SessionIO){0};
    free(ui);
}

static void big_model_input_test(Session *s) {
    memset(s, 0, sizeof(*s));
    const SessionUiAdapter *ui = session_ui_big_model();
    s->ui_binding.active = ui;
    s->ui_binding.state = calloc(1, ui->state_size);
    assert(s->ui_binding.state);
    s->core.user = 3;
    BigModelUi *u = s->ui_binding.state;
    u->quiet = 1;
    u->shared.screen = NEW_SCREEN;
    u->news_cursor = 17;
    big_model_line(s, (char[]){"  q"});
    assert(u->news_suspended && u->news_cursor == 17 && u->shared.screen == MAIN_SCREEN);

    u->shared.screen = TERM_SCREEN;
    big_model_line(s, (char[]){"5"});
    assert(u->input == BIG_MODEL_TERM_DATE);
    big_model_line(s, (char[]){"0"});
    assert(u->input == BIG_MODEL_TERM_DATE && u->shared.screen == TERM_SCREEN);
    big_model_line(s, (char[]){"reset"});
    assert(u->input == BIG_MODEL_READY && !u->override_date);
    big_model_line(s, (char[]){"0"});
    assert(u->shared.screen == MAIN_SCREEN);
    big_model_line(s, (char[]){"M"});
    assert(u->shared.screen == MAIL_SCREEN);
    big_model_line(s, (char[]){"/"});
    assert(u->shared.screen == MAIN_SCREEN);

    u->shared.screen = TALK_SCREEN;
    big_model_line(s, (char[]){"0"});
    assert(u->shared.screen == BIG_MODEL_EXT_SCREEN);
    u->input = BIG_MODEL_DESTINATION;
    u->recipient_count = 1;
    u->destination.generation = 91;
    big_model_line(s, (char[]){"0"});
    assert(big_model_ready(s) && !u->recipient_count && !u->destination.generation);
    assert(u->shared.screen == BIG_MODEL_EXT_SCREEN);

    /* The displayed choice is not a connection number. Keep the selected
     * generation until the text is sent or cancelled. */
    u->input = BIG_MODEL_DESTINATION;
    u->recipient_count = 2;
    u->recipients[1].connection = 43;
    u->recipients[1].generation = UINT64_C(0x100000007);
    big_model_line(s, (char[]){"2"});
    assert(u->input == BIG_MODEL_TELEGRAM && u->destination.connection == 43);
    assert(u->destination.generation == UINT64_C(0x100000007));
    big_model_line(s, (char[]){"/CANCEL"});
    assert(big_model_ready(s) && !u->recipient_count);
    assert(!u->destination.connection && !u->destination.generation);
    assert(u->shared.screen == BIG_MODEL_EXT_SCREEN);
    big_model_line(s, (char[]){"0"});
    assert(u->shared.screen == MAIN_SCREEN);
    free(s->ui_binding.state);
}

static void wwiv_input_test(Session *s, OperationResult *r) {
    memset(s, 0, sizeof(*s));
    memset(r, 0, sizeof(*r));
    const SessionUiAdapter *ui = session_ui_wwiv();
    s->ui_binding.active = ui;
    s->ui_binding.state = calloc(1, ui->state_size);
    assert(s->ui_binding.state);
    s->core.user = 3;
    WwivUi *u = s->ui_binding.state;
    batch_disconnect_test(s);
    u->quiet = 1;
    wwiv_line(s, (char[]){"S"});
    assert(u->question == WWIV_SEARCH && u->common.screen == INDEX_SCREEN);
    wwiv_line(s, (char[]){"Q"});
    assert(u->question == WWIV_NO_QUESTION && u->common.screen == MAIN_SCREEN);

    u->common.screen = TERM_SCREEN;
    wwiv_line(s, (char[]){"PAGER ON"});
    assert(u->common.pager && u->quiet);
    wwiv_line(s, (char[]){"PAGER OFF extra"});
    assert(u->common.pager);
    wwiv_line(s, (char[]){"PAGER OFF"});
    assert(!u->common.pager && u->quiet);
    u->common.screen = MAIL_SCREEN;
    u->question = WWIV_RECIPIENT;
    wwiv_line(s, (char[]){"/CANCEL"});
    assert(u->question == WWIV_NO_QUESTION && u->common.screen == MAIL_SCREEN);
    u->question = WWIV_DELETE_MAIL;
    wwiv_line(s, (char[]){"Y extra"});
    assert(u->question == WWIV_NO_QUESTION && u->common.screen == MAIL_SCREEN);
    assert(!s->core.pending);

    u->scan = WWIV_SCAN_BOARD;
    u->common.screen = NEW_SCREEN;
    u->scan_selected = u->common.close_after_batch = u->all_pending = 1;
    SessionResultView failed = {.status = SESSION_RESULT_FAILED};
    wwiv_result(s, JOB_TRANSFER, r, failed);
    assert(!u->common.close_after_batch && u->all_pending && u->scan == WWIV_SCAN_BOARD);
    wwiv_result(s, JOB_BOARD, r, failed);
    assert(!u->all_pending && u->scan_selected && u->scan == WWIV_SCAN_BOARD);
    wwiv_result(s, JOB_WWIV_SETTING, r, failed);
    assert(!u->scan_selected && u->scan == WWIV_IDLE && u->common.screen == MAIN_SCREEN);
    free(s->ui_binding.state);
}

static void vs_reading_test(Session *s, OperationResult *r) {
    VsUi *u = s->ui_binding.state;
    u->common.screen = OPEN_SCREEN;
    u->read_related = 1;
    u->selector_root = 31;
    vs_line(s, (char[]){"Q"});
    assert(!u->read_related && !u->selector_root && u->common.screen == OPEN_SCREEN);
    vs_line(s, (char[]){"Q"});
    assert(u->common.screen == BOARD_SCREEN);

    memset(r, 0, sizeof(*r));
    SessionResultView ok = {.status = SESSION_RESULT_OK};
    SessionResultView failed = {.status = SESSION_RESULT_FAILED};
    u->common.screen = NEW_SCREEN;
    u->automatic = u->scan = u->restore_mode = 1;
    vs_result(s, JOB_VS_MARK, r, ok);
    assert(u->next_display && u->scan);
    vs_result(s, JOB_VS_MARK, r, failed);
    assert(!u->next_display && !u->automatic && !u->scan && !u->restore_mode);

    u->posting = 1;
    u->direct.kind = VS_DIRECT_REPLY;
    u->direct.parent = 18;
    u->scan = 1;
    vs_result(s, JOB_PREPARE, r, failed);
    assert(!u->posting && u->direct.kind == VS_DIRECT_INVALID && !u->direct.parent);
    assert(u->scan);
    vs_result(s, JOB_BOARD, r, failed);
    assert(!u->scan);

    u->current = 19;
    u->mail_reading = 1;
    r->mail_action = 'D';
    vs_result(s, JOB_MAIL, r, failed);
    assert(u->current == 19 && u->mail_reading);
    vs_result(s, JOB_MAIL, r, ok);
    assert(!u->current && !u->mail_reading);
}

static void vs_edit_test(Session *s) {
    VsUi *u = s->ui_binding.state;
    MmmUi *m = &u->common;
    m->input = INPUT_BODY;
    strcpy(m->title, "sample");
    strcpy(m->body, "One\r\nTwo\r\n");
    assert(vs_editor(s, (char[]){"/O:2"}));
    assert(u->input == VS_EDITOR_REPLACE && u->edit_line == 2);
    assert(vs_editor(s, (char[]){"/ABT"}));
    assert(u->input == VS_IDLE && !strcmp(m->body, "One\r\n/ABT\r\n"));
    assert(vs_editor(s, (char[]){"/D:1"}));
    assert(m->insert_at == 1 && !strcmp(m->body, "/ABT\r\n"));
    assert(vs_editor(s, (char[]){"/I:2"}));
    assert(m->insert_at == 2 && m->input == INPUT_BODY);
}

static void assert_telegrams_empty(const VsUi *u) {
    const unsigned char *bytes = (const unsigned char *)u->telegrams.events;
    assert(!u->telegrams.count);
    for (size_t i = 0; i < sizeof(u->telegrams.events); i++) {
        assert(!bytes[i]);
    }
}

static void vs_telegram_replay(Session *s, VsUi *u) {
    ResultTrace expected = {0}, trace = {0};
    s->connection.io = (SessionIO){.context = &expected, .write = write_text};
    mmm_prompt(s);
    assert(expected.text[0]);
    s->connection.io.context = &trace;
    ChatEvent event = {.kind = 'I', .connection = 17, .login = "peer", .text = "wire-one"};
    s->core.pending = 1;
    assert(mmm_chat_event(s, &event));
    strcpy(event.text, "wire-two");
    assert(mmm_chat_event(s, &event));
    vs_tick(s);
    assert(!trace.text[0]);
    s->core.pending = 0;
    vs_tick(s);
    assert_telegrams_empty(u);
    const char *first = strstr(trace.text, "wire-one");
    const char *second = strstr(trace.text, "wire-two");
    const char *last = strstr(trace.text, expected.text);
    assert(first && second && last && first < second && second < last);
    assert(!strcmp(last, expected.text));
    size_t written = strlen(trace.text);
    vs_tick(s);
    assert(strlen(trace.text) == written);
    s->connection.io = (SessionIO){0};
}

static void vs_telegram_test(Session *s, VsUi *u) {
    ResultTrace trace = {0};
    s->connection.io.context = &trace;
    s->connection.io.write = write_text;
    ChatEvent event = {.kind = 'I', .connection = 17, .text = "first"};
    int *blocked[] = {&s->connection.door, &s->connection.zmodem_start, &s->connection.zmodem,
                      &s->connection.binary, &u->posting};
    ChatEvent call = {.kind = 'C', .connection = 17};
    for (size_t i = 0; i < sizeof(blocked) / sizeof(blocked[0]); ++i) {
        *blocked[i] = 1;
        assert(!mmm_chat_event(s, &call));
        assert(mmm_chat_event(s, &event));
        vs_tick(s);
        assert(u->telegrams.count == 1 && !strcmp(u->telegrams.events[0].text, "first"));
        *blocked[i] = 0;
        s->core.user_epoch++;
        vs_tick(s);
        assert_telegrams_empty(u);
        assert(!trace.text[0]);
        s->core.user_epoch--;
    }

    u->scan = 1;
    for (unsigned i = 0; i < 4; i++) {
        event.connection = 17 + i;
        assert(mmm_chat_event(s, &event));
    }
    assert(!mmm_chat_event(s, &event));
    vs_tick(s);
    assert(u->telegrams.count == 4 && u->telegrams.events[0].connection == 17);
    u->scan = 0;
    u->common.input = INPUT_LOGIN;
    vs_tick(s);
    assert(u->telegrams.count == 4 && u->telegrams.events[3].connection == 20);
    u->common.input = INPUT_NONE;
    s->core.user_epoch++;
    vs_tick(s);
    assert_telegrams_empty(u);
    assert(!trace.text[0]);

    assert(vs_defer_telegram(s, &event));
    assert(vs_defer_telegram(s, &event));
    s->core.user++;
    strcpy(event.text, "next");
    assert(vs_defer_telegram(s, &event));
    assert(u->telegrams.count == 1 && !strcmp(u->telegrams.events[0].text, "next"));
    assert(!u->telegrams.events[1].text[0]);
    s->core.user--;
    vs_tick(s);
    assert_telegrams_empty(u);
    assert(!trace.text[0]);
    s->core.user_epoch--;
    s->connection.io.context = NULL;
    s->connection.io.write = NULL;
}

static void vs_route_test(Session *s, OperationResult *r) {
    memset(s, 0, sizeof(*s));
    const SessionUiAdapter *ui = session_ui_vs();
    s->ui_binding.active = ui;
    s->ui_binding.state = calloc(1, ui->state_size);
    assert(s->ui_binding.state);
    s->core.active = 1;
    s->core.user = 3;
    VsUi *u = s->ui_binding.state;
    u->common.screen = BOARD_SCREEN;
    vs_telegram_test(s, u);
    vs_telegram_replay(s, u);
    u->input = VS_DIRECT_MENU;
    vs_line(s, (char[]){"r"});
    assert(u->input == VS_POST_BOARD && u->direct.kind == VS_DIRECT_REPLY);
    vs_line(s, (char[]){"Mixed Case"});
    assert(u->input == VS_POST_PARENT && !strcmp(u->direct.board, "Mixed Case"));
    vs_line(s, (char[]){"q"});
    assert(u->input == VS_DIRECT_MENU && !u->direct.board[0] && !u->direct.parent);
    vs_line(s, (char[]){"W"});
    assert(u->input == VS_POST_BOARD && u->direct.kind == VS_DIRECT_BASE);
    vs_line(s, (char[]){"Q"});
    assert(u->input == VS_DIRECT_MENU && u->direct.kind == VS_DIRECT_INVALID);
    vs_line(s, (char[]){"Q"});
    assert(u->input == VS_IDLE && u->common.screen == BOARD_SCREEN);
    vs_line(s, (char[]){"R"});
    assert(u->input == VS_READ_START);
    vs_line(s, (char[]){"Q"});
    assert(u->input == VS_IDLE && u->common.screen == BOARD_SCREEN);
    u->input = VS_MODE_NEWS;
    vs_line(s, (char[]){"q"});
    assert(u->input == VS_MODE_MENU);
    vs_line(s, (char[]){"q"});
    assert(u->input == VS_IDLE);
    u->input = VS_WITHDRAW_CONFIRM;
    u->current = 33;
    vs_line(s, (char[]){"R"});
    assert(u->input == VS_IDLE && u->current == 33);
    vs_reading_test(s, r);
    vs_edit_test(s);
    free(s->ui_binding.state);
}

static void erika_input_test(Session *s) {
    memset(s, 0, sizeof(*s));
    const SessionUiAdapter *ui = session_ui_erika_k();
    s->ui_binding.active = ui;
    s->ui_binding.state = calloc(1, ui->state_size);
    assert(s->ui_binding.state);
    s->core.active = 1;
    s->core.id = 12;
    s->core.user = 3;
    ErikaUi *u = erika_state(s);
    u->shared.screen = MAIN_SCREEN;
    u->prompt = ERIKA_CALL_SCREEN;
    u->connections.count = 2;
    u->connections.rows[1].connection = 9;
    u->connections.rows[1].accepts_telegram = 1;
    u->connections.rows[1].generation = UINT64_C(0x100000002);

    /* Invalid settings must leave CALL ready for the next line, with no submitted job. */
    ResultTrace trace = {0};
    s->connection.io = (SessionIO){.context = &trace, .write = write_text};
    erika_line(s, (char[]){"S ON extra"});
    assert(*trace.text && u->prompt == ERIKA_CALL_SCREEN && !s->core.pending);
    trace.text[0] = 0;
    erika_line(s, (char[]){"S other"});
    assert(*trace.text && u->prompt == ERIKA_CALL_SCREEN && !s->core.pending);

    /* CALL takes precedence over the main menu's disconnect key. */
    erika_line(s, (char[]){"9"});
    assert(u->prompt == ERIKA_TELEGRAM && u->destination.connection == 9);
    assert(u->destination.generation == UINT64_C(0x100000002));
    erika_line(s, (char[]){""});
    assert(u->prompt == ERIKA_CALL_SCREEN && !u->destination.connection &&
           !u->destination.generation);
    erika_line(s, (char[]){"#009"});
    assert(u->prompt == ERIKA_TELEGRAM && u->destination.connection == 9);
    erika_line(s, (char[]){""});
    u->prompt = ERIKA_CHAT_PICK;
    erika_line(s, (char[]){""});
    assert(u->prompt == ERIKA_CALL_SCREEN);

    /* Never reinterpret a cancelled confirmation as a fresh service command. */
    const ErikaPrompt prompts[] = {ERIKA_DELETE_ARTICLE, ERIKA_DELETE_MAIL, ERIKA_DELETE_FILE};
    for (size_t i = 0; i < sizeof(prompts) / sizeof(prompts[0]); i++) {
        u->target = 24;
        u->prompt = prompts[i];
        erika_line(s, (char[]){"Y extra"});
        assert(u->prompt == ERIKA_IDLE && !u->target && !s->core.pending);
        u->target = 24;
        u->prompt = prompts[i];
        erika_line(s, (char[]){"PASS"});
        assert(u->prompt == ERIKA_IDLE && !u->target);
    }
    erika_line(s, (char[]){"pass"});
    assert(u->prompt == ERIKA_PASS_OLD);
    s->connection.io = (SessionIO){0};
    free(s->ui_binding.state);
}

/* The editor accepts a valid text block only after a text transfer. */
static void personal_editor_import(Session *s, const SessionUiAdapter *ui) {
    MmmUi *m = mmm_state(s);
    size_t size = 0;
    m->input = INPUT_EDITOR;
    strcpy(m->body, "draft\r\n");
    s->connection.zmodem_receive = ZHOST_RECEIVE_BINARY;
    assert(ui->personal_receive(s, "more\r\n", 6));
    mmm_editor_line(s, (char[]){"g"});
    assert(!strcmp(m->body, "draft\r\n") && !m->undo);
    assert(ui->personal_source(s, &size) == m->pfile && size == 6);
    s->connection.zmodem_receive = ZHOST_RECEIVE_PERSONAL;
    assert(ui->personal_receive(s, "more\n", 5));
    mmm_editor_line(s, (char[]){"g"});
    assert(!strcmp(m->body, "draft\r\n") && !m->undo);
    assert(ui->personal_receive(s, "more\r\n", 6));
    mmm_editor_line(s, (char[]){"g"});
    assert(!strcmp(m->body, "draft\r\nmore\r\n") && m->undo);
    assert(!strcmp(m->undo_body, "draft\r\n") && !strcmp(m->pfile, "more\r\n"));
    mmm_editor_line(s, (char[]){"q"});
    assert(m->input == INPUT_NONE && !m->undo && !*m->body);
}

/* Omission means append. An explicit zero or malformed number never does. */
static void editor_insert_positions(Session *s) {
    MmmUi *m = mmm_state(s);
    static const struct {
        const char *line;
        uint32_t position;
    } cases[] = {{"i", 3},  {"i  \t", 3}, {"i1", 1},  {"i 02", 2},        {"i 3", 3},
                 {"i0", 0}, {"i4", 0},    {"i2x", 0}, {"i 4294967296", 0}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char line[24];
        strcpy(line, cases[i].line);
        m->input = INPUT_EDITOR;
        strcpy(m->body, "first\r\nsecond\r\n");
        mmm_editor_line(s, line);
        if (cases[i].position) {
            assert(m->input == INPUT_BODY && m->insert_at == cases[i].position);
        } else {
            assert(m->input == INPUT_EDITOR);
        }
        assert(!strcmp(m->body, "first\r\nsecond\r\n"));
    }
}

static void personal_file_test(Session *s, const SessionUiAdapter *ui) {
    memset(s, 0, sizeof(*s));
    s->ui_binding.active = ui;
    s->ui_binding.state = calloc(1, ui->state_size);
    assert(s->ui_binding.state);
    s->connection.io.write = accept_output;
    s->core.active = 1;
    MmmUi *m = mmm_state(s);
    char full[MMM_PFILE_MAX + 1];
    memset(full, 't', sizeof(full));
    size_t size = 12;
    const char binary[] = {'a', 0, 'b'};
    s->connection.zmodem_receive = ZHOST_RECEIVE_BINARY;
    assert(ui->personal_receive(s, binary, sizeof(binary)));
    assert(ui->personal_source(s, &size) == m->pfile && size == sizeof(binary));
    mmm_pfile_append(s, "more", 4);
    s->connection.zmodem_receive = ZHOST_RECEIVE_PERSONAL;
    assert(!ui->personal_receive(s, binary, sizeof(binary)));
    assert(!ui->personal_receive(s, full, sizeof(full)));
    assert(!ui->personal_receive(s, NULL, 0));
    assert(ui->personal_source(s, &size) == m->pfile && size == sizeof(binary));
    assert(!memcmp(m->pfile, binary, sizeof(binary)));
    assert(ui->personal_receive(s, "text", 4));
    assert(!ui->personal_source(s, &size));
    mmm_pfile_append(s, " more", 5);
    assert(!strcmp(m->pfile, "text more"));
    assert(ui->personal_receive(s, full, MMM_PFILE_MAX - 1));
    mmm_pfile_append(s, "yz", 2);
    assert(strlen(m->pfile) == MMM_PFILE_MAX - 1);
    mmm_pfile_append(s, "t", 1);
    assert(!memcmp(m->pfile, full, MMM_PFILE_MAX) && !m->pfile[MMM_PFILE_MAX]);
    s->connection.zmodem_receive = ZHOST_RECEIVE_BINARY;
    assert(ui->personal_receive(s, full, MMM_PFILE_MAX));
    assert(ui->personal_source(s, &size) == m->pfile && size == MMM_PFILE_MAX);
    assert(ui->personal_receive(s, "", 0));
    assert(ui->personal_source(s, &size) == m->pfile && !size);
    assert(!m->pfile[0] && !m->pfile[MMM_PFILE_MAX - 1]);
    if (ui == session_ui_mmm() || ui == session_ui_mash()) {
        m->screen = MAIN_SCREEN;
        s->core.user = 3;
        ui->line(s, (char[]){"pfile -e"}, 8);
        assert(!m->pfile_editing);
        ui->line(s, (char[]){"pfile -d"}, 8);
        assert(ui->personal_source(s, &size) == m->pfile && !size);
        ui->line(s, (char[]){"pfile -d confirm"}, 16);
        assert(!ui->personal_source(s, &size));
        s->connection.zmodem_receive = ZHOST_RECEIVE_PERSONAL;
        assert(ui->personal_receive(s, "keep", 4));
        const char *commands[] = {"pfile",
                                  "pfile -t",
                                  "pfile -d",
                                  "pfile -d CONFIRM",
                                  "pfile -d confirm extra",
                                  "pfile -dconfirm",
                                  "pfile -e extra"};
        for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
            char line[48];
            strcpy(line, commands[i]);
            ui->line(s, line, strlen(line));
            assert(!m->pfile_editing && !strcmp(m->pfile, "keep"));
        }
        ui->line(s, (char[]){"pfile -e"}, 8);
        assert(m->pfile_editing && !strcmp(m->body, "keep"));
        mmm_editor_line(s, (char[]){"q"});
        assert(!m->pfile_editing && !strcmp(m->pfile, "keep"));
        ui->line(s, (char[]){"pfile -d confirm"}, 16);
        assert(!*m->pfile);
        personal_editor_import(s, ui);
        editor_insert_positions(s);
    }
    free(s->ui_binding.state);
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
    mail_preference_result(s, r);
    s->ui_binding.state = state;
    s->ui_binding.active = &observer;
    s->connection.io.context = &trace;
    s->connection.io.write = write_text;
    s->core.active = 1;
    s->core.user = 3;
    early_results(s, r);
    connections(s, r);
    free(state);
    mmm_results_test(s, r, session_ui_mmm());
    mmm_results_test(s, r, session_ui_mash());
    composition_line_test(s, session_ui_mmm());
    composition_line_test(s, session_ui_mash());
    composition_line_test(s, session_ui_ktbbs());
    sysop_composition_test(s, session_ui_wwiv());
    sysop_composition_test(s, session_ui_erika_k());
    draft_restore_test(s, r, session_ui_mmm(), JOB_NOTE_DRAFT);
    draft_restore_test(s, r, session_ui_mash(), JOB_NOTE_DRAFT);
    draft_restore_test(s, r, session_ui_net_cock(), JOB_NET_DRAFT);
    busy_note_requests(s, session_ui_mmm());
    busy_note_requests(s, session_ui_mash());
    mmm_input_test(s, session_ui_mmm());
    mmm_input_test(s, session_ui_mash());
    ktbbs_route_test(s);
    wani_route_test(s);
    net_cock_input_test(s, r);
    mmm_service_test(s, r);
    service_selection_test(s, r, session_ui_net_cock());
    service_selection_test(s, r, session_ui_vs());
    big_model_preferences_test(s, r);
    big_model_input_test(s);
    wwiv_input_test(s, r);
    vs_route_test(s, r);
    erika_input_test(s);
    personal_file_test(s, session_ui_mmm());
    personal_file_test(s, session_ui_mash());
    personal_file_test(s, session_ui_wani_bbs());
    chat_delivery_test(s, r, session_ui_rtbbs());
    chat_delivery_test(s, r, session_ui_mmm());
    chat_delivery_test(s, r, session_ui_mash());
    free(r);
    free(s);
}
