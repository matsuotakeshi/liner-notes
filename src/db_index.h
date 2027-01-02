#include "storage_sqlite.h"
#ifndef LN_DB_INDEX_H
#define LN_DB_INDEX_H
/** @file
 * @brief Rebuildable SQLite working indexes. Durable journals remain authoritative.
 *
 * Each cache has one owner. Borrowed cells expire on eviction, reset or release.
 * Index errors fail closed; no fall back to incomplete authorization state. */
#include <sqlite3.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <openssl/evp.h>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif
#define DB_CELLS 128 /**< Number of resident slots in each cache. */
#ifndef _WIN32
#include <sys/stat.h>
#endif
/** @brief One replaceable cache entry. */
typedef struct {
    uint64_t id;  /**< Logical key. */
    uint64_t age; /**< Last access counter. */
    void *data;   /**< Owned bytes, NULL until populated. */
} DbCell;

/** @brief Prepared statements owned by the optional search table. */
typedef enum {
    DB_SEARCH_INSERT,     /**< Add a row. */
    DB_SEARCH_RETITLE,    /**< Replace title only. */
    DB_SEARCH_ASCENDING,  /**< Find the next candidate. */
    DB_SEARCH_DESCENDING, /**< Find the preceding candidate. */
    DB_SEARCH_OPERATIONS  /**< Number of statement slots. */
} DbSearchOperation;

/** @brief A single-owner working transaction and its replaceable cell cache. */
typedef struct {
    sqlite3 *sql;                               /**< Connection, NULL while closed. */
    sqlite3_stmt *get;                          /**< Read statement. */
    sqlite3_stmt *put;                          /**< Write statement. */
    sqlite3_stmt *search[DB_SEARCH_OPERATIONS]; /**< Lazily allocated search queries. */
    size_t size;                                /**< Bytes per cell. */
    uint64_t clock;                             /**< Access counter. */
    unsigned recent;                            /**< Last slot selected. */
    DbCell cells[DB_CELLS];                     /**< Resident cache. */
} DbIndex;

#ifdef _WIN32
typedef int64_t DbSourceOffset; /**< Platform source cursor type. */
#else
typedef off_t DbSourceOffset; /**< Platform source cursor type. */
#endif

/* Borrow the locked source. POSIX descriptors may also name SQLite streams.
 * Issue one operation at a time so each caller retains its own retry policy. */
/** @brief Seek a borrowed locked journal or storage stream.
 * @param fd Source descriptor.
 * @param offset Displacement in bytes.
 * @param origin Seek origin understood by the backend.
 * @return New offset, or a negative value on failure.
 */
static inline DbSourceOffset db_source_seek(int fd, DbSourceOffset offset, int origin) {
#ifdef _WIN32
    return _lseeki64(fd, offset, origin);
#else
    return storage_seek(fd, offset, origin);
#endif
}

/** @brief Perform a single read without retrying.
 * @param fd Borrowed locked source.
 * @param buffer Writable memory for the requested bytes.
 * @param bytes Maximum byte count.
 * @return Bytes obtained, zero at EOF or a negative value on failure.
 */
static inline ssize_t db_source_read(int fd, void *buffer, uint32_t bytes) {
#ifdef _WIN32
    return _read(fd, buffer, bytes);
#else
    return storage_read(fd, buffer, bytes);
#endif
}

/* Rebuildable cells carry offsets and byte counts. Validate them at the file
 * read boundary as well as when the authoritative journal is indexed. */
/** @brief Read an indexed byte range, retrying interrupted reads.
 * @param fd Borrowed source. The file position may change.
 * @param offset First byte in the source.
 * @param bytes Exact byte count, excluding the terminator.
 * @param out Caller buffer, cleared on failure when writable.
 * @param capacity Buffer size including space for the terminator.
 * @return Nonzero for a complete terminated result or zero for invalid bounds or I/O failure.
 */
static inline int db_read_text(int fd, uint64_t offset, uint32_t bytes, char *out,
                               size_t capacity) {
    if (!out || !capacity) {
        return 0;
    }
    out[0] = 0;
    if (bytes >= capacity || offset > (uint64_t)INT64_MAX - bytes ||
        (uint64_t)(DbSourceOffset)offset != offset) {
        return 0;
    }
    if (db_source_seek(fd, (DbSourceOffset)offset, SEEK_SET) < 0) {
        return 0;
    }
    size_t done = 0;
    while (done < bytes) {
        ssize_t received = db_source_read(fd, out + done, bytes - (uint32_t)done);
        if (received < 0 && errno == EINTR) {
            continue;
        }
        if (received <= 0) {
            memset(out, 0, done);
            return 0;
        }
        done += (size_t)received;
    }
    out[done] = 0;
    return 1;
}

/** @brief Report the working-index error and terminate with failure.
 * @param d Index whose connection may still be NULL.
 */
static inline void db_die(DbIndex *d) {
    fprintf(stderr, "SQLite working index failed: %s\n",
            d->sql ? sqlite3_errmsg(d->sql) : "allocation/open");
    exit(EXIT_FAILURE);
}
/** @brief Execute internal SQL or terminate on error.
 * @param d Open index owning the connection.
 * @param sql Borrowed statement text.
 */
static inline void db_exec(DbIndex *d, const char *sql) {
    if (sqlite3_exec(d->sql, sql, NULL, NULL, NULL) != SQLITE_OK) {
        db_die(d);
    }
}
/** @brief Begin a working transaction and prepare cell access, terminating on failure.
 * @param d Zeroed destination, owned until close or discard.
 * @param base Borrowed path prefix or NULL for a temporary database.
 * @param suffix Internal filename component used with a non-NULL base.
 * @param size Bytes in each cell.
 * @param cached Nonzero to retain cells pending checkpoint validation.
 */
static inline void db_open_mode(DbIndex *d, const char *base, const char *suffix, size_t size,
                                int cached) {
    char path[4096] = "";
    if (d->sql ||
        (base && snprintf(path, sizeof(path), "%s.%s.sqlite", base, suffix) >= (int)sizeof(path))) {
        db_die(d);
    }
#ifndef _WIN32
    struct stat st;
    if (!lstat(path, &st) && !S_ISREG(st.st_mode)) {
        db_die(d);
    }
#endif
    if (sqlite3_open_v2(base ? path : "", &d->sql,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_PRIVATECACHE,
                        NULL) != SQLITE_OK) {
        db_die(d);
    }
#ifndef _WIN32
    if (base && chmod(path, 0600)) {
        db_die(d);
    }
#endif
    d->size = size;
    db_exec(
        d,
        "PRAGMA journal_mode=DELETE; PRAGMA synchronous=FULL; PRAGMA cache_size=-2048; BEGIN; CREATE TABLE IF NOT EXISTS cells(id INTEGER PRIMARY KEY, value BLOB NOT NULL);CREATE TABLE IF NOT EXISTS checkpoint(id INTEGER PRIMARY KEY,signature BLOB,metadata BLOB,cellsize INTEGER,format INTEGER);");
    if (!cached) {
        db_exec(d, "DELETE FROM cells;DELETE FROM checkpoint;");
    }
    if (sqlite3_prepare_v2(d->sql, "SELECT value FROM cells WHERE id=?", -1, &d->get, NULL) !=
            SQLITE_OK ||
        sqlite3_prepare_v2(d->sql, "INSERT OR REPLACE INTO cells VALUES(?,?)", -1, &d->put, NULL) !=
            SQLITE_OK) {
        db_die(d);
    }
}
/** @brief Open a fresh working index and clear previous cells and checkpoint.
 * @param d Zeroed destination owned by the caller.
 * @param base Borrowed prefix or NULL for temporary storage.
 * @param suffix Index name appended to the prefix.
 * @param size Byte width of one cell.
 */
static inline void db_open(DbIndex *d, const char *base, const char *suffix, size_t size) {
    db_open_mode(d, base, suffix, size, 0);
}
/** @brief Open an index for reuse. Validate the checkpoint before using its contents.
 * @param d Zeroed destination owned by the caller.
 * @param base Borrowed prefix or NULL for temporary storage.
 * @param suffix Index name appended to the prefix.
 * @param size Expected cell width in bytes.
 */
static inline void db_open_cached(DbIndex *d, const char *base, const char *suffix, size_t size) {
    db_open_mode(d, base, suffix, size, 1);
}
/** @brief Free all resident buffers without writing them.
 * @param d Exclusive owner. Clear its slots before any further use.
 */
static inline void db_free_cells(DbIndex *d) {
    for (unsigned i = 0; i < DB_CELLS; i++) {
        free(d->cells[i].data);
    }
}

/** @brief Invalidate borrowed cells and erase the working rows and checkpoint.
 * @param d Open index. Its separate search table is unaffected.
 */
static inline void db_reset(DbIndex *d) {
    db_free_cells(d);
    memset(d->cells, 0, sizeof(d->cells));
    d->recent = 0;
    db_exec(d, "DELETE FROM cells;DELETE FROM checkpoint;");
}

/** @brief Hash a source without a stored revision, including its byte count.
 * @param h Borrowed digest context for this group of indexes.
 * @param fd Already locked descriptor. Do not reopen it or release its lock.
 * @return Zero on seek, read or digest failure. After rewinding, always
 * attempt to restore the cursor, even if only a prefix could be read.
 */
static inline int db_hash_contents(EVP_MD_CTX *h, int fd) {
    DbSourceOffset pos = db_source_seek(fd, 0, SEEK_CUR);
    if (pos < 0 || db_source_seek(fd, 0, SEEK_SET) < 0) {
        return 0;
    }
    unsigned char block[65536];
    uint64_t bytes = 0;
    int ok = 1;
    for (;;) {
        ssize_t n = db_source_read(fd, block, sizeof(block));
        if (n <= 0) {
            ok = n == 0;
            break;
        }
        bytes += (uint64_t)n;
        if (!EVP_DigestUpdate(h, block, (size_t)n)) {
            ok = 0;
            break;
        }
    }
    int restored = db_source_seek(fd, pos, SEEK_SET) >= 0;
    int counted = EVP_DigestUpdate(h, &bytes, sizeof(bytes));
    return ok && restored && counted;
}

/* An unavailable revision permits a full read. A lookup error invalidates
 * the group and must never fall back to hashing a different source. */
/** @brief Append the stored revision or, only if unavailable, the full source digest input.
 * @param h Borrowed group digest context.
 * @param fd Borrowed locked descriptor.
 * @return Nonzero on success. Discard the digest on failure.
 */
static inline int db_hash_source(EVP_MD_CTX *h, int fd) {
    unsigned char revision[32];
    int stored = storage_signature(fd, revision);
    if (stored < 0) {
        return 0;
    }
    if (stored) {
        return EVP_DigestUpdate(h, revision, sizeof(revision));
    }
    return db_hash_contents(h, fd);
}

/** @brief Build a checkpoint key in descriptor order, using the caller's ABI marker.
 * @param fds Borrowed locked descriptors. Closing a duplicate can drop POSIX locks.
 * @param count Number of sources in the group.
 * @param digest Output for a successful computation only.
 * @return Nonzero if every source and the final digest succeeded.
 */
static inline int db_signature(const int *fds, unsigned count, unsigned char digest[32]) {
    EVP_MD_CTX *h = EVP_MD_CTX_new();
    if (!h) {
        return 0;
    }
    /* Invalidate native cell layouts across compiler/ABI/build changes. */
    static const char abi[] = __DATE__ " " __TIME__ " " __VERSION__;
    const uint64_t layout[] = {sizeof(void *), sizeof(long), sizeof(size_t),
                               UINT64_C(0x0102030405060708)};
    int ok = EVP_DigestInit_ex(h, EVP_sha256(), NULL) && EVP_DigestUpdate(h, abi, sizeof(abi)) &&
             EVP_DigestUpdate(h, layout, sizeof(layout));
    for (unsigned i = 0; ok && i < count; i++) {
        ok = db_hash_source(h, fds[i]);
    }
    unsigned length = 0;
    if (ok) {
        ok = EVP_DigestFinal_ex(h, digest, &length) && length == 32;
    }
    EVP_MD_CTX_free(h);
    return ok;
}

/** @brief Signature shared by indexes backed by the same locked sources. */
typedef struct {
    unsigned char digest[32]; /**< Signature bytes when valid. */
    int valid;                /**< Nonzero on successful computation. */
} DbCheckpointSignature;

/** @brief Compute a fresh signature for one locked load or store.
 * @param fds Borrowed source descriptors in stable order.
 * @param count Number of descriptors.
 * @return Signature by value. A false valid flag prevents reuse of the entire group.
 */
static inline DbCheckpointSignature db_checkpoint_signature(const int *fds, unsigned count) {
    DbCheckpointSignature signature = {0};
    signature.valid = db_signature(fds, count, signature.digest);
    return signature;
}

/** @brief Advance a checkpoint query once and compare its metadata layout.
 * @param q Prepared query retained by the caller.
 * @param signature Valid signature of the locked sources.
 * @param size Expected metadata bytes.
 * @param cell_size Expected bytes per cell.
 * @return Nonzero only for a matching row, left positioned for reading.
 */
static inline int db_checkpoint_valid(sqlite3_stmt *q, const DbCheckpointSignature *signature,
                                      size_t size, size_t cell_size) {
    return sqlite3_step(q) == SQLITE_ROW &&
           sqlite3_column_bytes(q, 0) == (int)sizeof(signature->digest) &&
           !memcmp(sqlite3_column_blob(q, 0), signature->digest, sizeof(signature->digest)) &&
           sqlite3_column_bytes(q, 1) == (int)size &&
           sqlite3_column_int64(q, 2) == (sqlite3_int64)cell_size &&
           sqlite3_column_int(q, 3) == 6501;
}

/** @brief Require a matching checkpoint and identical metadata across all indexes.
 * @param indexes Borrowed open indexes in group order.
 * @param count Number of indexes.
 * @param signature Signature computed while holding the source locks.
 * @param meta Caller buffer. A failed comparison may leave the first row here.
 * @param size Required metadata length in bytes.
 * @return Nonzero for agreement. Otherwise rebuild the group. Prepare errors are fatal.
 */
static inline int db_checkpoint_load_group(DbIndex *const *indexes, size_t count,
                                           const DbCheckpointSignature *signature, void *meta,
                                           size_t size) {
    if (!signature->valid || !count) {
        return 0;
    }
    const char *sql = "SELECT signature,metadata,cellsize,format FROM checkpoint WHERE id=1";
    int agree = 1;
    for (size_t i = 0; i < count; i++) {
        DbIndex *d = indexes[i];
        sqlite3_stmt *q = NULL;
        if (sqlite3_prepare_v2(d->sql, sql, -1, &q, NULL) != SQLITE_OK) {
            db_die(d);
        }
        if (!db_checkpoint_valid(q, signature, size, d->size)) {
            sqlite3_finalize(q);
            return 0;
        }
        const void *row = sqlite3_column_blob(q, 1);
        if (i == 0) {
            memcpy(meta, row, size);
        } else if (memcmp(meta, row, size)) {
            /* Still inspect subsequent indexes so a prepare error stays fatal. */
            agree = 0;
        }
        sqlite3_finalize(q);
    }
    return agree;
}

/** @brief Validate one checkpoint against the locked sources.
 * @param d Open index.
 * @param signature Borrowed source signature.
 * @param meta Caller buffer, usable only on success.
 * @param size Expected metadata bytes.
 * @return Nonzero for a matching checkpoint, zero to rebuild.
 */
static inline int db_checkpoint_load(DbIndex *d, const DbCheckpointSignature *signature, void *meta,
                                     size_t size) {
    return db_checkpoint_load_group(&d, 1, signature, meta, size);
}

/** @brief Stage one checkpoint or erase it if the source signature is invalid.
 * @param d Index to update. A closed index is skipped.
 * @param signature Borrowed signature for this store.
 * @param meta Metadata borrowed until the statement is finalized in this call.
 * @param size Metadata length representable as an int.
 */
static inline void db_checkpoint_store(DbIndex *d, const DbCheckpointSignature *signature,
                                       const void *meta, size_t size) {
    if (!d->sql) {
        return;
    }
    if (!signature->valid) {
        db_exec(d, "DELETE FROM checkpoint");
        return;
    }
    sqlite3_stmt *q = NULL;
    if (sqlite3_prepare_v2(d->sql, "INSERT OR REPLACE INTO checkpoint VALUES(1,?,?,?,6501)", -1, &q,
                           NULL) != SQLITE_OK) {
        db_die(d);
    }
    sqlite3_bind_blob(q, 1, signature->digest, (int)sizeof(signature->digest), SQLITE_STATIC);
    sqlite3_bind_blob(q, 2, meta, (int)size, SQLITE_STATIC);
    sqlite3_bind_int64(q, 3, (sqlite3_int64)d->size);
    if (sqlite3_step(q) != SQLITE_DONE) {
        db_die(d);
    }
    sqlite3_finalize(q);
}

/** @brief Stage each checkpoint in restoration order, leaving commits to the owners.
 * @param indexes Borrowed group of working indexes.
 * @param count Number of indexes.
 * @param signature Common signature, invalid to remove checkpoints.
 * @param meta Shared metadata borrowed for this call.
 * @param size Metadata length in bytes.
 */
static inline void db_checkpoint_store_group(DbIndex *const *indexes, size_t count,
                                             const DbCheckpointSignature *signature,
                                             const void *meta, size_t size) {
    for (size_t i = 0; i < count; i++) {
        db_checkpoint_store(indexes[i], signature, meta, size);
    }
}

/** @brief Stage a populated cell in the working transaction, retaining the allocation.
 * @param d Open owner of the prepared write statement.
 * @param c Borrowed slot, ignored if empty.
 */
static inline void db_save(DbIndex *d, DbCell *c) {
    if (!c->data) {
        return;
    }
    sqlite3_bind_int64(d->put, 1, (sqlite3_int64)c->id);
    sqlite3_bind_blob(d->put, 2, c->data, (int)d->size, SQLITE_STATIC);
    if (sqlite3_step(d->put) != SQLITE_DONE) {
        db_die(d);
    }
    sqlite3_reset(d->put);
    sqlite3_clear_bindings(d->put);
}

/* Fill from the end. Cells are never freed individually, so the first empty
 * cell ends the search. For a full cache prefer the lowest index on age ties. */
/** @brief Select a cache hit, empty slot or least recently used slot without modifying it.
 * @param d Open index to inspect.
 * @param id Requested cell key.
 * @return Slot number. Equal ages prefer the lowest index.
 */
static inline unsigned db_cell_slot(const DbIndex *d, uint64_t id) {
    const DbCell *last = &d->cells[d->recent];
    if (last->data && last->id == id) {
        return d->recent;
    }
    unsigned oldest = DB_CELLS - 1;
    for (unsigned i = DB_CELLS; i > 0;) {
        i--;
        const DbCell *cell = &d->cells[i];
        if (!cell->data || cell->id == id) {
            return i;
        }
        if (cell->age <= d->cells[oldest].age) {
            oldest = i;
        }
    }
    return oldest;
}

/** @brief Save the previous cell and reuse its buffer for a new key.
 * @param d Owner of the working transaction.
 * @param cell Selected slot. Prior borrows expire on replacement.
 * @param id Key to load. Missing rows yield zeroed bytes.
 */
static inline void db_replace_cell(DbIndex *d, DbCell *cell, uint64_t id) {
    db_save(d, cell);
    if (!cell->data) {
        cell->data = malloc(d->size);
        if (!cell->data) {
            db_die(d);
        }
    }
    sqlite3_bind_int64(d->get, 1, (sqlite3_int64)id);
    int rc = sqlite3_step(d->get);
    if (rc == SQLITE_ROW) {
        if (sqlite3_column_bytes(d->get, 0) != (int)d->size) {
            db_die(d);
        }
        memcpy(cell->data, sqlite3_column_blob(d->get, 0), d->size);
    } else if (rc == SQLITE_DONE) {
        memset(cell->data, 0, d->size);
    } else {
        db_die(d);
    }
    sqlite3_reset(d->get);
    cell->id = id;
}

/** @brief Obtain a mutable cell and refresh its age.
 * @param d Open single-owner cache.
 * @param id Cell key, independent of its slot.
 * @return Borrowed bytes. Copy before another lookup can evict the slot or the cache is reset.
 */
static inline void *db_at(DbIndex *d, uint64_t id) {
    if (!d->sql) {
        db_die(d);
    }
    d->recent = db_cell_slot(d, id);
    DbCell *cell = &d->cells[d->recent];
    if (!cell->data || cell->id != id) {
        db_replace_cell(d, cell, id);
    }
    cell->age = ++d->clock;
    return cell->data;
}

/** @brief Write resident cells to the working transaction without committing.
 * @param d Borrowed index, ignored when closed.
 */
static inline void db_flush(DbIndex *d) {
    if (!d->sql) {
        return;
    }
    for (unsigned i = 0; i < DB_CELLS; i++) {
        db_save(d, &d->cells[i]);
    }
}

/* Each slot belongs to one connection. Release it before replacing the table or closing. */
/** @brief Reuse a cached statement or prepare it on first access.
 * @param d Connection owner.
 * @param slot Caller-owned slot dedicated to this connection and query.
 * @param sql Borrowed SQL used only when the slot is empty.
 * @return Borrowed statement or NULL on preparation failure.
 */
static inline sqlite3_stmt *db_statement_try_prepare(DbIndex *d, sqlite3_stmt **slot,
                                                     const char *sql) {
    if (!*slot && sqlite3_prepare_v2(d->sql, sql, -1, slot, NULL) != SQLITE_OK) {
        return NULL;
    }
    return *slot;
}

/** @brief Require a reusable statement, terminating on preparation failure.
 * @param d Open index owning the statement connection.
 * @param slot Persistent slot for exactly one query.
 * @param sql Borrowed SQL for initial preparation.
 * @return Borrowed statement to reset after use and finalize before closing the owner.
 */
static inline sqlite3_stmt *db_statement_prepare(DbIndex *d, sqlite3_stmt **slot, const char *sql) {
    sqlite3_stmt *statement = db_statement_try_prepare(d, slot, sql);
    if (!statement) {
        db_die(d);
    }
    return statement;
}

/** @brief Finish a cursor and clear its bindings on success.
 * @param statement Borrowed statement. On failure finalize it before releasing bound data.
 * @return Nonzero if reset and clear both succeeded, zero if the statement must be discarded.
 */
static inline int db_statement_try_reset(sqlite3_stmt *statement) {
    return sqlite3_reset(statement) == SQLITE_OK && sqlite3_clear_bindings(statement) == SQLITE_OK;
}

/** @brief Reset and clear bindings or terminate on error.
 * @param d Connection owner used for error reporting.
 * @param statement Borrowed statement, reusable when this returns.
 */
static inline void db_statement_reset(DbIndex *d, sqlite3_stmt *statement) {
    if (!db_statement_try_reset(statement)) {
        db_die(d);
    }
}

/** @brief Finalize each statement and clear its slot, terminating on error.
 * @param d Connection owner for diagnostics.
 * @param slots Writable array of statements or NULL entries.
 * @param count Number of slots.
 */
static inline void db_statements_finalize(DbIndex *d, sqlite3_stmt **slots, unsigned count) {
    for (unsigned i = 0; i < count; i++) {
        if (sqlite3_finalize(slots[i]) != SQLITE_OK) {
            db_die(d);
        }
        slots[i] = NULL;
    }
}

/* Release the remaining resources after ending the working transaction.
 * The owner finalizes any index-specific statements before either exit. */
/** @brief Release internal statements and buffers after ending the transaction.
 * @param d Owner with search and caller-specific statements finalized. Cleared on return.
 */
static inline void db_release(DbIndex *d) {
    sqlite3_finalize(d->get);
    sqlite3_finalize(d->put);
    sqlite3_close(d->sql);
    db_free_cells(d);
    memset(d, 0, sizeof(*d));
}

/** @brief Flush resident cells, commit and release all cache storage.
 * @param d Index with caller-specific statements finalized. A closed index is ignored.
 */
static inline void db_close(DbIndex *d) {
    if (!d->sql) {
        return;
    }
    db_flush(d);
    db_statements_finalize(d, d->search, DB_SEARCH_OPERATIONS);
    db_exec(d, "COMMIT");
    db_release(d);
}

/** @brief Rollback a failed rebuild without saving resident cells.
 * @param d Index with caller-specific statements finalized. A closed index is ignored.
 */
static inline void db_discard(DbIndex *d) {
    if (!d->sql) {
        return;
    }
    db_statements_finalize(d, d->search, DB_SEARCH_OPERATIONS);
    if (!sqlite3_get_autocommit(d->sql)) {
        db_exec(d, "ROLLBACK");
    }
    db_release(d);
}

/** @brief Replace the search table and invalidate all borrowed search statements.
 * @param d Open working index for the new trigram table.
 */
static inline void db_search_open(DbIndex *d) {
    db_statements_finalize(d, d->search, DB_SEARCH_OPERATIONS);
    db_exec(
        d,
        "DROP TABLE IF EXISTS search;CREATE VIRTUAL TABLE search USING fts5(title,body,tokenize='trigram case_sensitive 1');");
}

/** @brief Prepare or borrow one search statement from the index.
 * @param d Open owner with a search table.
 * @param operation Valid operation below DB_SEARCH_OPERATIONS.
 * @return Borrowed statement, to reset before reuse.
 */
static inline sqlite3_stmt *db_search_statement(DbIndex *d, DbSearchOperation operation) {
    static const char *const sql[DB_SEARCH_OPERATIONS] = {
        [DB_SEARCH_INSERT] = "INSERT INTO search(rowid,title,body) VALUES(?,?,?)",
        [DB_SEARCH_RETITLE] = "UPDATE search SET title=? WHERE rowid=?",
        [DB_SEARCH_ASCENDING] =
            "SELECT rowid FROM search WHERE search MATCH ? AND rowid>=? ORDER BY rowid LIMIT 1",
        [DB_SEARCH_DESCENDING] =
            "SELECT rowid FROM search WHERE search MATCH ? AND rowid<=? ORDER BY rowid DESC LIMIT 1",
    };
    return db_statement_prepare(d, &d->search[operation], sql[operation]);
}

/** @brief Insert a search row and release the borrowed bindings.
 * @param d Open search index.
 * @param id New positive row number representable as an int.
 * @param title Borrowed terminated title.
 * @param body Borrowed body text.
 * @param length Body size in bytes representable as an int.
 */
static inline void db_search_set(DbIndex *d, uint32_t id, const char *title, const char *body,
                                 size_t length) {
    sqlite3_stmt *q = db_search_statement(d, DB_SEARCH_INSERT);
    if (sqlite3_bind_int(q, 1, (int)id) != SQLITE_OK ||
        sqlite3_bind_text(q, 2, title, -1, SQLITE_STATIC) != SQLITE_OK ||
        sqlite3_bind_text(q, 3, body, (int)length, SQLITE_STATIC) != SQLITE_OK ||
        sqlite3_step(q) != SQLITE_DONE) {
        db_die(d);
    }
    db_statement_reset(d, q);
}

/** @brief Update the title for a matching row without inserting a missing one.
 * @param d Open search index.
 * @param id Positive row number representable as an int.
 * @param title New terminated title, borrowed for this call.
 */
static inline void db_search_title(DbIndex *d, uint32_t id, const char *title) {
    sqlite3_stmt *q = db_search_statement(d, DB_SEARCH_RETITLE);
    if (sqlite3_bind_text(q, 1, title, -1, SQLITE_STATIC) != SQLITE_OK ||
        sqlite3_bind_int(q, 2, (int)id) != SQLITE_OK || sqlite3_step(q) != SQLITE_DONE) {
        db_die(d);
    }
    db_statement_reset(d, q);
}

/* FTS5 needs three characters. Short terms (including "*") leave the
 * starting candidate to the caller's normal matching rules. */
/** @brief Count leading bytes in a validated UTF-8 query.
 * @param query Borrowed terminated search text.
 * @return Nonzero when at least three characters can form a trigram.
 */
static inline int db_search_has_trigram(const char *query) {
    unsigned chars = 0;
    for (const unsigned char *p = (const unsigned char *)query; *p; p++) {
        if ((*p & 0xc0) == 0x80) {
            continue;
        }
        chars++;
        if (chars == 3) {
            return 1;
        }
    }
    return 0;
}

/** @brief Leave space for a doubled quote, closing quote and terminator at each byte. */
enum { DB_SEARCH_PHRASE_SIZE = 2 * 80 + 4 };

/** @brief Quote a bounded literal for MATCH, doubling embedded quotes.
 * @param query Borrowed terminated text, limited by the phrase buffer.
 * @param phrase Caller storage of DB_SEARCH_PHRASE_SIZE bytes.
 * @return Encoded byte count excluding the terminator.
 */
static inline int db_search_phrase(const char *query, char phrase[DB_SEARCH_PHRASE_SIZE]) {
    int n = 0;
    phrase[n++] = '"';
    for (const char *p = query; *p && n + 3 < DB_SEARCH_PHRASE_SIZE; p++) {
        phrase[n++] = *p;
        if (*p == '"') {
            phrase[n++] = '"';
        }
    }
    phrase[n++] = '"';
    phrase[n] = 0;
    return n;
}

/** @brief Find a candidate for the caller to check against normal visibility and match rules.
 * @param d Open index with a search table.
 * @param start Inclusive starting row representable as an int.
 * @param query Borrowed terminated plain-text query.
 * @param descending Nonzero to search towards lower row numbers.
 * @return Matching row, zero if none, or start unchanged for queries shorter than three
 *     characters.
 */
static inline uint32_t db_search_next(DbIndex *d, uint32_t start, const char *query,
                                      int descending) {
    if (!db_search_has_trigram(query)) {
        return start;
    }
    char phrase[DB_SEARCH_PHRASE_SIZE];
    int length = db_search_phrase(query, phrase);
    DbSearchOperation operation = descending ? DB_SEARCH_DESCENDING : DB_SEARCH_ASCENDING;
    sqlite3_stmt *q = db_search_statement(d, operation);
    if (sqlite3_bind_text(q, 1, phrase, length, SQLITE_STATIC) != SQLITE_OK ||
        sqlite3_bind_int(q, 2, (int)start) != SQLITE_OK) {
        db_die(d);
    }
    int rc = sqlite3_step(q);
    uint32_t id = rc == SQLITE_ROW ? (uint32_t)sqlite3_column_int(q, 0) : 0;
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) {
        db_die(d);
    }
    db_statement_reset(d, q);
    return id;
}
#endif
