#include "session_wani_bbs.h"
#include "mmm_input.h"
#include <string.h>

static void topic_rows(Session *s, const ConferenceReply *reply) {
    const WaniUi *u = wani_view(s);
    session_display_menu_or_notice(s, DISPLAY_WANI_TOPIC_HEADING, NULL);
    if (!reply->count) {
        session_display_menu_or_notice(s, DISPLAY_WANI_TOPIC_EMPTY, NULL);
    }
    for (unsigned i = 0; i < reply->count; i++) {
        const ConferenceLine *line = &reply->rows.lines[i];
        char date[21];
        wani_date(line->time, date);
        const DisplayListRow row = {.id = line->id, .author = line->name, .date = date};
        session_display_menu_or_notice(s, DISPLAY_WANI_TOPIC_ROW, &(DisplayMenuView){.row = &row});
        session_menu_wrap(s, line->text);
        if (u->topic_latest) {
            break;
        }
    }
    if (u->topic.next && !u->topic_latest) {
        session_display_menu_or_notice(s, DISPLAY_WANI_TOPIC_MORE, NULL);
    }
}

void wani_topic_result(Session *s, const ConferenceReply *reply) {
    WaniUi *u = wani(s);
    if (!mmm_topic_begin_page(s, &u->topic, reply, DISPLAY_WANI_TOPIC_POSTED,
                              DISPLAY_WANI_TOPIC_DELETED)) {
        return;
    }
    topic_rows(s, reply);

    /* A disconnect during output must not consume the continuation or mark a row. */
    int latest = u->topic_latest;
    u->topic_latest = 0;
    if (!session_core_live(&s->core)) {
        return;
    }
    if (latest) {
        u->topic.next = 0;
        if (reply->count) {
            mmm_topic_request(s, JOB_WANI_TOPIC, TOPIC_SEEN, reply->rows.lines[0].id, NULL);
        }
    } else if (reply->action == TOPIC_UNREAD && reply->position) {
        mmm_topic_request(s, JOB_WANI_TOPIC, TOPIC_SEEN, reply->position, NULL);
    }
}

static void topic_change(Session *s, int step, const char *value) {
    uint32_t id;
    if (step == WANI_TOPIC_POST_TEXT) {
        mmm_topic_request(s, JOB_WANI_TOPIC, TOPIC_POST, 0, value);
    } else if (mmm_number(value, &id)) {
        mmm_topic_request(s, JOB_WANI_TOPIC, TOPIC_DELETE, id, NULL);
    } else {
        mmm_bad_service_command(s);
    }
}

void wani_topic_input(Session *s, const char *line) {
    WaniUi *u = wani(s);
    int step = u->topic_step;
    u->topic_step = 0;
    topic_change(s, step, line);
}

/* A trailing comma requests an inclusive range from the given number. */
static int history_start(const char *word, uint32_t *id) {
    size_t length = strlen(word);
    uint32_t end;
    return length > 1 && strchr(word, ',') == word + length - 1 &&
           wani_range(word, 0, CONFERENCE_LAST_ID, id, &end) && *id <= CONFERENCE_LAST_ID;
}

void wani_topic_command(Session *s, char *arg) {
    WaniUi *u = wani(s);
    WaniCommand c = wani_command(arg);
    u->topic_latest = 0;

    /* Only the lower-case switches accept a value or open a prompt. */
    if (!strcmp(c.word, "-w") || !strcmp(c.word, "-d")) {
        int step = c.word[1] == 'w' ? WANI_TOPIC_POST_TEXT : WANI_TOPIC_DELETE_ID;
        if (*c.argument) {
            topic_change(s, step, c.argument);
        } else {
            u->topic_step = step;
        }
        return;
    }
    if (*c.argument) {
        wani_topic_help(s);
        return;
    }

    uint32_t id;
    if (!*c.word || !strcmp(c.word, "-n") || !strcmp(c.word, "-m")) {
        mmm_topic_request(s, JOB_WANI_TOPIC, TOPIC_UNREAD, 0, NULL);
    } else if (wani_equal(c.word, "all")) {
        mmm_topic_request(s, JOB_WANI_TOPIC, TOPIC_HISTORY, 0, NULL);
    } else if (wani_equal(c.word, "more") && u->topic.next) {
        mmm_topic_request(s, JOB_WANI_TOPIC, u->topic.action, u->topic.next, NULL);
    } else if (!strcmp(c.word, "$") || !strcmp(c.word, "$,1")) {
        u->topic_latest = !strcmp(c.word, "$");
        mmm_topic_request(s, JOB_WANI_TOPIC, TOPIC_REVERSE, 0, NULL);
    } else if (history_start(c.word, &id)) {
        mmm_topic_request(s, JOB_WANI_TOPIC, TOPIC_HISTORY, id - 1, NULL);
    } else {
        wani_topic_help(s);
    }
}
