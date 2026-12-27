#include "conference_core.h"
#include <assert.h>
#include <sqlite3.h>
#include <stdio.h>
#include <string.h>

static ConferenceStatus identity(void *context, const ConferenceActor *actor,
                                 ConferenceIdentity *out) {
    (void)context;
    if (actor->session != (unsigned long)actor->user + 40 || actor->slot != 2 ||
        actor->epoch != 3 || actor->user == 4) {
        return CONFERENCE_EXPIRED;
    }
    strcpy(out->name, actor->user == 1 ? "Alice" : "Bob");
    out->administrator = actor->user == 1;
    out->guest = actor->user == 3;
    return CONFERENCE_OK;
}

static ConferenceReply request(sqlite3 *db, uint32_t user, ConferenceAction action, uint32_t room,
                               uint32_t cursor, const char *text, ConferenceStatus expected) {
    ConferenceRequest q = {.action = action, .room = room, .cursor = cursor};
    if (text) {
        strcpy(q.text, text);
    }
    ConferenceActor actor = {user + 40, 2, user, 3};
    ConferenceReply out;
    assert(conference_run(db, identity, NULL, &actor, &q, &out) == expected);
    assert(out.status == expected && out.action == action);
    if (expected != CONFERENCE_OK) {
        assert(!out.count && !out.position && !out.next);
    }
    return out;
}

static sqlite3 *open_database(void) {
    sqlite3 *db = NULL;
    assert(sqlite3_open(":memory:", &db) == SQLITE_OK);
    assert(sqlite3_exec(db, "PRAGMA foreign_keys=ON", NULL, NULL, NULL) == SQLITE_OK);
    assert(conference_schema(db) && conference_schema(db));
    return db;
}

static void page_boundaries(void) {
    sqlite3 *db = open_database();
    for (unsigned i = 2; i <= CONFERENCE_PAGE; i++) {
        request(db, 1, CONFERENCE_CREATE, i, 0, "Room", CONFERENCE_OK);
    }
    ConferenceReply page = request(db, 1, CONFERENCE_LIST, 0, 0, NULL, CONFERENCE_OK);
    assert(page.count == CONFERENCE_PAGE && !page.next && !page.position);
    request(db, 1, CONFERENCE_CREATE, CONFERENCE_ROOMS, 0, "Last", CONFERENCE_OK);
    page = request(db, 1, CONFERENCE_LIST, 0, 0, NULL, CONFERENCE_OK);
    assert(page.count == CONFERENCE_PAGE && page.next == CONFERENCE_PAGE && !page.position);
    page = request(db, 1, CONFERENCE_LIST, 0, page.next, NULL, CONFERENCE_OK);
    assert(page.count == 1 && page.rows.rooms[0].id == CONFERENCE_ROOMS && !page.next);

    for (unsigned i = 1; i <= CONFERENCE_PAGE + 2; i++) {
        request(db, 2, TOPIC_POST, 0, 0, "Entry", CONFERENCE_OK);
    }
    request(db, 2, TOPIC_DELETE, 0, 2, NULL, CONFERENCE_OK);
    page = request(db, 1, TOPIC_REVERSE, 0, 0, NULL, CONFERENCE_OK);
    assert(page.count == CONFERENCE_PAGE && page.position == 3 && page.next == 3);
    for (unsigned i = 0; i < page.count; i++) {
        const ConferenceLine *line = &page.rows.lines[i];
        assert(line->id == CONFERENCE_PAGE + 2 - i && line->room == 0 && line->user == 2);
        assert(!strcmp(line->name, "Bob") && !strcmp(line->text, "Entry"));
    }
    page = request(db, 1, TOPIC_REVERSE, 0, page.next, NULL, CONFERENCE_OK);
    assert(page.count == 1 && page.position == 1 && !page.next);
    page = request(db, 1, TOPIC_UNREAD, 0, 0, NULL, CONFERENCE_OK);
    assert(page.count == CONFERENCE_PAGE && page.next == CONFERENCE_PAGE + 1);
    request(db, 1, TOPIC_SEEN, 0, 2, NULL, CONFERENCE_OK);
    page = request(db, 1, TOPIC_UNREAD, 0, 0, NULL, CONFERENCE_OK);
    assert(page.count == CONFERENCE_PAGE && page.rows.lines[0].id == 3 && !page.next);
    assert(sqlite3_close(db) == SQLITE_OK);
}

static void lookahead_is_not_decoded(void) {
    sqlite3 *db = open_database();
    for (unsigned i = 1; i <= CONFERENCE_PAGE + 1; i++) {
        if (i > 1) {
            request(db, 1, CONFERENCE_CREATE, i, 0, "Room", CONFERENCE_OK);
        }
        request(db, 2, CONFERENCE_POST, 1, 0, "Entry", CONFERENCE_OK);
        request(db, 2, TOPIC_POST, 0, 0, "Entry", CONFERENCE_OK);
    }
    assert(sqlite3_exec(db,
                        "UPDATE conference_rooms SET title=' ' WHERE id="
                        "(SELECT max(id) FROM conference_rooms);"
                        "UPDATE conference_lines SET body=' ' WHERE id="
                        "(SELECT max(id) FROM conference_lines);"
                        "UPDATE topic_lines SET name=' ' WHERE id=1;",
                        NULL, NULL, NULL) == SQLITE_OK);
    const ConferenceAction actions[] = {CONFERENCE_LIST, CONFERENCE_HISTORY, TOPIC_REVERSE};
    for (size_t i = 0; i < sizeof(actions) / sizeof(actions[0]); i++) {
        ConferenceAction action = actions[i];
        uint32_t room = action == CONFERENCE_HISTORY ? 1 : 0;
        ConferenceReply page = request(db, 1, action, room, 0, NULL, CONFERENCE_OK);
        assert(page.count == CONFERENCE_PAGE);
        assert(page.next == (action == TOPIC_REVERSE ? 2 : CONFERENCE_PAGE));
        assert(page.position == (action == CONFERENCE_LIST ? 0 : page.next));
        ConferenceReply failed = request(db, 1, action, room, page.next, NULL, CONFERENCE_STORAGE);
        assert(failed.count == 0 && failed.next == 0 && failed.position == 0);
        assert(sqlite3_next_stmt(db, NULL) == NULL);
    }
    assert(request(db, 1, CONFERENCE_POSITION, 1, 0, NULL, CONFERENCE_OK).position == 0);
    assert(sqlite3_close(db) == SQLITE_OK);
    puts("PASS: room, conference and reverse TOPIC pages defer invalid lookahead rows");
}

static void page_failure(sqlite3 *db, ConferenceAction action, uint32_t room) {
    ConferenceReply page = request(db, 1, action, room, 0, NULL, CONFERENCE_STORAGE);
    assert(!page.room && !page.rows.lines[0].id && !page.rows.lines[0].text[0]);
    assert(sqlite3_next_stmt(db, NULL) == NULL);
}

static void partial_pages_are_discarded(void) {
    sqlite3 *db = open_database();
    request(db, 1, TOPIC_POST, 0, 0, "valid", CONFERENCE_OK);
    request(db, 1, CONFERENCE_POST, 1, 0, "valid", CONFERENCE_OK);
    assert(sqlite3_exec(db,
                        "INSERT INTO topic_lines VALUES(2,1,'Alice',0,' ',0);"
                        "INSERT INTO conference_lines VALUES(2,1,1,'Alice',0,' ');"
                        "INSERT INTO conference_rooms VALUES(2,' ');",
                        NULL, NULL, NULL) == SQLITE_OK);
    page_failure(db, TOPIC_HISTORY, 0);
    page_failure(db, CONFERENCE_HISTORY, 1);
    ConferenceReply rooms = request(db, 1, CONFERENCE_LIST, 0, 0, NULL, CONFERENCE_STORAGE);
    assert(!rooms.rows.rooms[0].id && !rooms.rows.rooms[0].title[0]);
    assert(sqlite3_next_stmt(db, NULL) == NULL);
    assert(sqlite3_close(db) == SQLITE_OK);
}

static ConferenceStatus blank_name(void *context, const ConferenceActor *actor,
                                   ConferenceIdentity *out) {
    ConferenceStatus status = identity(context, actor, out);
    out->name[0] = 0;
    return status;
}

static void validation_order(void) {
    sqlite3 *db = open_database();
    ConferenceActor actor = {41, 2, 1, 3};
    ConferenceReply reply;
    ConferenceRequest post = {.action = CONFERENCE_POST, .room = 1};
    assert(conference_run(db, blank_name, NULL, &actor, &post, &reply) == CONFERENCE_STORAGE);
    post.action = TOPIC_POST;
    post.room = 0;
    assert(conference_run(db, blank_name, NULL, &actor, &post, &reply) == CONFERENCE_INVALID);
    strcpy(post.text, "valid");
    assert(conference_run(db, blank_name, NULL, &actor, &post, &reply) == CONFERENCE_STORAGE);
    request(NULL, 3, TOPIC_HISTORY, 1, 0, NULL, CONFERENCE_DENIED);
    request(NULL, 1, TOPIC_HISTORY, 1, 0, NULL, CONFERENCE_STORAGE);
    request(db, 1, TOPIC_HISTORY, 1, 0, NULL, CONFERENCE_INVALID);
    request(db, 1, CONFERENCE_SEEN, 1, 0, NULL, CONFERENCE_INVALID);
    request(db, 1, TOPIC_SEEN, 0, 0, NULL, CONFERENCE_INVALID);
    request(db, 1, TOPIC_SEEN, 0, CONFERENCE_LAST_ID, NULL, CONFERENCE_MISSING);
    request(db, 1, CONFERENCE_UNREAD, 0, CONFERENCE_LAST_ID + 1, NULL, CONFERENCE_INVALID);
    assert(sqlite3_close(db) == SQLITE_OK);
}

static void conference_operations(sqlite3 *db) {
    assert(request(db, 1, CONFERENCE_LIST, 0, 0, NULL, CONFERENCE_OK).count == 1);
    request(db, 0, CONFERENCE_LIST, 0, 0, NULL, CONFERENCE_LOGIN);
    request(db, 3, CONFERENCE_UNREAD, 0, 0, NULL, CONFERENCE_DENIED);
    request(db, 3, CONFERENCE_POST, 1, 0, "guest", CONFERENCE_DENIED);
    request(db, 4, CONFERENCE_POST, 1, 0, "inactive", CONFERENCE_EXPIRED);
    request(db, 2, CONFERENCE_CREATE, 2, 0, "Another room", CONFERENCE_DENIED);
    request(db, 1, CONFERENCE_CREATE, 2, 0, "Another room", CONFERENCE_OK);
    request(db, 1, CONFERENCE_CREATE, 2, 0, "Changed", CONFERENCE_EXISTS);
    request(db, 1, CONFERENCE_POST, 1501, 0, "bad room", CONFERENCE_INVALID);
    request(db, 1, CONFERENCE_POST, 3, 0, "absent room", CONFERENCE_MISSING);
    request(db, 1, CONFERENCE_POST, 1, 0, "", CONFERENCE_INVALID);
    request(db, 1, CONFERENCE_POST, 1, 0, "   ", CONFERENCE_INVALID);
    request(db, 1, CONFERENCE_POST, 1, 0, "a\x1b B", CONFERENCE_INVALID);
    request(db, 1, CONFERENCE_POST, 1, 0, "\xc0\xaf", CONFERENCE_INVALID);
    assert(request(db, 1, CONFERENCE_POST, 1, 0, "こんにちは", CONFERENCE_OK).position == 1);
    assert(request(db, 2, CONFERENCE_POST, 2, 0, "Other room", CONFERENCE_OK).position == 2);
    for (unsigned i = 3; i <= 11; i++) {
        assert(request(db, 2, CONFERENCE_POST, 1, 0, "preserved", CONFERENCE_OK).position == i);
    }
    ConferenceReply first = request(db, 1, CONFERENCE_UNREAD, 0, 0, NULL, CONFERENCE_OK);
    assert(first.count == CONFERENCE_PAGE && first.next == 8 && first.position == 8 &&
           first.rows.lines[0].user == 1 && !strcmp(first.rows.lines[0].name, "Alice"));
    assert(request(db, 1, CONFERENCE_UNREAD, 0, first.next, NULL, CONFERENCE_OK).count == 3);
    assert(request(db, 1, CONFERENCE_POSITION, 1, 0, NULL, CONFERENCE_OK).position == 0);
    request(db, 1, CONFERENCE_SEEN, 1, 2, NULL, CONFERENCE_MISSING);
    assert(request(db, 1, CONFERENCE_SEEN, 0, 8, NULL, CONFERENCE_OK).position == 8);
    assert(request(db, 1, CONFERENCE_POSITION, 2, 0, NULL, CONFERENCE_OK).position == 2);
    assert(request(db, 1, CONFERENCE_SEEN, 1, 1, NULL, CONFERENCE_OK).position == 8);
    assert(request(db, 2, CONFERENCE_POSITION, 1, 0, NULL, CONFERENCE_OK).position == 0);
    assert(request(db, 2, CONFERENCE_POSITION, 2, 0, NULL, CONFERENCE_OK).position == 0);
    assert(request(db, 1, CONFERENCE_UNREAD, 0, 0, NULL, CONFERENCE_OK).count == 3);
    assert(request(db, 1, CONFERENCE_HISTORY, 2, 0, NULL, CONFERENCE_OK).count == 1);
    assert(sqlite3_exec(db, "PRAGMA query_only=ON", NULL, NULL, NULL) == SQLITE_OK);
    request(db, 2, CONFERENCE_POST, 1, 0, "must not be saved", CONFERENCE_STORAGE);
    request(db, 2, CONFERENCE_SEEN, 1, 11, NULL, CONFERENCE_STORAGE);
    assert(request(db, 2, CONFERENCE_POSITION, 1, 0, NULL, CONFERENCE_OK).position == 0);

    ConferenceActor forged = {41, 2, 2, 3};
    ConferenceRequest denied = {.action = CONFERENCE_UNREAD};
    ConferenceReply unread;
    assert(conference_run(db, identity, NULL, &forged, &denied, &unread) == CONFERENCE_EXPIRED &&
           !unread.count);
    memset(denied.text, 'x', sizeof(denied.text));
    denied.action = CONFERENCE_POST;
    denied.room = 1;
    ConferenceActor actor = {41, 2, 1, 3};
    assert(conference_run(db, identity, NULL, &actor, &denied, &unread) == CONFERENCE_INVALID);
    assert(sqlite3_exec(db, "PRAGMA query_only=OFF", NULL, NULL, NULL) == SQLITE_OK);
    denied.text[CONFERENCE_TEXT] = 0;
    assert(conference_run(db, identity, NULL, &actor, &denied, &unread) == CONFERENCE_OK &&
           unread.position == 12);
}

static void topic_operations(sqlite3 *db) {
    request(db, 3, TOPIC_HISTORY, 0, 0, NULL, CONFERENCE_DENIED);
    request(db, 4, TOPIC_POST, 0, 0, "revoked", CONFERENCE_EXPIRED);
    request(db, 2, TOPIC_POST, 0, 0, "\x1b", CONFERENCE_INVALID);
    assert(!request(db, 2, TOPIC_HISTORY, 0, 0, NULL, CONFERENCE_OK).count);
    assert(request(db, 2, TOPIC_POST, 0, 0, "First topic", CONFERENCE_OK).position == 1);
    assert(request(db, 2, TOPIC_POST, 0, 0, "Second topic", CONFERENCE_OK).position == 2);
    request(db, 2, TOPIC_SEEN, 0, 2, NULL, CONFERENCE_OK);
    request(db, 2, TOPIC_SEEN, 0, 1, NULL, CONFERENCE_OK);
    assert(!request(db, 2, TOPIC_UNREAD, 0, 0, NULL, CONFERENCE_OK).count);
    assert(request(db, 1, TOPIC_UNREAD, 0, 0, NULL, CONFERENCE_OK).count == 2);
    assert(request(db, 1, TOPIC_REVERSE, 0, 0, NULL, CONFERENCE_OK).rows.lines[0].id == 2);
    assert(request(db, 1, TOPIC_POST, 0, 0, "Administrator topic", CONFERENCE_OK).position == 3);
    request(db, 2, TOPIC_DELETE, 0, 3, NULL, CONFERENCE_MISSING);
    request(db, 1, TOPIC_DELETE, 0, 2, NULL, CONFERENCE_OK);
    request(db, 2, TOPIC_DELETE, 0, 1, NULL, CONFERENCE_OK);
    assert(request(db, 2, TOPIC_UNREAD, 0, 0, NULL, CONFERENCE_OK).rows.lines[0].id == 3);
    assert(request(db, 2, TOPIC_POST, 0, 0, "Fourth topic", CONFERENCE_OK).position == 4);
    assert(request(db, 1, CONFERENCE_POSITION, 1, 0, NULL, CONFERENCE_OK).position == 8);
    assert(sqlite3_exec(db, "PRAGMA query_only=ON", NULL, NULL, NULL) == SQLITE_OK);
    request(db, 1, TOPIC_DELETE, 0, 3, NULL, CONFERENCE_STORAGE);
    assert(request(db, 1, TOPIC_HISTORY, 0, 0, NULL, CONFERENCE_OK).count == 2);
}

int main(void) {
    page_boundaries();
    lookahead_is_not_decoded();
    partial_pages_are_discarded();
    validation_order();
    sqlite3 *db = open_database();
    conference_operations(db);
    topic_operations(db);
    assert(sqlite3_close(db) == SQLITE_OK);
    puts(
        "PASS line conference: access, deterministic pagination, independent and monotonic markers, invalid text and write failures");
    return 0;
}
