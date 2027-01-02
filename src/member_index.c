#define _POSIX_C_SOURCE 200809L
#include "member_index.h"
#include "db_index.h"

static DbIndex account_db, seen_db;
static DbIndex *const member_indexes[] = {&account_db, &seen_db};
enum { MEMBER_INDEX_COUNT = sizeof(member_indexes) / sizeof(member_indexes[0]) };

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

typedef enum { NAME_FIND, NAME_REMEMBER, NAME_STATEMENTS } NameOperation;
static sqlite3_stmt *name_statements[NAME_STATEMENTS];

static sqlite3_stmt *name_query(NameOperation operation, const char *name) {
    static const char *const sql[NAME_STATEMENTS] = {
        [NAME_FIND] = "SELECT id FROM names WHERE name=?",
        [NAME_REMEMBER] = "INSERT INTO names VALUES(?,?)",
    };
    sqlite3_stmt *q =
        db_statement_prepare(&account_db, &name_statements[operation], sql[operation]);
    if (sqlite3_bind_text(q, 1, name, -1, SQLITE_STATIC) != SQLITE_OK) {
        db_die(&account_db);
    }
    return q;
}

uint32_t member_index_find(const char *name) {
    if (!account_db.sql) {
        return 0;
    }
    sqlite3_stmt *q = name_query(NAME_FIND, name);
    int rc = sqlite3_step(q);
    uint32_t id = rc == SQLITE_ROW ? (uint32_t)sqlite3_column_int(q, 0) : 0;
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) {
        db_die(&account_db);
    }
    db_statement_reset(&account_db, q);
    return id;
}

void member_index_remember(const char *name, uint32_t id) {
    sqlite3_stmt *q = name_query(NAME_REMEMBER, name);
    if (sqlite3_bind_int(q, 2, (int)id) != SQLITE_OK || sqlite3_step(q) != SQLITE_DONE) {
        db_die(&account_db);
    }
    db_statement_reset(&account_db, q);
}

/** Both checkpoints must describe this journal and agree on member metadata. */
int member_index_open(const char *path, int fd, uint32_t *count, int *profile_required) {
    db_open_cached(&account_db, path, "accounts-index", sizeof(User));
    db_open_cached(&seen_db, path, "read-index", SEEN_PAGE_BYTES);
    uint32_t meta[2];
    DbCheckpointSignature signature = db_checkpoint_signature(&fd, 1);
    if (db_checkpoint_load_group(member_indexes, MEMBER_INDEX_COUNT, &signature, meta,
                                 sizeof(meta))) {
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
    DbCheckpointSignature signature = db_checkpoint_signature(&fd, 1);
    db_checkpoint_store_group(member_indexes, MEMBER_INDEX_COUNT, &signature, meta, sizeof(meta));
}

void member_index_close(void) {
    db_statements_finalize(&account_db, name_statements, NAME_STATEMENTS);
    db_close(&account_db);
    db_close(&seen_db);
}

void member_index_discard(void) {
    db_statements_finalize(&account_db, name_statements, NAME_STATEMENTS);
    db_discard(&account_db);
    db_discard(&seen_db);
}
