/* RTBBS presentation and wire syntax for the shared line conference. */
#include "session_internal.h"
#include "session_display.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int number(const char **args, uint32_t *value, int zero) {
    const char *p = *args;
    if (zero && p[0] == '0' && (!p[1] || p[1] == ' ')) {
        *value = 0;
        *args = p + 1;
        return 1;
    }
    return session_impl_number_arg(p, value, args);
}

static int parse(const char *args, ConferenceRequest *q) {
    memset(q, 0, sizeof(*q));
    if (!*args) {
        return 1;
    }
    struct {
        const char *name;
        ConferenceAction action;
    } verbs[] = {{"ROOMS", CONFERENCE_LIST},        {"HISTORY", CONFERENCE_HISTORY},
                 {"NEW", CONFERENCE_UNREAD},        {"POST", CONFERENCE_POST},
                 {"POSITION", CONFERENCE_POSITION}, {"SEEN", CONFERENCE_SEEN},
                 {"CREATE", CONFERENCE_CREATE}};
    size_t word = strcspn(args, " ");
    unsigned selected = 0;
    while (selected < sizeof(verbs) / sizeof(*verbs) &&
           (strlen(verbs[selected].name) != word || strncmp(args, verbs[selected].name, word))) {
        selected++;
    }
    if (selected == sizeof(verbs) / sizeof(*verbs)) {
        return 0;
    }
    q->action = verbs[selected].action;
    args += word;
    while (*args == ' ') {
        args++;
    }
    if (q->action == CONFERENCE_LIST) {
        return !*args || (number(&args, &q->cursor, 1) && !*args);
    }
    if (!*args) {
        return q->action == CONFERENCE_UNREAD;
    }
    if (!number(&args, &q->room, q->action == CONFERENCE_UNREAD || q->action == CONFERENCE_SEEN)) {
        return 0;
    }
    while (*args == ' ') {
        args++;
    }
    if (q->action == CONFERENCE_POST || q->action == CONFERENCE_CREATE) {
        size_t size = strlen(args);
        if (!size || size > CONFERENCE_TEXT) {
            return 0;
        }
        memcpy(q->text, args, size + 1);
        return 1;
    }
    if (q->action == CONFERENCE_POSITION) {
        return !*args;
    }
    if (!*args) {
        return q->action != CONFERENCE_SEEN;
    }
    return number(&args, &q->cursor, q->action != CONFERENCE_SEEN) && !*args;
}

int session_impl_conference_command(Session *s, char *line) {
    if (strncmp(line, "LINECONF", 8) || (line[8] && line[8] != ' ')) {
        return 0;
    }
    ConferenceRequest request;
    const char *args = line + 8;
    while (*args == ' ') {
        args++;
    }
    if (!parse(args, &request)) {
        session_impl_emit(s, "ERR LINECONF syntax; HELP LINECONF\r\n");
        return 1;
    }
    OperationRequest *q = calloc(1, sizeof(*q));
    if (!q) {
        session_impl_emit(s, "ERR conference unavailable\r\n");
        return 1;
    }
    q->op = BOARD_CONFERENCE;
    q->conference = request;
    session_impl_submit(s, q);
    free(q);
    return 1;
}

static int topic_submit(Session *s, const ConferenceRequest *request) {
    OperationRequest *q = calloc(1, sizeof(*q));
    if (!q) {
        return 0;
    }
    q->op = BOARD_CONFERENCE;
    q->conference = *request;
    int accepted = session_submit(s, q) == SESSION_OPERATION_ACCEPTED;
    free(q);
    return accepted;
}

static void topic_error(Session *s, DisplayScreen screen, MessageId id) {
    if (session_ui_terminal_menu(s)) {
        session_display_menu_or_notice(s, screen, NULL);
    } else {
        session_impl_queue_text(s, message_text(session_ui_snapshot(s).language, id));
        session_impl_queue_text(s, "\r\n");
    }
}

int session_topic_command(Session *s, char *line) {
    char command[6];
    size_t n = strcspn(line, " ");
    if (n != 5) {
        return 0;
    }
    for (size_t i = 0; i < n; i++) {
        command[i] = line[i] >= 'a' && line[i] <= 'z' ? (char)(line[i] - 'a' + 'A') : line[i];
    }
    command[n] = 0;
    if (strcmp(command, "TOPIC")) {
        return 0;
    }
    const char *args = line + n + strspn(line + n, " ");
    ConferenceRequest q = {.action = TOPIC_UNREAD};
    if (*args >= '0' && *args <= '9') {
        if (!number(&args, &q.cursor, 1) || *args) {
            goto invalid;
        }
        if (!topic_submit(s, &q)) {
            topic_error(s, DISPLAY_GUIDE_TOPIC_UNAVAILABLE, MSG_ERR_CONFERENCE_UNAVAILABLE);
        }
        return 1;
    }
    char verb[4];
    n = strcspn(args, " ");
    if (n >= sizeof(verb)) {
        goto invalid;
    }
    for (size_t i = 0; i < n; i++) {
        verb[i] = args[i] >= 'a' && args[i] <= 'z' ? (char)(args[i] - 'a' + 'A') : args[i];
    }
    verb[n] = 0;
    args += n;
    args += strspn(args, " ");
    if (!*verb || !strcmp(verb, "ALL")) {
        if (*verb) {
            q.action = TOPIC_HISTORY;
        }
        if (*args && (!number(&args, &q.cursor, 1) || *args)) {
            goto invalid;
        }
    } else if (!strcmp(verb, "-W")) {
        if (!*args || strlen(args) > CONFERENCE_TEXT) {
            goto invalid;
        }
        q.action = TOPIC_POST;
        strcpy(q.text, args);
    } else if (!strcmp(verb, "-D")) {
        if (!number(&args, &q.cursor, 0) || *args) {
            goto invalid;
        }
        q.action = TOPIC_DELETE;
    } else {
        goto invalid;
    }
    if (!topic_submit(s, &q)) {
        topic_error(s, DISPLAY_GUIDE_TOPIC_UNAVAILABLE, MSG_ERR_CONFERENCE_UNAVAILABLE);
    }
    return 1;
invalid:
    if (session_ui_terminal_menu(s)) {
        session_display_menu_or_notice(s, DISPLAY_TOPIC_ACTIONS, NULL);
    } else {
        session_impl_queue_text(s, "TOPIC [cursor | ALL [cursor] | -W text | -D id]\r\n");
    }
    return 1;
}

static DisplayScreen topic_failure_screen(ConferenceStatus status) {
    static const DisplayScreen errors[] = {[CONFERENCE_LOGIN] = DISPLAY_GUIDE_TOPIC_LOGIN,
                                           [CONFERENCE_EXPIRED] = DISPLAY_GUIDE_TOPIC_EXPIRED,
                                           [CONFERENCE_DENIED] = DISPLAY_GUIDE_TOPIC_DENIED,
                                           [CONFERENCE_INVALID] = DISPLAY_GUIDE_TOPIC_INVALID,
                                           [CONFERENCE_MISSING] = DISPLAY_GUIDE_TOPIC_MISSING,
                                           [CONFERENCE_EXISTS] = DISPLAY_GUIDE_TOPIC_EXISTS,
                                           [CONFERENCE_STORAGE] = DISPLAY_GUIDE_TOPIC_STORAGE};
    return (unsigned)status < sizeof(errors) / sizeof(*errors) ? errors[status]
                                                               : DISPLAY_GUIDE_TOPIC_STORAGE;
}

int session_display_topic_rows(Session *s, const ConferenceReply *page, DisplayScreen screen,
                               TopicRowPolicy policy) {
    for (unsigned i = 0; i < page->count; i++) {
        const ConferenceLine *row = &page->rows.lines[i];
        const DisplayListRow entry = {.id = row->id, .author = row->name, .description = row->text};
        const DisplayMenuView view = {.row = &entry};
        if (policy == TOPIC_NOTICE_PER_ROW) {
            session_display_menu_or_notice(s, screen, &view);
        } else if (!session_display_emit_menu(s, screen, &view)) {
            session_display_unavailable(s);
            return 0;
        }
    }
    return 1;
}

int session_topic_can_mark(const Session *s, const ConferenceReply *page) {
    return page->action == TOPIC_UNREAD && page->count && session_core_live(&s->core);
}

static int topic_rows(Session *s, const ConferenceReply *page, int display) {
    char line[CONFERENCE_TEXT + 100];
    if (!display) {
        for (unsigned i = 0; i < page->count; i++) {
            const ConferenceLine *row = &page->rows.lines[i];
            snprintf(line, sizeof(line), "#%u %s | %s\r\n", row->id, row->name, row->text);
            session_impl_queue_text(s, line);
        }
    } else if (!session_display_topic_rows(s, page, DISPLAY_TOPIC_ENTRY, TOPIC_REQUIRE_ROWS)) {
        return 0;
    }
    if (!page->next) {
        return 1;
    }
    int history = page->action == TOPIC_HISTORY;
    if (display) {
        session_display_menu_or_notice(s, history ? DISPLAY_TOPIC_NEXT_ALL : DISPLAY_TOPIC_NEXT,
                                       &(DisplayMenuView){.list = {.next = page->next}});
    } else {
        snprintf(line, sizeof(line), "TOPIC%s %u\r\n", history ? " ALL" : "", page->next);
        session_impl_queue_text(s, line);
    }
    return 1;
}

/* Only an accepted follow-up owns the next prompt. */
static int topic_mark_displayed(Session *s, const ConferenceReply *page) {
    if (!session_topic_can_mark(s, page)) {
        return 0;
    }
    ConferenceRequest mark = {.action = TOPIC_SEEN, .cursor = page->position};
    if (topic_submit(s, &mark)) {
        return 1;
    }
    topic_error(s, DISPLAY_GUIDE_UI_STORAGE, MSG_ERR_SETTINGS_STORAGE);
    return 0;
}

int session_topic_result(Session *s, const OperationResult *r) {
    if (r->page.kind != OPERATION_PAGE_CONFERENCE) {
        return 0;
    }
    const ConferenceReply *p = &r->page.data.conference;
    if (p->action < TOPIC_HISTORY || p->action > TOPIC_SEEN) {
        return 0;
    }
    int display = session_ui_terminal_menu(s);
    int ja = session_ui_snapshot(s).language == LANGUAGE_JA;
    if (p->status != CONFERENCE_OK) {
        if (display) {
            session_display_menu_or_notice(s, topic_failure_screen(p->status), NULL);
        } else {
            session_impl_queue_text(s, session_impl_conference_error(p->status));
        }
    } else if (display && (p->action == TOPIC_POST || p->action == TOPIC_DELETE)) {
        session_display_menu_or_notice(
            s, p->action == TOPIC_POST ? DISPLAY_TOPIC_POST_NOTICE : DISPLAY_TOPIC_DELETE_NOTICE,
            NULL);
    } else if (p->action == TOPIC_POST) {
        session_impl_queue_text(s, ja ? "伝言を書き込みました。\r\n" : "Topic posted.\r\n");
    } else if (p->action == TOPIC_DELETE) {
        session_impl_queue_text(s, ja ? "伝言を削除しました。\r\n" : "Topic deleted.\r\n");
    } else if (p->action != TOPIC_SEEN && topic_rows(s, p, display) && topic_mark_displayed(s, p)) {
        return 1;
    }
    session_impl_prompt(s);
    return 1;
}

const char *session_impl_conference_error(ConferenceStatus status) {
    static const char *const error[] = {"",
                                        "ERR conference login required\r\n",
                                        "ERR conference session expired\r\n",
                                        "ERR conference access denied\r\n",
                                        "ERR conference invalid input\r\n",
                                        "ERR conference room or message unavailable\r\n",
                                        "ERR conference room exists\r\n",
                                        "ERR conference storage\r\n"};
    return (unsigned)status < sizeof(error) / sizeof(*error) ? error[status]
                                                             : error[CONFERENCE_STORAGE];
}

static void conference_rows(Session *s, const ConferenceReply *page) {
    char text[CONFERENCE_TEXT + 180];
    for (unsigned i = 0; i < page->count; i++) {
        if (page->action == CONFERENCE_LIST) {
            const ConferenceRoom *room = &page->rows.rooms[i];
            snprintf(text, sizeof(text), "ROOM %u %s\r\n", room->id, room->title);
        } else {
            const ConferenceLine *line = &page->rows.lines[i];
            snprintf(text, sizeof(text), "LINE %u %u %u %llu %s | %s\r\n", line->id, line->room,
                     line->user, (unsigned long long)line->time, line->name, line->text);
        }
        session_impl_emit(s, text);
    }
}

static void conference_reply(Session *s, const ConferenceReply *page) {
    char text[CONFERENCE_TEXT + 180];
    switch (page->action) {
    case CONFERENCE_POST:
        snprintf(text, sizeof(text), "CONFERENCE SAVED %u\r\n", page->position);
        break;
    case CONFERENCE_SEEN:
    case CONFERENCE_POSITION:
        snprintf(text, sizeof(text), "CONFERENCE POSITION %u %u\r\n", page->room, page->position);
        break;
    case CONFERENCE_CREATE:
        snprintf(text, sizeof(text), "CONFERENCE CREATED %u\r\n", page->room);
        break;
    default:
        conference_rows(s, page);
        snprintf(text, sizeof(text), "CONFERENCE END NEXT %u THROUGH %u\r\n", page->next,
                 page->position);
        break;
    }
    session_impl_emit(s, text);
}

int session_impl_conference_result(Session *s, const OperationResult *r) {
    if (session_topic_result(s, r)) {
        return 1;
    }
    if (r->page.kind != OPERATION_PAGE_CONFERENCE) {
        return 0;
    }
    const ConferenceReply *page = &r->page.data.conference;
    if (page->status != CONFERENCE_OK) {
        session_impl_emit(s, session_impl_conference_error(page->status));
    } else {
        conference_reply(s, page);
    }
    session_impl_prompt(s);
    return 1;
}
