/* Exercise presentation and the return path to the worker without opening a DB. */
#include "session_internal.h"
#include "session_display.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static SessionUiSnapshot ui;
static SessionOperationStatus submission;
static unsigned fail_row, row_count;
static char trace[1024];

static void record(const char *text) {
    assert(strlen(trace) + strlen(text) < sizeof(trace));
    strcat(trace, text);
}

SessionUiSnapshot session_ui_snapshot(const Session *s) {
    (void)s;
    return ui;
}

void session_impl_prompt(Session *s) {
    (void)s;
    record(">");
}

void session_impl_emit(Session *s, const char *text) {
    (void)s;
    record("emit:");
    record(text);
}

void session_impl_queue_text(Session *s, const char *text) {
    (void)s;
    record("queue:");
    record(text);
}

void session_display_unavailable(Session *s) {
    (void)s;
    record("missing");
}

int session_display_emit_menu(Session *s, DisplayScreen screen, const DisplayMenuView *menu) {
    (void)s;
    assert(screen == DISPLAY_TOPIC_ENTRY && menu && menu->row);
    row_count++;
    assert(menu->row->id == 40 + row_count);
    assert(!strcmp(menu->row->author, "alice") && !strcmp(menu->row->description, "text"));
    record("row ");
    return row_count != fail_row;
}

void session_display_menu_or_notice(Session *s, DisplayScreen screen, const DisplayMenuView *menu) {
    (void)s;
    if (screen == DISPLAY_GUIDE_UI_STORAGE) {
        assert(!menu);
        record("busy");
    } else if (screen == DISPLAY_GUIDE_TOPIC_DENIED) {
        assert(!menu);
        record("denied");
    } else {
        assert(menu && menu->list.next == 42);
        assert(screen == DISPLAY_TOPIC_NEXT_ALL || screen == DISPLAY_TOPIC_NEXT);
        record(screen == DISPLAY_TOPIC_NEXT_ALL ? "all " : "next ");
    }
}

SessionOperationStatus session_submit(Session *s, OperationRequest *q) {
    assert(s->core.active && !s->core.closing);
    assert(q->op == BOARD_CONFERENCE && q->conference.action == TOPIC_SEEN);
    assert(q->conference.cursor == 42 && !q->conference.room);
    record("seen ");
    return submission;
}

/* Command parsing must not be entered while handling a completed request. */
int session_impl_number_arg(const char *p, uint32_t *number, const char **rest) {
    (void)p;
    (void)number;
    (void)rest;
    abort();
}

void session_impl_submit(Session *s, BoardRequest *q) {
    (void)s;
    (void)q;
    abort();
}

const char *message_text(Language language, MessageId id) {
    (void)language;
    assert(id == MSG_ERR_SETTINGS_STORAGE);
    return "retry";
}

static void expect(Session *s, OperationResult *r, const char *expected) {
    trace[0] = 0;
    row_count = 0;
    assert(session_impl_conference_result(s, r));
    assert(!strcmp(trace, expected));
}

static void topic_pages(Session *s, OperationResult *r) {
    ConferenceReply *page = &r->page.data.conference;
    *page = (ConferenceReply){.action = TOPIC_UNREAD, .count = 2, .position = 42, .next = 42};
    for (unsigned i = 0; i < 2; i++) {
        page->rows.lines[i] = (ConferenceLine){.id = 41 + i, .name = "alice", .text = "text"};
    }
    ui.menu = 1;
    fail_row = 2;
    expect(s, r, "row row missing>");
    fail_row = 0;
    submission = SESSION_OPERATION_BUSY;
    expect(s, r, "row row next seen busy>");
    submission = SESSION_OPERATION_ACCEPTED;
    expect(s, r, "row row next seen ");
    s->core.closing = 1;
    expect(s, r, "row row next >");
    s->core.closing = 0;
    page->action = TOPIC_HISTORY;
    expect(s, r, "row row all >");
    page->status = CONFERENCE_DENIED;
    expect(s, r, "denied>");
    page->status = CONFERENCE_OK;
    const char *history =
        "queue:#41 alice | text\r\nqueue:#42 alice | text\r\nqueue:TOPIC ALL 42\r\n>";
    ui.menu = 0;
    expect(s, r, history);
    ui.menu = 1;
    strcpy(s->connection.connector_token, "test");
    expect(s, r, history);
    *s->connection.connector_token = 0;
    expect(s, r, "row row all >");
    s->connection.legacy_connector = 1;
    expect(s, r, history);
    page->action = TOPIC_UNREAD;
    page->next = 0;
    submission = SESSION_OPERATION_BUSY;
    expect(s, r, "queue:#41 alice | text\r\nqueue:#42 alice | text\r\nseen queue:retryqueue:\r\n>");
    page->count = 0;
    expect(s, r, ">");
    page->action = TOPIC_SEEN;
    expect(s, r, ">");
    s->connection.legacy_connector = 0;
}

static void conference_wire(Session *s, OperationResult *r) {
    ConferenceReply *page = &r->page.data.conference;
    *page = (ConferenceReply){.action = CONFERENCE_LIST, .count = 1, .next = 9};
    page->rows.rooms[0] = (ConferenceRoom){.id = 9, .title = "room"};
    expect(s, r, "emit:ROOM 9 room\r\nemit:CONFERENCE END NEXT 9 THROUGH 0\r\n>");
    page->action = CONFERENCE_HISTORY;
    page->rows.lines[0] = (ConferenceLine){
        .id = 7, .room = 9, .user = 1, .time = 4294967296ULL, .name = "alice", .text = "text"};
    page->position = 7;
    page->next = 0;
    expect(s, r,
           "emit:LINE 7 9 1 4294967296 alice | text\r\nemit:CONFERENCE END NEXT 0 THROUGH 7\r\n>");
    page->room = 9;
    page->action = CONFERENCE_SEEN;
    expect(s, r, "emit:CONFERENCE POSITION 9 7\r\n>");
    page->action = CONFERENCE_POST;
    expect(s, r, "emit:CONFERENCE SAVED 7\r\n>");
    page->status = CONFERENCE_DENIED;
    expect(s, r, "emit:ERR conference access denied\r\n>");
}

int main(void) {
    static Session s;
    static OperationResult r;
    s.core.active = 1;
    assert(!session_impl_conference_result(&s, &r));
    r.page.kind = OPERATION_PAGE_CONFERENCE;
    topic_pages(&s, &r);
    conference_wire(&s, &r);
    puts("PASS: TOPIC page failure, seen handoff and conference wire framing");
    return 0;
}
