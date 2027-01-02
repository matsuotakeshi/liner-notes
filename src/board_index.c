#define _POSIX_C_SOURCE 200809L
#include "board_index.h"
#include "article_repository.h"
#include "board_branch.h"
#include "catalog.h"
#include "db_index.h"

static DbIndex article_db;
enum { LOCATION_INSERT, LOCATION_LOOKUP, LOCATION_STATEMENTS };
static sqlite3_stmt *locations[LOCATION_STATEMENTS];
static DbIndex moves_db;
static uint32_t article_count;
static size_t move_count;
static size_t move_replayed;
static BoardThreadIndex threads = {.lookup = board_index_article};

Article *board_index_article(uint32_t id) {
    return db_at(&article_db, id - 1);
}

uint32_t board_index_board_of(uint32_t id) {
    return id && id <= article_count ? board_index_article(id)->board : 0;
}

int board_index_unavailable(uint32_t id) {
    return board_thread_unavailable(&threads, id, article_count, move_count);
}

int article_repository_find(uint32_t id, ArticleMetadata *out) {
    if (!id || id > article_count) {
        return 0;
    }
    const Article *a = board_index_article(id);
    out->board = a->board;
    out->parent = a->parent;
    out->body_size = a->body_size;
    out->root = a->root;
    out->depth = a->depth;
    out->created = a->created;
    out->child = a->child;
    out->next = a->next;
    out->prev = a->prev;
    memcpy(out->author, a->author, sizeof(out->author));
    memcpy(out->title, a->title, sizeof(out->title));
    return 1;
}

void article_repository_title_changed(uint32_t id, const char *title) {
    Article *a = board_index_article(id);
    strcpy(a->title, title);
    db_search_title(&article_db, id, title);
}

uint32_t article_repository_tree_next(uint32_t id) {
    return board_thread_next(&threads, id);
}

uint32_t article_repository_count(void) {
    return article_count;
}

uint32_t article_repository_search_next(uint32_t start, const char *query) {
    return db_search_next(&article_db, start, query, 0);
}

uint32_t article_repository_search_ordered(uint32_t start, const char *query, int descending) {
    return db_search_next(&article_db, start, query, descending);
}

static BoardMove *move_at(size_t position) {
    if (!moves_db.sql) {
        db_open(&moves_db, NULL, "", sizeof(BoardMove));
    }
    return db_at(&moves_db, position);
}

int board_index_queue_move(const BoardMove *move) {
    if (move_count && move_at(move_count - 1)->through > move->through) {
        return 0;
    }
    *move_at(move_count) = *move;
    move_count++;
    return 1;
}

static void insert_location(sqlite3_stmt *insert, uint32_t id, uint32_t board) {
    if (sqlite3_bind_int64(insert, 1, id) != SQLITE_OK ||
        sqlite3_bind_int64(insert, 2, board) != SQLITE_OK || sqlite3_step(insert) != SQLITE_DONE) {
        db_die(&article_db);
    }
    db_statement_reset(&article_db, insert);
}

static int indexed_branch_contains(uint32_t id, uint32_t root) {
    return board_thread_contains(&threads, id, root);
}

static int move_articles(const BoardMove *move, int branch, sqlite3_stmt *insert) {
    BoardBranchScan scan = {.root = move->root};
    for (uint32_t id = move->root; id <= move->through; id++) {
        if (branch) {
            uint32_t parent = board_index_article(id)->parent;
            int selected = board_branch_select(&scan, id, parent, indexed_branch_contains);
            if (selected < 0) {
                return 0;
            }
            if (!selected) {
                continue;
            }
        }
        /* A distant ancestor walk may have evicted the current article. */
        Article *article = board_index_article(id);
        if (!branch && article->root != move->root) {
            continue;
        }
        if (article->board != move->from) {
            return 0;
        }
        article->board = move->to;
        insert_location(insert, id, move->from);
        insert_location(insert, id, move->to);
    }
    return 1;
}

static int apply_move(const BoardMove *move) {
    const Article *root = board_index_article(move->root);
    int branch = move->kind == 'S';
    if ((!branch && root->parent) || root->board != move->from) {
        return 0;
    }
    sqlite3_stmt *insert = db_statement_prepare(&article_db, &locations[LOCATION_INSERT],
                                                "INSERT OR IGNORE INTO locations VALUES(?,?)");
    if (!move_articles(move, branch, insert)) {
        return 0;
    }
    if (branch) {
        board_index_article(move->root)->parent = 0;
        board_thread_rebuild(&threads, move->through);
    }
    return 1;
}

int board_index_apply_moves(void) {
    while (move_replayed < move_count) {
        const BoardMove *move = move_at(move_replayed);
        if (move->through > article_count) {
            break;
        }
        if (move->through != article_count || !apply_move(move)) {
            return 0;
        }
        move_replayed++;
    }
    return 1;
}

/* Queue order is nondecreasing by the last article present at each move.
 * Several moves can share the same boundary, so retain the first equal one. */
static size_t first_possible_move(uint32_t id, size_t begin) {
    size_t end = move_count;
    while (begin < end) {
        size_t middle = begin + (end - begin) / 2;
        if (move_at(middle)->through < id) {
            begin = middle + 1;
        } else {
            end = middle;
        }
    }
    return begin;
}

/* A failed history lookup cannot establish prior membership. Unlike a failed
 * write, report it to the validator and let the caller reject the history. */
static int recorded_location(uint32_t id, uint32_t board) {
    sqlite3_stmt **slot = &locations[LOCATION_LOOKUP];
    sqlite3_stmt *query = db_statement_try_prepare(
        &article_db, slot, "SELECT 1 FROM locations WHERE id=? AND board=?");
    if (!query) {
        return 0;
    }
    if (sqlite3_bind_int(query, 1, (int)id) == SQLITE_OK &&
        sqlite3_bind_int(query, 2, (int)board) == SQLITE_OK) {
        int rc = sqlite3_step(query);
        if ((rc == SQLITE_ROW || rc == SQLITE_DONE) && db_statement_try_reset(query)) {
            return rc == SQLITE_ROW;
        }
    }
    sqlite3_finalize(query);
    *slot = NULL;
    return 0;
}

int board_index_was_on(uint32_t id, uint32_t board) {
    if (!id || id > article_count) {
        return 0;
    }
    const Article *article = board_index_article(id);
    if (article->origin == board) {
        return 1;
    }
    uint32_t root = article->root;
    size_t i = 0;
    while (i < move_count) {
        const BoardMove *move = move_at(i);
        i++;
        if (move->through < id) {
            i = first_possible_move(id, i);
            continue;
        }
        if (move->root == root && (move->from == board || move->to == board)) {
            return 1;
        }
    }
    /* A detached branch may have had a different root when it was moved. */
    return recorded_location(id, board);
}

/* The index owns metadata only. Body bytes remain in the article store. */
void board_index_add(const BoardRecord *record, uint64_t offset) {
    article_count = record->id;
    Article *article = board_index_article(article_count);
    article->parent = record->parent;
    memcpy(article->title, record->title, record->title_size);
    article->title[record->title_size] = 0;
    article->body_size = (uint32_t)record->body_size;
    article->body_offset = offset + BOARD_RECORD_BODY_OFFSET;
    article->created = record->created;
    if (record->author_size) {
        memcpy(article->author, record->author, record->author_size);
    }
    article->author[record->author_size] = 0;
    article->board = record->board;
    article->origin = record->board;
    db_search_set(&article_db, article_count, article->title, record->body, record->body_size);
    board_thread_append(&threads, article_count);
}

/* Apply moves before checking the board of the next record's parent. */
static int replay_article(const BoardRecord *record, uint64_t offset) {
    if (!catalog_known(record->board) ||
        (record->parent && board_index_board_of(record->parent) != record->board)) {
        return 0;
    }
    board_index_add(record, offset);
    return board_index_apply_moves();
}

static int rebuild_article_index(BoardJournal *journal) {
    db_statements_finalize(&article_db, locations, LOCATION_STATEMENTS);
    db_reset(&article_db);
    db_search_open(&article_db);
    db_exec(&article_db, "DROP TABLE IF EXISTS locations;"
                         "CREATE TABLE locations(id INTEGER,board INTEGER,PRIMARY KEY(id,board));");
    if (!board_journal_header(journal)) {
        return 0;
    }
    BoardRecordBuffer buffer;
    BoardRecord record;
    uint64_t offset;
    BoardJournalRead status;
    while ((status = board_journal_next(journal, article_count + 1, &buffer, &record, &offset)) ==
           BOARD_JOURNAL_RECORD) {
        if (!replay_article(&record, offset)) {
            return 0;
        }
    }
    return status == BOARD_JOURNAL_END && move_replayed == move_count;
}

/* Keep both calls to db_signature in this translation unit: the ABI marker
 * includes the compile time. The order of the descriptors is persisted. */
enum { META_COUNT, META_VERSION, META_FORMAT5, META_WORDS };

static int load_checkpoint(const char *path, int article_fd, int moves_fd, uint32_t *meta) {
    char overlay[4096];
    int size = snprintf(overlay, sizeof(overlay), "%s.extras", path);
    if (size < 0 || (size_t)size >= sizeof(overlay)) {
        return 0;
    }
    int extras_fd = storage_open(overlay, O_RDONLY, 0);
    if (extras_fd < 0) {
        return 0;
    }
    int sources[] = {article_fd, moves_fd, extras_fd};
    DbCheckpointSignature signature = db_checkpoint_signature(sources, 3);
    int cached = db_checkpoint_load(&article_db, &signature, meta, META_WORDS * sizeof(*meta));
#ifdef _WIN32
    _close(extras_fd);
#else
    storage_close(extras_fd);
#endif
    return cached;
}

int board_index_open(const char *path, BoardJournal *journal, int moves_fd) {
    db_open_cached(&article_db, path, "article-index", sizeof(Article));
    if (!board_journal_lock(journal, path)) {
        return 0;
    }
    uint32_t meta[META_WORDS];
    if (load_checkpoint(path, journal->fd, moves_fd, meta)) {
        if (meta[META_COUNT] > CONTENT_ID_MAX || meta[META_VERSION] < 1 || meta[META_VERSION] > 4 ||
            meta[META_FORMAT5] > 1) {
            return 0;
        }
        article_count = meta[META_COUNT];
        journal->version = (int)meta[META_VERSION];
        journal->format5 = (int)meta[META_FORMAT5];
        move_replayed = move_count;
    } else if (!rebuild_article_index(journal)) {
        return 0;
    }
    for (uint32_t id = 1; id <= article_count; id++) {
        if (!catalog_known(board_index_article(id)->board)) {
            return 0;
        }
    }
    return 1;
}

void board_index_checkpoint(const BoardJournal *journal, int moves_fd, int extras_fd) {
    uint32_t meta[META_WORDS] = {article_count, (uint32_t)journal->version,
                                 (uint32_t)journal->format5};
    int sources[] = {journal->fd, moves_fd, extras_fd};
    if (article_db.sql) {
        DbCheckpointSignature signature = db_checkpoint_signature(sources, 3);
        db_checkpoint_store(&article_db, &signature, meta, sizeof(meta));
    }
}

static void finish_indexes(void (*finish)(DbIndex *)) {
    board_thread_clear(&threads);
    finish(&moves_db);
    db_statements_finalize(&article_db, locations, LOCATION_STATEMENTS);
    finish(&article_db);
    move_count = 0;
    move_replayed = 0;
    article_count = 0;
}

void board_index_discard(void) {
    finish_indexes(db_discard);
}

void board_index_close(void) {
    finish_indexes(db_close);
}
