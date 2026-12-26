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
    sqlite3_stmt *s = feature_stmt("SELECT 1 FROM link_articles WHERE local_id=?");
    if (!s) {
        link_repository_fail();
        return -1;
    }
    sqlite3_bind_int64(s, 1, id);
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

/* Own every field needed after the SELECT is finalized. The worker applies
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
 * an error. Never keep a read statement open across writes to either store. */
static int next_pending(PendingImport *pending) {
    sqlite3_stmt *s =
        feature_stmt("SELECT local_id,kind,title,actor,board,parent,created,alias,body_hash "
                     "FROM link_articles WHERE done=0 ORDER BY local_id LIMIT 1");
    if (!s) {
        return SQLITE_ERROR;
    }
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
    sqlite3_finalize(s);
    return rc;
}

static int update_pending(const char *sql, uint32_t id) {
    sqlite3_stmt *s = feature_stmt(sql);
    if (!s) {
        return 0;
    }
    sqlite3_bind_int64(s, 1, id);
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

static int recover_one(const PendingImport *pending) {
    uint32_t count = article_repository_count();
    if (pending->id > count) {
        /* The intent for the next article may predate its append. Leave
         * unrelated gaps untouched and stop rather than accepting a later ID. */
        if (!strchr("PCW", *pending->kind) || pending->id != count + 1) {
            return 0;
        }
        return update_pending("DELETE FROM link_articles WHERE local_id=? AND done=0", pending->id);
    }
    return replay_existing(pending) &&
           update_pending("UPDATE link_articles SET done=1 WHERE local_id=?", pending->id);
}

int link_repository_recover(void) {
    PendingImport pending;
    int rc;
    while ((rc = next_pending(&pending)) == SQLITE_ROW) {
        if (!recover_one(&pending)) {
            return 0;
        }
    }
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
    sqlite3_stmt *s = feature_stmt(
        "SELECT origin,article,revision FROM link_articles WHERE local_id=? AND done=1");
    if (!s) {
        return -1;
    }
    sqlite3_bind_int64(s, 1, id);
    int rc = sqlite3_step(s);
    if (rc == SQLITE_ROW) {
        snprintf(out->origin, sizeof(out->origin), "%s", sqlite3_column_text(s, 0));
        snprintf(out->key, sizeof(out->key), "%s", sqlite3_column_text(s, 1));
        out->revision = (uint32_t)sqlite3_column_int64(s, 2);
    }
    sqlite3_finalize(s);
    return (rc != SQLITE_ROW && rc != SQLITE_DONE) || board_store_read_failed() ? -1 : 1;
}

int link_repository_lookup(uint32_t board, const char *origin, const char *key, LinkReference *out,
                           int *done) {
    sqlite3_stmt *s = feature_stmt(
        "SELECT local_id,revision,done FROM link_articles WHERE board=? AND origin=? AND article=?");
    if (!s) {
        return 0;
    }
    sqlite3_bind_int64(s, 1, board);
    sqlite3_bind_text(s, 2, origin, -1, SQLITE_STATIC);
    sqlite3_bind_text(s, 3, key, -1, SQLITE_STATIC);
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
    sqlite3_stmt *s =
        feature_stmt("INSERT INTO link_articles VALUES(?,?,?,?,?,?,?,?,?,?,?,?,0,?) "
                     "ON CONFLICT(board,origin,article) DO UPDATE SET revision=excluded.revision,"
                     "kind=excluded.kind,title=excluded.title,done=0,actor=excluded.actor");
    if (!s) {
        return 0;
    }
    char kind[2] = {event->kind, 0};
    sqlite3_bind_int64(s, 1, event->board);
    sqlite3_bind_text(s, 2, event->origin, -1, SQLITE_STATIC);
    sqlite3_bind_text(s, 3, event->key, -1, SQLITE_STATIC);
    sqlite3_bind_int64(s, 4, id);
    sqlite3_bind_int64(s, 5, event->revision);
    sqlite3_bind_text(s, 6, kind, -1, SQLITE_STATIC);
    sqlite3_bind_text(s, 7, event->author, -1, SQLITE_STATIC);
    sqlite3_bind_text(s, 8, alias, -1, SQLITE_STATIC);
    sqlite3_bind_int64(s, 9, (sqlite3_int64)event->created);
    sqlite3_bind_int64(s, 10, event->parent);
    sqlite3_bind_text(s, 11, event->title, -1, SQLITE_STATIC);
    sqlite3_bind_text(s, 12, hash, -1, SQLITE_STATIC);
    sqlite3_bind_int64(s, 13, actor->user);
    int ok = sqlite3_step(s) == SQLITE_DONE;
    sqlite3_finalize(s);
    return ok;
}
