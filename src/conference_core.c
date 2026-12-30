#include "conference_core.h"
#include "chat_core.h"
#include <sqlite3.h>
#include <string.h>
#include <time.h>

int conference_schema(sqlite3 *db) {
    const char *sql =
        "CREATE TABLE IF NOT EXISTS conference_rooms(id INTEGER PRIMARY KEY CHECK(id BETWEEN 1 AND 1500),"
        " title TEXT NOT NULL CHECK(length(CAST(title AS BLOB)) BETWEEN 1 AND 80));"
        "CREATE TABLE IF NOT EXISTS conference_lines(id INTEGER PRIMARY KEY AUTOINCREMENT CHECK(id BETWEEN 1 AND 2147483646),"
        " room INTEGER NOT NULL REFERENCES conference_rooms(id), user INTEGER NOT NULL CHECK(user>0),"
        " name TEXT NOT NULL CHECK(length(CAST(name AS BLOB)) BETWEEN 1 AND 80), stamp INTEGER NOT NULL CHECK(stamp>=0),"
        " body TEXT NOT NULL CHECK(length(CAST(body AS BLOB)) BETWEEN 1 AND 512), UNIQUE(room,id));"
        "CREATE TABLE IF NOT EXISTS conference_read(user INTEGER NOT NULL CHECK(user>0),"
        " room INTEGER NOT NULL REFERENCES conference_rooms(id),"
        " through INTEGER NOT NULL, PRIMARY KEY(user,room),"
        " FOREIGN KEY(room,through) REFERENCES conference_lines(room,id));"
        "INSERT OR IGNORE INTO conference_rooms VALUES(1,'General');"
        "CREATE TABLE IF NOT EXISTS topic_lines(id INTEGER PRIMARY KEY CHECK(id BETWEEN 1 AND 2147483646),"
        " user INTEGER NOT NULL CHECK(user>0), name TEXT NOT NULL, stamp INTEGER NOT NULL,"
        " body TEXT NOT NULL, deleted INTEGER NOT NULL DEFAULT 0 CHECK(deleted IN (0,1)));"
        "CREATE TABLE IF NOT EXISTS topic_read(user INTEGER PRIMARY KEY CHECK(user>0),"
        " through INTEGER NOT NULL REFERENCES topic_lines(id));";
    return sqlite3_exec(db, sql, NULL, NULL, NULL) == SQLITE_OK;
}

static sqlite3_stmt *prepare_statement(sqlite3 *db, const char *sql) {
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        sqlite3_finalize(stmt);
        return NULL;
    }
    return stmt;
}

/** @brief Consume a read statement. A look-ahead row is a successful page boundary. */
static ConferenceStatus finish_read(sqlite3_stmt *stmt, int result) {
    if (sqlite3_finalize(stmt) != SQLITE_OK) {
        return CONFERENCE_STORAGE;
    }
    if (result != SQLITE_ROW && result != SQLITE_DONE) {
        return CONFERENCE_STORAGE;
    }
    return CONFERENCE_OK;
}

/** @brief Consume an existence query, keeping absence distinct from a storage failure. */
static ConferenceStatus finish_lookup(sqlite3_stmt *stmt, int result) {
    if (finish_read(stmt, result) != CONFERENCE_OK) {
        return CONFERENCE_STORAGE;
    }
    return result == SQLITE_ROW ? CONFERENCE_OK : CONFERENCE_MISSING;
}

/** @brief Consume a prepared write even if binding failed. Never step a partial binding. */
static ConferenceStatus finish_write(sqlite3_stmt *stmt, int bound) {
    int written = bound && sqlite3_step(stmt) == SQLITE_DONE;
    if (sqlite3_finalize(stmt) != SQLITE_OK || !written) {
        return CONFERENCE_STORAGE;
    }
    return CONFERENCE_OK;
}

static int safe_text(const char *text, size_t limit) {
    if (!memchr(text, 0, limit + 1) || !chat_core_text_valid(text)) {
        return 0;
    }
    return text[strspn(text, " ")] != 0;
}

static int copy_text(sqlite3_stmt *stmt, int index, char *out, size_t size) {
    const char *text = (const char *)sqlite3_column_text(stmt, index);
    int bytes = sqlite3_column_bytes(stmt, index);
    if (!text || bytes < 1 || (size_t)bytes >= size || strlen(text) != (size_t)bytes ||
        !safe_text(text, (size_t)bytes)) {
        return 0;
    }
    memcpy(out, text, (size_t)bytes + 1);
    return 1;
}

typedef enum { ROOM_PAGE, LINE_PAGE, TOPIC_PAGE } PageKind;

static int copy_page_row(sqlite3_stmt *stmt, PageKind kind, uint32_t id, ConferenceReply *reply) {
    if (kind == ROOM_PAGE) {
        ConferenceRoom *room = &reply->rows.rooms[reply->count];
        room->id = id;
        return copy_text(stmt, 1, room->title, sizeof(room->title));
    }

    ConferenceLine *line = &reply->rows.lines[reply->count];
    line->id = id;
    int author = 1;
    if (kind == LINE_PAGE) {
        line->room = (uint32_t)sqlite3_column_int64(stmt, 1);
        author++;
    }
    line->user = (uint32_t)sqlite3_column_int64(stmt, author);
    line->time = (uint64_t)sqlite3_column_int64(stmt, author + 1);
    return copy_text(stmt, author + 2, line->name, sizeof(line->name)) &&
           copy_text(stmt, author + 3, line->text, sizeof(line->text));
}

/**
 * @brief Consume a bound query, finalizing it on every path.
 * @param[in] stmt Owned statement. The first column is the row ID in retrieval order.
 * @param[in] bound Whether every required binding succeeded.
 * @param[in] kind Select the room, conference line or TOPIC column layout.
 * @param[in,out] reply Initially empty. The caller clears partial rows on failure.
 * @return CONFERENCE_OK for a complete page or CONFERENCE_STORAGE on failure.
 * @note Lookahead only signals continuation. Room IDs never become read positions.
 */
static ConferenceStatus read_page(sqlite3_stmt *stmt, int bound, PageKind kind,
                                  ConferenceReply *reply) {
    if (!bound) {
        return finish_read(stmt, SQLITE_ERROR);
    }
    uint32_t last = 0;
    int result;
    for (;;) {
        result = sqlite3_step(stmt);
        if (result != SQLITE_ROW) {
            break;
        }
        if (reply->count == CONFERENCE_PAGE) {
            reply->next = last;
            break;
        }
        last = (uint32_t)sqlite3_column_int64(stmt, 0);
        if (!copy_page_row(stmt, kind, last, reply)) {
            result = SQLITE_CORRUPT;
            break;
        }
        reply->count++;
    }
    if (kind != ROOM_PAGE) {
        reply->position = last;
    }
    return finish_read(stmt, result);
}

static ConferenceStatus list_rooms(sqlite3 *db, uint32_t cursor, ConferenceReply *reply) {
    sqlite3_stmt *stmt = prepare_statement(
        db, "SELECT id,title FROM conference_rooms WHERE id>? ORDER BY id LIMIT 9");
    if (!stmt) {
        return CONFERENCE_STORAGE;
    }
    int bound = sqlite3_bind_int64(stmt, 1, cursor) == SQLITE_OK;
    return read_page(stmt, bound, ROOM_PAGE, reply);
}

static ConferenceStatus room_exists(sqlite3 *db, uint32_t room) {
    sqlite3_stmt *stmt = prepare_statement(db, "SELECT id FROM conference_rooms WHERE id=?");
    if (!stmt) {
        return CONFERENCE_STORAGE;
    }
    int result = sqlite3_bind_int64(stmt, 1, room);
    if (result == SQLITE_OK) {
        result = sqlite3_step(stmt);
    }
    return finish_lookup(stmt, result);
}

/* Listing and advancing a marker use the same member, cursor and room.
 * Room zero covers all rooms. The caller owns the statement on failure. */
static int bind_room_range(sqlite3_stmt *stmt, uint32_t user, const ConferenceRequest *request) {
    return sqlite3_bind_int64(stmt, 1, user) == SQLITE_OK &&
           sqlite3_bind_int64(stmt, 2, request->cursor) == SQLITE_OK &&
           sqlite3_bind_int64(stmt, 3, request->room) == SQLITE_OK;
}

static ConferenceStatus list_lines(sqlite3 *db, uint32_t user, const ConferenceRequest *request,
                                   ConferenceReply *reply) {
    sqlite3_stmt *stmt = prepare_statement(
        db, "SELECT l.id,l.room,l.user,l.stamp,l.name,l.body FROM conference_lines l"
            " LEFT JOIN conference_read r ON r.user=?1 AND r.room=l.room"
            " WHERE l.id>?2 AND (?3=0 OR l.room=?3) AND (?4=0 OR l.id>coalesce(r.through,0))"
            " ORDER BY l.id LIMIT 9");
    if (!stmt) {
        return CONFERENCE_STORAGE;
    }
    int bound = bind_room_range(stmt, user, request) &&
                sqlite3_bind_int(stmt, 4, request->action == CONFERENCE_UNREAD) == SQLITE_OK;
    return read_page(stmt, bound, LINE_PAGE, reply);
}

/**
 * @brief Insert a public line without changing read markers.
 * @note Room posts check the resolved name before the body. TOPIC checks the body first.
 * Only TOPIC treats a completed insert with no changed row as a missing target.
 */
static ConferenceStatus post_line(sqlite3 *db, uint32_t user, const ConferenceIdentity *who,
                                  const ConferenceRequest *request, ConferenceReply *reply) {
    const int topic = request->action == TOPIC_POST;
    if (!topic && !safe_text(who->name, 80)) {
        return CONFERENCE_STORAGE;
    }
    if (!safe_text(request->text, CONFERENCE_TEXT)) {
        return CONFERENCE_INVALID;
    }
    time_t stamp = time(NULL);
    if (stamp < 0 || (topic && !safe_text(who->name, 80))) {
        return CONFERENCE_STORAGE;
    }
    const char *sql =
        topic ? "INSERT INTO topic_lines(user,name,stamp,body) VALUES(?,?,?,?)"
              : "INSERT INTO conference_lines(room,user,name,stamp,body) VALUES(?,?,?,?,?)";
    sqlite3_stmt *stmt = prepare_statement(db, sql);
    if (!stmt) {
        return CONFERENCE_STORAGE;
    }
    const int author = topic ? 1 : 2;
    int bound = (topic || sqlite3_bind_int64(stmt, 1, request->room) == SQLITE_OK) &&
                sqlite3_bind_int64(stmt, author, user) == SQLITE_OK &&
                sqlite3_bind_text(stmt, author + 1, who->name, -1, SQLITE_STATIC) == SQLITE_OK &&
                sqlite3_bind_int64(stmt, author + 2, (sqlite3_int64)stamp) == SQLITE_OK &&
                sqlite3_bind_text(stmt, author + 3, request->text, -1, SQLITE_STATIC) == SQLITE_OK;
    if (finish_write(stmt, bound) != CONFERENCE_OK) {
        return CONFERENCE_STORAGE;
    }
    if (topic && !sqlite3_changes(db)) {
        return CONFERENCE_MISSING;
    }
    reply->position = (uint32_t)sqlite3_last_insert_rowid(db);
    return CONFERENCE_OK;
}

/* Both lookups select by a member or line ID followed by the room.
 * Leave the row available until the caller consumes and finalizes it. */
static int step_room_lookup(sqlite3_stmt *stmt, uint32_t id, uint32_t room) {
    if (sqlite3_bind_int64(stmt, 1, id) != SQLITE_OK ||
        sqlite3_bind_int64(stmt, 2, room) != SQLITE_OK) {
        return SQLITE_ERROR;
    }
    return sqlite3_step(stmt);
}

static ConferenceStatus read_position(sqlite3 *db, uint32_t user, uint32_t room,
                                      ConferenceReply *reply) {
    sqlite3_stmt *stmt =
        prepare_statement(db, "SELECT through FROM conference_read WHERE user=? AND room=?");
    if (!stmt) {
        return CONFERENCE_STORAGE;
    }
    int result = step_room_lookup(stmt, user, room);
    if (result == SQLITE_ROW) {
        reply->position = (uint32_t)sqlite3_column_int64(stmt, 0);
    }
    return finish_read(stmt, result);
}

static ConferenceStatus mark_seen(sqlite3 *db, uint32_t user, const ConferenceRequest *request,
                                  ConferenceReply *reply) {
    if (!request->cursor) {
        return CONFERENCE_INVALID;
    }
    sqlite3_stmt *stmt =
        prepare_statement(db, "SELECT 1 FROM conference_lines WHERE id=?1 AND (?2=0 OR room=?2)");
    if (!stmt) {
        return CONFERENCE_STORAGE;
    }
    int result = step_room_lookup(stmt, request->cursor, request->room);
    ConferenceStatus status = finish_lookup(stmt, result);
    if (status != CONFERENCE_OK) {
        return status;
    }

    /* A single statement marks the delivered interval across every requested room.
     * An older connection never rolls back a more recent marker. */
    stmt = prepare_statement(
        db,
        "INSERT INTO conference_read(user,room,through)"
        " SELECT ?1,room,max(id) FROM conference_lines WHERE id<=?2 AND (?3=0 OR room=?3) GROUP BY room"
        " ON CONFLICT(user,room) DO UPDATE SET through=max(through,excluded.through)");
    if (!stmt) {
        return CONFERENCE_STORAGE;
    }
    int bound = bind_room_range(stmt, user, request);
    if (finish_write(stmt, bound) != CONFERENCE_OK) {
        return CONFERENCE_STORAGE;
    }
    if (request->room) {
        return read_position(db, user, request->room, reply);
    }
    reply->position = request->cursor;
    return CONFERENCE_OK;
}

static ConferenceStatus create_room(sqlite3 *db, const ConferenceIdentity *who,
                                    const ConferenceRequest *request) {
    if (!who->administrator) {
        return CONFERENCE_DENIED;
    }
    if (!safe_text(request->text, 80)) {
        return CONFERENCE_INVALID;
    }
    sqlite3_stmt *stmt = prepare_statement(
        db, "INSERT INTO conference_rooms(id,title) VALUES(?,?) ON CONFLICT(id) DO NOTHING");
    if (!stmt) {
        return CONFERENCE_STORAGE;
    }
    int bound = sqlite3_bind_int64(stmt, 1, request->room) == SQLITE_OK &&
                sqlite3_bind_text(stmt, 2, request->text, -1, SQLITE_STATIC) == SQLITE_OK;
    if (finish_write(stmt, bound) != CONFERENCE_OK) {
        return CONFERENCE_STORAGE;
    }
    return sqlite3_changes(db) ? CONFERENCE_OK : CONFERENCE_EXISTS;
}

static ConferenceStatus topic_list(sqlite3 *db, uint32_t user, const ConferenceRequest *request,
                                   ConferenceReply *reply) {
    int reverse = request->action == TOPIC_REVERSE;
    sqlite3_stmt *stmt = prepare_statement(
        db,
        reverse
            ? "SELECT id,user,stamp,name,body FROM topic_lines WHERE deleted=0 AND (?2=0 OR id<?2) ORDER BY id DESC LIMIT 9"
            : "SELECT id,user,stamp,name,body FROM topic_lines WHERE deleted=0 AND id>?2"
              " AND (?3=0 OR id>coalesce((SELECT through FROM topic_read WHERE user=?1),0)) ORDER BY id LIMIT 9");
    if (!stmt) {
        return CONFERENCE_STORAGE;
    }
    int bound = sqlite3_bind_int64(stmt, 2, request->cursor) == SQLITE_OK;
    if (!reverse) {
        bound = bound && sqlite3_bind_int64(stmt, 1, user) == SQLITE_OK &&
                sqlite3_bind_int(stmt, 3, request->action == TOPIC_UNREAD) == SQLITE_OK;
    }
    return read_page(stmt, bound, TOPIC_PAGE, reply);
}

/* Both operations require an existing ID. A new post has no such requirement. */
static ConferenceStatus update_topic(sqlite3 *db, uint32_t user, const ConferenceIdentity *who,
                                     const ConferenceRequest *request, ConferenceReply *reply) {
    if (!request->cursor) {
        return CONFERENCE_INVALID;
    }
    sqlite3_stmt *stmt = NULL;
    int bound;
    switch (request->action) {
    case TOPIC_DELETE:
        /* Retain IDs for monotonic markers and snapshot restores. */
        stmt = prepare_statement(
            db,
            "UPDATE topic_lines SET deleted=1,name='',body='' WHERE id=? AND deleted=0 AND (user=? OR ?=1)");
        bound = stmt && sqlite3_bind_int64(stmt, 1, request->cursor) == SQLITE_OK &&
                sqlite3_bind_int64(stmt, 2, user) == SQLITE_OK &&
                sqlite3_bind_int(stmt, 3, who->administrator) == SQLITE_OK;
        break;
    case TOPIC_SEEN:
        stmt = prepare_statement(
            db, "INSERT INTO topic_read SELECT ?1,id FROM topic_lines WHERE id=?2"
                " ON CONFLICT(user) DO UPDATE SET through=max(through,excluded.through)");
        bound = stmt && sqlite3_bind_int64(stmt, 1, user) == SQLITE_OK &&
                sqlite3_bind_int64(stmt, 2, request->cursor) == SQLITE_OK;
        break;
    default:
        return CONFERENCE_INVALID;
    }
    if (finish_write(stmt, bound) != CONFERENCE_OK) {
        return CONFERENCE_STORAGE;
    }
    if (!sqlite3_changes(db)) {
        return CONFERENCE_MISSING;
    }
    reply->position = request->cursor;
    return CONFERENCE_OK;
}

static int valid_room_request(const ConferenceRequest *request) {
    if (!request || request->action < CONFERENCE_LIST || request->action > CONFERENCE_CREATE ||
        request->room > CONFERENCE_ROOMS || request->cursor > CONFERENCE_LAST_ID) {
        return 0;
    }
    return request->room || request->action == CONFERENCE_LIST ||
           request->action == CONFERENCE_UNREAD || request->action == CONFERENCE_SEEN;
}

/* TOPIC uses its own timeline and read marker, always with room zero. */
static ConferenceStatus dispatch_topic(sqlite3 *db, uint32_t user, const ConferenceIdentity *who,
                                       const ConferenceRequest *request, ConferenceReply *reply) {
    if (request->room || request->cursor > CONFERENCE_LAST_ID) {
        return CONFERENCE_INVALID;
    }
    if (request->action <= TOPIC_REVERSE) {
        return topic_list(db, user, request, reply);
    }
    if (request->action == TOPIC_POST) {
        return post_line(db, user, who, request, reply);
    }
    return update_topic(db, user, who, request, reply);
}

/* Listing and creating rooms do not require an existing room. Only check
 * for one after those operations and the room-zero rules are resolved. */
static ConferenceStatus dispatch_room(sqlite3 *db, uint32_t user, const ConferenceIdentity *who,
                                      const ConferenceRequest *request, ConferenceReply *reply) {
    if (!valid_room_request(request)) {
        return CONFERENCE_INVALID;
    }
    reply->room = request->room;
    if (request->action == CONFERENCE_LIST) {
        return list_rooms(db, request->cursor, reply);
    }
    if (request->action == CONFERENCE_CREATE) {
        return create_room(db, who, request);
    }
    if (request->room) {
        ConferenceStatus status = room_exists(db, request->room);
        if (status != CONFERENCE_OK) {
            return status;
        }
    }
    switch (request->action) {
    case CONFERENCE_HISTORY:
    case CONFERENCE_UNREAD:
        return list_lines(db, user, request, reply);
    case CONFERENCE_POSITION:
        return read_position(db, user, request->room, reply);
    case CONFERENCE_SEEN:
        return mark_seen(db, user, request, reply);
    case CONFERENCE_POST:
        return post_line(db, user, who, request, reply);
    default:
        return CONFERENCE_INVALID;
    }
}

/** @brief Resolve the current actor before validating a request or disclosing storage state. */
static ConferenceStatus dispatch(sqlite3 *db, ConferenceResolve resolve, void *context,
                                 const ConferenceActor *actor, const ConferenceRequest *request,
                                 ConferenceReply *reply) {
    if (!actor || !actor->user) {
        return CONFERENCE_LOGIN;
    }
    if (!actor->session || actor->slot < 0 || !resolve) {
        return CONFERENCE_EXPIRED;
    }
    ConferenceIdentity who = {0};
    ConferenceStatus status = resolve(context, actor, &who);
    if (status != CONFERENCE_OK) {
        return status;
    }
    if (who.guest) {
        return CONFERENCE_DENIED;
    }
    if (!db) {
        return CONFERENCE_STORAGE;
    }
    if (request && request->action >= TOPIC_HISTORY && request->action <= TOPIC_SEEN) {
        return dispatch_topic(db, actor->user, &who, request, reply);
    }
    return dispatch_room(db, actor->user, &who, request, reply);
}

ConferenceStatus conference_run(sqlite3 *db, ConferenceResolve resolve, void *context,
                                const ConferenceActor *actor, const ConferenceRequest *request,
                                ConferenceReply *reply) {
    memset(reply, 0, sizeof(*reply));
    ConferenceStatus status = dispatch(db, resolve, context, actor, request, reply);
    if (status != CONFERENCE_OK) {
        memset(reply, 0, sizeof(*reply));
    }
    if (request) {
        reply->action = request->action;
    }
    reply->status = status;
    return status;
}
