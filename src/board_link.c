#define _POSIX_C_SOURCE 200809L
#include "board.h"
#include "board_feature_store.h"
#include "board_index.h"
#include "board_store.h"
#include "article_repository.h"
#include "catalog.h"
#include "extras.h"
#include "link_repository.h"
#include "link_schema.h"
#include "members.h"
#include "storage_health.h"
#include <stdio.h>
#include <string.h>

/* Provenance, not the displayed author or current board, decides who may
 * originate a withdrawal. Include unfinished intents and fail closed. */
int article_repository_imported(uint32_t id) {
    sqlite3_stmt *s = feature_key_stmt("SELECT 1 FROM link_articles WHERE local_id=?", id);
    if (!s) {
        link_repository_fail();
        return -1;
    }
    int rc = sqlite3_step(s);
    sqlite3_finalize(s);
    if (rc == SQLITE_ROW) {
        return 1;
    }
    if (rc == SQLITE_DONE) {
        return 0;
    }
    link_repository_fail();
    return -1;
}

/* Local connector account + explicit board allowlist. Peer signatures are
 * checked by the separate link service; public Telnet never trusts an origin
 * string as authentication. This path always runs in the board owner thread. */
static uint32_t link_users[CATALOG_MAX + 1];

int board_link_enabled(uint32_t board, uint32_t user) {
    return board && board <= CATALOG_MAX && user && link_users[board] == user;
}

int board_link_config(const char *path) {
    memset(link_users, 0, sizeof(link_users));
    FILE *f = fopen(path, "r");
    if (!f) {
        return 0;
    }
    char line[256];
    int ok = 1;
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') {
            continue;
        }
        unsigned board;
        unsigned user;
        char extra;
        if (sscanf(line, "%u %u %c", &board, &user, &extra) != 2 || !board || board > CATALOG_MAX ||
            !user || user > MEMBER_MAX || link_users[board]) {
            ok = 0;
            break;
        }
        link_users[board] = user;
    }
    if (ferror(f)) {
        ok = 0;
    }
    fclose(f);
    return ok;
}

/* Own every field needed after the read cursor is reset. The worker applies
 * one intent at a time, including during startup before requests are accepted. */
typedef struct {
    uint32_t id;
    uint32_t actor;
    uint32_t board;
    uint32_t parent;
    uint64_t created;
    char kind[2];
    char title[81];
    char alias[33];
    char hash[65];
} PendingImport;

/** Return SQLITE_ROW for a copied intent, SQLITE_DONE for a clean end, or
 * an error. Release the read cursor before writes to either store. */
static int next_pending(sqlite3_stmt *s, PendingImport *pending) {
    int rc = sqlite3_step(s);
    if (rc == SQLITE_ROW) {
        pending->id = (uint32_t)sqlite3_column_int64(s, 0);
        pending->actor = (uint32_t)sqlite3_column_int64(s, 3);
        pending->board = (uint32_t)sqlite3_column_int64(s, 4);
        pending->parent = (uint32_t)sqlite3_column_int64(s, 5);
        pending->created = (uint64_t)sqlite3_column_int64(s, 6);
        snprintf(pending->kind, sizeof(pending->kind), "%s", sqlite3_column_text(s, 1));
        snprintf(pending->title, sizeof(pending->title), "%s", sqlite3_column_text(s, 2));
        snprintf(pending->alias, sizeof(pending->alias), "%s", sqlite3_column_text(s, 7));
        snprintf(pending->hash, sizeof(pending->hash), "%s", sqlite3_column_text(s, 8));
    }
    return sqlite3_reset(s) == SQLITE_OK ? rc : SQLITE_ERROR;
}

/** Only the next unappended article can be discarded. */
static int discard_pending(uint32_t id) {
    sqlite3_stmt *s = feature_key_stmt("DELETE FROM link_articles WHERE local_id=? AND done=0", id);
    if (!s) {
        return 0;
    }
    int ok = sqlite3_step(s) == SQLITE_DONE;
    sqlite3_finalize(s);
    return ok;
}

/** Checkpoints may replace the title only after matching the original body. */
static int restore_title(const PendingImport *pending) {
    uint32_t id = pending->id;
    if (*pending->kind == 'C' && board_store_matches(id, pending->parent, pending->created,
                                                     pending->alias, NULL, pending->hash) != 1) {
        return 0;
    }
    if (extras_removed(id)) {
        return 0;
    }
    if (strcmp(board_index_article(id)->title, pending->title)) {
        if (!extras_set('T', id, pending->actor, pending->title)) {
            return 0;
        }
        article_repository_title_changed(id, pending->title);
    }
    return 1;
}

static int replay_existing(const PendingImport *pending) {
    uint32_t id = pending->id;
    if (!id || !link_repository_on_board(id, pending->board)) {
        return 0;
    }
    switch (*pending->kind) {
    case 'P':
        return board_store_matches(id, pending->parent, pending->created, pending->alias,
                                   pending->title, pending->hash) == 1;
    case 'C':
    case 'T':
        return restore_title(pending);
    case 'D':
    case 'W':
        return extras_removed(id) || extras_set('D', id, pending->actor, "");
    default:
        return 0;
    }
}

/** Reuse the receipt writer for this pass. Do not prepare it before
 * the article has been checked and any journal writes have succeeded. */
static int recover_one(const PendingImport *pending, sqlite3_stmt **receipt) {
    uint32_t count = article_repository_count();
    if (pending->id > count) {
        /* The intent for the next article may predate its append. Leave
         * unrelated gaps untouched and stop rather than accepting a later ID. */
        if (!strchr("PCW", *pending->kind) || pending->id != count + 1) {
            return 0;
        }
        return discard_pending(pending->id);
    }
    if (!replay_existing(pending)) {
        return 0;
    }
    if (!*receipt) {
        *receipt = feature_stmt("UPDATE link_articles SET done=1 WHERE local_id=?");
    }
    if (!*receipt || sqlite3_bind_int64(*receipt, 1, pending->id) != SQLITE_OK) {
        return 0;
    }
    int rc = sqlite3_step(*receipt);
    return sqlite3_reset(*receipt) == SQLITE_OK && rc == SQLITE_DONE;
}

int link_repository_recover(void) {
    sqlite3_stmt *reader =
        feature_stmt("SELECT local_id,kind,title,actor,board,parent,created,alias,body_hash "
                     "FROM link_articles WHERE done=0 ORDER BY local_id LIMIT 1");
    if (!reader) {
        return 0;
    }
    sqlite3_stmt *receipt = NULL;
    PendingImport pending;
    int rc = next_pending(reader, &pending);
    while (rc == SQLITE_ROW) {
        if (!recover_one(&pending, &receipt)) {
            break;
        }
        rc = next_pending(reader, &pending);
    }
    sqlite3_finalize(receipt);
    sqlite3_finalize(reader);
    return rc == SQLITE_DONE;
}

int link_repository_open(void) {
    for (uint32_t b = 1; b <= CATALOG_MAX; b++) {
        if (link_users[b] && (!catalog_exists(b) || !members_name(link_users[b]))) {
            return 0;
        }
    }
    return feature_exec(LINK_ARTICLES_SCHEMA) && link_repository_recover();
}

LinkOutcome link_repository_health(void) {
    switch (storage_health()) {
    case STORAGE_READY:
        return LINK_OK;
    case STORAGE_EXTRAS_FAILURE:
        return LINK_EXTRAS_STORAGE;
    case STORAGE_MEMBER_FAILURE:
        return LINK_MEMBER_STORAGE;
    case STORAGE_BOARD_FAILURE:
    default:
        return LINK_BOARD_STORAGE;
    }
}

int link_repository_enabled(uint32_t board, uint32_t user) {
    return board_link_enabled(board, user);
}

int link_repository_on_board(uint32_t id, uint32_t board) {
    return board && board_index_board_of(id) == board;
}

int link_repository_removed(uint32_t id) {
    return extras_removed(id);
}

int link_repository_next(uint32_t board, uint32_t start, LinkItem *out) {
    uint32_t id = start;
    uint32_t count = article_repository_count();
    while (id <= count && !link_repository_on_board(id, board)) {
        id++;
    }
    if (id > count) {
        return 0;
    }
    const Article *a = board_index_article(id);
    out->id = id;
    out->parent = a->parent;
    out->created = a->created;
    out->state = extras_removed(id)                   ? LINK_WITHDRAWN
                 : article_repository_unavailable(id) ? LINK_HIDDEN
                                                      : LINK_LIVE;
    snprintf(out->author, sizeof(out->author), "%s", a->author);
    snprintf(out->title, sizeof(out->title), "%s", a->title);
    strcpy(out->origin, "-");
    strcpy(out->key, "-");
    out->revision = 0;
    sqlite3_stmt *s = feature_key_stmt(
        "SELECT origin,article,revision FROM link_articles WHERE local_id=? AND done=1", id);
    if (!s) {
        return -1;
    }
    int rc = sqlite3_step(s);
    if (rc == SQLITE_ROW) {
        snprintf(out->origin, sizeof(out->origin), "%s", sqlite3_column_text(s, 0));
        snprintf(out->key, sizeof(out->key), "%s", sqlite3_column_text(s, 1));
        out->revision = (uint32_t)sqlite3_column_int64(s, 2);
    }
    sqlite3_finalize(s);
    return (rc != SQLITE_ROW && rc != SQLITE_DONE) || board_store_read_failed() ? -1 : 1;
}

/** Both lookup and intent use the same (board, origin, article) identity.
 * The caller owns the statement and keeps both strings alive until finalization. */
static sqlite3_stmt *mapping_stmt(const char *sql, uint32_t board, const char *origin,
                                  const char *key) {
    sqlite3_stmt *s = feature_key_stmt(sql, board);
    if (!s) {
        return NULL;
    }
    if (sqlite3_bind_text(s, 2, origin, -1, SQLITE_STATIC) != SQLITE_OK ||
        sqlite3_bind_text(s, 3, key, -1, SQLITE_STATIC) != SQLITE_OK) {
        sqlite3_finalize(s);
        return NULL;
    }
    return s;
}

int link_repository_lookup(uint32_t board, const char *origin, const char *key, LinkReference *out,
                           int *done) {
    const char *sql =
        "SELECT local_id,revision,done FROM link_articles WHERE board=? AND origin=? AND article=?";
    sqlite3_stmt *s = mapping_stmt(sql, board, origin, key);
    if (!s) {
        return 0;
    }
    int rc = sqlite3_step(s);
    if (rc == SQLITE_ROW) {
        out->id = (uint32_t)sqlite3_column_int64(s, 0);
        out->revision = (uint32_t)sqlite3_column_int64(s, 1);
        *done = sqlite3_column_int(s, 2);
    }
    sqlite3_finalize(s);
    return rc == SQLITE_ROW || rc == SQLITE_DONE;
}

int link_repository_intent(const LinkActor *actor, const LinkEvent *event, uint32_t id,
                           const char *alias, const char *hash) {
    const char *sql = "INSERT INTO link_articles VALUES(?,?,?,?,?,?,?,?,?,?,?,?,0,?) "
                      "ON CONFLICT(board,origin,article) DO UPDATE SET revision=excluded.revision,"
                      "kind=excluded.kind,title=excluded.title,done=0,actor=excluded.actor";
    sqlite3_stmt *s = mapping_stmt(sql, event->board, event->origin, event->key);
    if (!s) {
        return 0;
    }
    char kind[2] = {event->kind, 0};
    int ok = sqlite3_bind_int64(s, 4, id) == SQLITE_OK &&
             sqlite3_bind_int64(s, 5, event->revision) == SQLITE_OK &&
             sqlite3_bind_text(s, 6, kind, -1, SQLITE_STATIC) == SQLITE_OK &&
             sqlite3_bind_text(s, 7, event->author, -1, SQLITE_STATIC) == SQLITE_OK &&
             sqlite3_bind_text(s, 8, alias, -1, SQLITE_STATIC) == SQLITE_OK &&
             sqlite3_bind_int64(s, 9, (sqlite3_int64)event->created) == SQLITE_OK &&
             sqlite3_bind_int64(s, 10, event->parent) == SQLITE_OK &&
             sqlite3_bind_text(s, 11, event->title, -1, SQLITE_STATIC) == SQLITE_OK &&
             sqlite3_bind_text(s, 12, hash, -1, SQLITE_STATIC) == SQLITE_OK &&
             sqlite3_bind_int64(s, 13, actor->user) == SQLITE_OK && sqlite3_step(s) == SQLITE_DONE;
    sqlite3_finalize(s);
    return ok;
}
