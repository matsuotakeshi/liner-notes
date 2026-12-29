#include "session_mmm_internal.h"
#include "mmm_input.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void mmm_conference_menu(Session *s) {
    const DisplayMenuView view = {.conference_room = mmm_view(s)->conference_room};
    session_display_menu_or_notice(s, DISPLAY_TALK_MENU, &view);
}

/* TOPIC rejects invalid input before request allocation. TALK has a different
 * length diagnostic and allocation order, so it keeps its own submission path. */
void mmm_topic_request(Session *s, MmmJob job, ConferenceAction action, uint32_t cursor,
                       const char *text) {
    if (text && !mmm_ui_text_valid(text, CONFERENCE_TEXT)) {
        mmm_bad_service_command(s);
        return;
    }
    OperationRequest *q = mmm_request(s, BOARD_CONFERENCE);
    if (!q) {
        return;
    }
    q->conference.action = action;
    q->conference.cursor = cursor;
    if (text) {
        strcpy(q->conference.text, text);
    }
    mmm_submit(s, q, job);
}

/* NET-COCK and VS supply a normalized key and an untouched argument.
 * Return whether the syntax was handled, even if submission was refused. */
int mmm_topic_command(Session *s, MmmJob job, const MmmTopicCursor *cursor, const char *key,
                      const char *argument) {
    uint32_t id;
    if (!*key) {
        mmm_topic_request(s, job, TOPIC_UNREAD, 0, NULL);
    } else if (!strcmp(key, "ALL")) {
        mmm_topic_request(s, job, TOPIC_HISTORY, 0, NULL);
    } else if (!strcmp(key, "MORE") && cursor->next) {
        mmm_topic_request(s, job, cursor->action, cursor->next, NULL);
    } else if (!strcmp(key, "-W") && *argument) {
        mmm_topic_request(s, job, TOPIC_POST, 0, argument);
    } else if (!strcmp(key, "-D") && mmm_number(argument, &id)) {
        mmm_topic_request(s, job, TOPIC_DELETE, id, NULL);
    } else {
        return 0;
    }
    return 1;
}

int mmm_topic_begin_page(Session *s, MmmTopicCursor *cursor, const ConferenceReply *reply,
                         DisplayScreen posted, DisplayScreen deleted) {
    switch (reply->action) {
    case TOPIC_POST:
        session_display_menu_or_notice(s, posted, NULL);
        return 0;
    case TOPIC_DELETE:
        session_display_menu_or_notice(s, deleted, NULL);
        return 0;
    case TOPIC_SEEN:
        return 0;
    default:
        cursor->action = reply->action;
        cursor->next = reply->next;
        return 1;
    }
}

/* Save MORE before rendering, but decide on a read receipt only afterwards.
 * WANI-BBS has a different latest-entry mode and position rule. */
void mmm_topic_result(Session *s, MmmJob job, MmmTopicCursor *cursor, const OperationPage *page,
                      const MmmTopicDisplay *display) {
    if (!page || page->kind != OPERATION_PAGE_CONFERENCE) {
        return;
    }
    const ConferenceReply *reply = &page->data.conference;
    if (!mmm_topic_begin_page(s, cursor, reply, display->posted, display->deleted)) {
        return;
    }
    if (!session_display_topic_rows(s, reply, display->row, display->policy)) {
        return;
    }
    if (!reply->count && display->empty != DISPLAY_SCREEN_COUNT) {
        session_display_menu_or_notice(s, display->empty, NULL);
    }
    if (session_topic_can_mark(s, reply)) {
        mmm_topic_request(s, job, TOPIC_SEEN, reply->position, NULL);
    }
}

static int submit(Session *s, ConferenceAction action, uint32_t room, uint32_t cursor,
                  const char *text) {
    OperationRequest *q = mmm_request(s, BOARD_CONFERENCE);
    if (!q) {
        return 0;
    }
    q->conference.action = action;
    q->conference.room = room;
    q->conference.cursor = cursor;
    if (text) {
        size_t size = strlen(text);
        if (size > CONFERENCE_TEXT) {
            session_display_menu_or_notice(s, DISPLAY_CONFERENCE_INPUT_LIMIT, NULL);
            /* mmm_submit owns the request only once submitted. */
            free(q);
            return 0;
        }
        memcpy(q->conference.text, text, size + 1);
    }
    return mmm_submit(s, q, JOB_CONFERENCE);
}

static void read_page(Session *s, ConferenceAction action, uint32_t scope, int automatic) {
    MmmUi *m = mmm_state(s);
    m->conference_mark = m->conference_next = 0;
    m->conference_action = action;
    m->conference_scope = scope;
    int accepted = submit(s, action, scope, 0, NULL);
    m->conference_automatic = automatic && accepted;
}

void mmm_conference_enter(Session *s, const char *arg) {
    if (*arg && strcmp(arg, "-n") && strcmp(arg, "-c")) {
        mmm_bad_service_command(s);
        return;
    }
    MmmUi *m = mmm_state(s);
    m->screen = TALK_SCREEN;
    m->conference_room = 0;
    if (!strcmp(arg, "-n")) {
        read_page(s, CONFERENCE_UNREAD, 0, 1);
    } else {
        mmm_conference_menu(s);
        if (!*arg) {
            read_page(s, CONFERENCE_LIST, 0, 0);
        }
    }
}

static void leave_room(Session *s, int exit) {
    MmmUi *m = mmm_state(s);
    m->conference_room = m->conference_mark = m->conference_next = 0;
    m->conference_automatic = 0;
    m->screen = exit ? MAIN_SCREEN : TALK_SCREEN;
    mmm_menu(s, 1);
}

/* Room selection accepts a bare number or a single numbered command. */
static int room_selection(const char *verb, const char *arg, uint32_t *room) {
    if (!*arg) {
        return mmm_number(verb, room);
    }
    return (!strcmp(verb, "e") || !strcmp(verb, "enter") || !strcmp(verb, "look")) &&
           mmm_number(arg, room);
}

/* These commands never take arguments. A recognized command consumes the
 * input even if submitting its request fails. */
static int browse_conference(Session *s, const char *verb) {
    const MmmUi *m = mmm_view(s);
    if (!*verb || !strcmp(verb, "?")) {
        mmm_conference_menu(s);
    } else if (!strcmp(verb, "r") || !strcmp(verb, "report") || !strcmp(verb, "ra") ||
               !strcmp(verb, "scan")) {
        read_page(s, m->conference_room ? CONFERENCE_HISTORY : CONFERENCE_LIST, m->conference_room,
                  0);
    } else if (!strcmp(verb, "n") || !strcmp(verb, "new")) {
        read_page(s, CONFERENCE_UNREAD, m->conference_room, 1);
    } else if (!strcmp(verb, "more") && m->conference_next) {
        submit(s, m->conference_action, m->conference_scope, m->conference_next, NULL);
    } else if (!strcmp(verb, "a") && m->conference_mark) {
        submit(s, CONFERENCE_SEEN, m->conference_scope, m->conference_mark, NULL);
    } else if (!strcmp(verb, "position") && m->conference_room) {
        submit(s, CONFERENCE_POSITION, m->conference_room, 0, NULL);
    } else {
        return 0;
    }
    return 1;
}

int mmm_conference_line(Session *s, char *line) {
    MmmUi *m = mmm_state(s);
    if (m->conference_room && *line && *line != '/' && *line != '\\') {
        if (m->conference_automatic) {
            session_display_menu_or_notice(s, DISPLAY_CONFERENCE_SCAN_WAIT, NULL);
        } else {
            submit(s, CONFERENCE_POST, m->conference_room, 0, line);
        }
        return 1;
    }
    if (*line == '/' || *line == '\\') {
        line++;
    }
    const char *arg = mmm_split_verb(line);
    uint32_t room;
    /* Leaving remains possible while the unread scan is running. */
    if (!*arg && (!strcmp(line, "q") || !strcmp(line, "quit") || !strcmp(line, "."))) {
        leave_room(s, 1);
    } else if (!*arg && m->conference_room && (!strcmp(line, "l") || !strcmp(line, "leave"))) {
        leave_room(s, 0);
    } else if (m->conference_automatic) {
        session_display_menu_or_notice(s, DISPLAY_CONFERENCE_SCAN_RUNNING, NULL);
    } else if (!*arg && browse_conference(s, line)) {
        return 1;
    } else if (!m->conference_room && room_selection(line, arg, &room)) {
        m->conference_room = room;
        read_page(s, CONFERENCE_HISTORY, room, 0);
    } else {
        mmm_bad_service_command(s);
    }
    return 1;
}

static DisplayScreen conference_error(ConferenceStatus status) {
    switch (status) {
    case CONFERENCE_LOGIN:
    case CONFERENCE_EXPIRED:
    case CONFERENCE_DENIED:
        return DISPLAY_CONFERENCE_ACCESS_DENIED;
    case CONFERENCE_MISSING:
        return DISPLAY_CONFERENCE_NOT_FOUND;
    case CONFERENCE_INVALID:
        return DISPLAY_CONFERENCE_INVALID_INPUT;
    default:
        return DISPLAY_CONFERENCE_STORAGE_ERROR;
    }
}

static void conference_hint(Session *s, DisplayScreen screen, DisplayScreen fallback) {
    if (!session_display_emit(s, screen)) {
        session_display_menu_or_notice(s, fallback, NULL);
    }
}

static void show_rooms(Session *s, const ConferenceReply *page) {
    for (unsigned i = 0; i < page->count; i++) {
        const ConferenceRoom *row = &page->rows.rooms[i];
        const DisplayListRow view = {.id = row->id, .title = row->title};
        session_display_menu_or_notice(s, DISPLAY_CONFERENCE_ROOM_ROW,
                                       &(DisplayMenuView){.row = &view});
    }
    if (page->next) {
        conference_hint(s, DISPLAY_CONFERENCE_ROOMS_MORE, DISPLAY_DIALOG_MORE_ROOMS);
    }
}

static void show_lines(Session *s, const ConferenceReply *page) {
    for (unsigned i = 0; i < page->count; i++) {
        const ConferenceLine *row = &page->rows.lines[i];
        char stamp[32];
        snprintf(stamp, sizeof(stamp), "%llu", (unsigned long long)row->time);
        const DisplayListRow view = {
            .id = row->id, .date = stamp, .author = row->name, .title = row->text};
        session_display_menu_or_notice(
            s, DISPLAY_CONFERENCE_LINE_ROW,
            &(DisplayMenuView){.row = &view, .conference_room = row->room});
    }
}

void mmm_conference_result(Session *s, const ConferenceReply *page) {
    MmmUi *m = mmm_state(s);
    if (page->status != CONFERENCE_OK) {
        m->conference_automatic = 0;
        if (page->action == CONFERENCE_HISTORY &&
            (page->status == CONFERENCE_MISSING || page->status == CONFERENCE_INVALID)) {
            m->conference_room = 0;
        }
        session_display_menu_or_notice(s, conference_error(page->status), NULL);
        return;
    }
    if (page->action == CONFERENCE_POST || page->action == CONFERENCE_SEEN ||
        page->action == CONFERENCE_POSITION) {
        const int posted = page->action == CONFERENCE_POST;
        const DisplayListRow row = {.id = page->position};
        session_display_menu_or_notice(
            s, posted ? DISPLAY_CONFERENCE_POSTED : DISPLAY_CONFERENCE_SEEN,
            &(DisplayMenuView){.row = &row, .conference_room = m->conference_room});
        if (page->action == CONFERENCE_SEEN) {
            m->conference_mark = 0;
        }
        return;
    }
    m->conference_next = page->next;
    if (page->action == CONFERENCE_LIST) {
        show_rooms(s, page);
        return;
    }

    /* An empty tail does not cancel the acknowledgement of an earlier page. */
    show_lines(s, page);
    if (page->action == CONFERENCE_UNREAD && page->count) {
        m->conference_mark = page->position;
    }
    if (!m->conference_automatic && page->next) {
        conference_hint(s, DISPLAY_CONFERENCE_LINES_MORE, DISPLAY_DIALOG_MORE_CONFERENCE_LINES);
    }
    if (!page->count && !m->conference_mark) {
        conference_hint(s, DISPLAY_CONFERENCE_EMPTY, DISPLAY_DIALOG_EMPTY_CONFERENCE);
    }
}

void mmm_conference_tick(Session *s) {
    MmmUi *m = mmm_state(s);
    if (m->conference_next &&
        submit(s, CONFERENCE_UNREAD, m->conference_scope, m->conference_next, NULL)) {
        return;
    }
    m->conference_automatic = 0;
    if (m->conference_mark) {
        conference_hint(s, DISPLAY_CONFERENCE_MARK_HINT, DISPLAY_DIALOG_CONFERENCE_ACK);
    }
    mmm_prompt(s);
}
