#define _POSIX_C_SOURCE 200809L
#include "member_index.h"
#include "db_index.h"

static DbIndex account_db, seen_db;

User *member_index_user(uint64_t slot) {
    return db_at(&account_db, slot);
}

unsigned char *member_index_page(uint32_t id, uint32_t article) {
    return db_at(&seen_db, ((uint64_t)id << 32) | (article / SEEN_PAGE_ARTICLES));
}

int member_index_read_draft(int fd, const DraftIndex *draft, char *body, size_t capacity) {
    return memchr(draft->title, 0, sizeof(draft->title)) &&
           (!draft->board || db_read_text(fd, draft->offset, draft->length, body, capacity));
}

static sqlite3_stmt *name_query(const char *sql, const char *name) {
    sqlite3_stmt *q = NULL;
    if (sqlite3_prepare_v2(account_db.sql, sql, -1, &q, NULL) != SQLITE_OK) {
        db_die(&account_db);
    }
    sqlite3_bind_text(q, 1, name, -1, SQLITE_STATIC);
    return q;
}

uint32_t member_index_find(const char *name) {
    if (!account_db.sql) {
        return 0;
    }
    sqlite3_stmt *q = name_query("SELECT id FROM names WHERE name=?", name);
    int rc = sqlite3_step(q);
    uint32_t id = rc == SQLITE_ROW ? (uint32_t)sqlite3_column_int(q, 0) : 0;
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) {
        db_die(&account_db);
    }
    sqlite3_finalize(q);
    return id;
}

void member_index_remember(const char *name, uint32_t id) {
    sqlite3_stmt *q = name_query("INSERT INTO names VALUES(?,?)", name);
    sqlite3_bind_int(q, 2, (int)id);
    if (sqlite3_step(q) != SQLITE_DONE) {
        db_die(&account_db);
    }
    sqlite3_finalize(q);
}

/** Both checkpoints must describe this journal and agree on member metadata. */
int member_index_open(const char *path, int fd, uint32_t *count, int *profile_required) {
    db_open_cached(&account_db, path, "accounts-index", sizeof(User));
    db_open_cached(&seen_db, path, "read-index", SEEN_PAGE_BYTES);
    uint32_t meta[2], other[2];
    if (db_cache_load(&account_db, &fd, 1, meta, sizeof(meta)) &&
        db_cache_load(&seen_db, &fd, 1, other, sizeof(other)) &&
        !memcmp(meta, other, sizeof(meta))) {
        *count = meta[0];
        *profile_required = (int)meta[1];
        return 1;
    }
    db_reset(&account_db);
    db_reset(&seen_db);
    db_exec(
        &account_db,
        "DROP TABLE IF EXISTS names;CREATE TABLE names(name TEXT PRIMARY KEY,id INTEGER UNIQUE);");
    return 0;
}

void member_index_checkpoint(int fd, uint32_t count, int profile_required) {
    uint32_t meta[] = {count, (uint32_t)profile_required};
    db_cache_store(&account_db, &fd, 1, meta, sizeof(meta));
    db_cache_store(&seen_db, &fd, 1, meta, sizeof(meta));
}

void member_index_close(void) {
    db_close(&account_db);
    db_close(&seen_db);
}
