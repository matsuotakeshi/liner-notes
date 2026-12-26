/* Exercise presentation and the return path to the worker without opening a DB. */
#include "session_internal.h"
#include "session_display.h"
#include "decimal_input.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static SessionUiSnapshot ui;
static SessionOperationStatus submission;
static unsigned fail_row, row_count;
static char trace[1024];
static ConferenceRequest *capture;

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
    if (capture) {
        assert(!menu &&
               (screen == DISPLAY_TOPIC_ACTIONS || screen == DISPLAY_GUIDE_TOPIC_UNAVAILABLE));
        record(screen == DISPLAY_TOPIC_ACTIONS ? "syntax" : "unavailable");
    } else if (screen == DISPLAY_GUIDE_UI_STORAGE) {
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
    if (capture) {
        assert(q->op == BOARD_CONFERENCE);
        *capture = q->conference;
        record("topic ");
        return submission;
    }
    assert(q->op == BOARD_CONFERENCE && q->conference.action == TOPIC_SEEN);
    assert(q->conference.cursor == 42 && !q->conference.room);
    record("seen ");
    return submission;
}

/* Command parsing must not be entered while handling a completed request. */
int session_impl_number_arg(const char *p, uint32_t *number, const char **rest) {
    if (!capture) {
        abort();
    }
    return decimal_content_prefix(p, number, rest);
}

void session_impl_submit(Session *s, BoardRequest *q) {
    assert(s->core.active && q->op == BOARD_CONFERENCE);
    if (!capture) {
        abort();
    }
    *capture = q->conference;
    record("line ");
}

const char *message_text(Language language, MessageId id) {
    (void)language;
    if (capture) {
        assert(id == MSG_ERR_CONFERENCE_UNAVAILABLE);
        return "unavailable";
    }
    assert(id == MSG_ERR_SETTINGS_STORAGE);
    return "retry";
}

static ConferenceRequest command(Session *s, const char *input, int handled, const char *expected) {
    char line[CONFERENCE_TEXT + 64];
    assert(strlen(input) < sizeof(line));
    strcpy(line, input);
    ConferenceRequest q = {0};
    capture = &q;
    trace[0] = 0;
    int result = session_topic_command(s, line) || session_impl_conference_command(s, line);
    capture = NULL;
    assert(result == handled && !strcmp(line, input) && !strcmp(trace, expected));
    return q;
}

static void commands(Session *s) {
    ui.menu = 1;
    submission = SESSION_OPERATION_ACCEPTED;
    command(s, "TOPICS", 0, "");
    command(s, " TOPIC", 0, "");
    command(s, "Topi", 0, "");
    command(s, "TOPIC aLL\t9", 1, "syntax");
    command(s, "TOPIC -wX text", 1, "syntax");
    command(s, "TOPIC -d\t7", 1, "syntax");
    command(s, "TOPIC\tALL", 0, "");
    command(s, "lineconf ROOMS", 0, "");
    ConferenceRequest q = command(s, "tOpIc   0", 1, "topic ");
    assert(q.action == TOPIC_UNREAD && !q.cursor && !q.room);
    q = command(s, "TOPIC 123", 1, "topic ");
    assert(q.action == TOPIC_UNREAD && q.cursor == 123);
    q = command(s, "TOPIC  aLL   18", 1, "topic ");
    assert(q.action == TOPIC_HISTORY && q.cursor == 18);
    q = command(s, "topic -d 7", 1, "topic ");
    assert(q.action == TOPIC_DELETE && q.cursor == 7);
    q = command(s, "topic -w   MiXeD  text ", 1, "topic ");
    assert(q.action == TOPIC_POST && !strcmp(q.text, "MiXeD  text "));
    q = command(s, "LINECONF POST 3   MiXeD  text ", 1, "line ");
    assert(q.action == CONFERENCE_POST && q.room == 3 && !strcmp(q.text, "MiXeD  text "));
    command(s, "TOPIC ALL 4 extra", 1, "syntax");
    command(s, "TOPIC -D 0", 1, "syntax");
    command(s, "TOPIC -W   ", 1, "syntax");
    command(s, "TOPIC 4294967296", 1, "syntax");
    char post[CONFERENCE_TEXT + 11] = "TOPIC -W ";
    memset(post + 9, 'a', CONFERENCE_TEXT + 1);
    command(s, post, 1, "syntax");
    post[9 + CONFERENCE_TEXT] = 0;
    q = command(s, post, 1, "topic ");
    assert(q.action == TOPIC_POST && !strcmp(q.text, post + 9));
    submission = SESSION_OPERATION_BUSY;
    command(s, "TOPIC 0", 1, "topic unavailable");
    command(s, "TOPIC ALL", 1, "topic unavailable");
    s->connection.legacy_connector = 1;
    command(s, "TOPIC", 1, "topic queue:unavailablequeue:\r\n");
    command(s, "TOPIC ?", 1, "queue:TOPIC [cursor | ALL [cursor] | -W text | -D id]\r\n");
    s->connection.legacy_connector = 0;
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
    commands(&s);
    topic_pages(&s, &r);
    conference_wire(&s, &r);
    puts("PASS: TOPIC page failure, seen handoff and conference wire framing");
    return 0;
}
