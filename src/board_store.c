#define _POSIX_C_SOURCE 200809L
#include "board_store.h"
#include "board_feature_store.h"
#include "board_index.h"
#include "board_journal.h"
#include "board_policy_repository.h"
#include "board_topology_core.h"
#include "article_repository.h"
#include "authentication_repository.h"
#include "link_repository.h"
#include "board_policy.h"
#include "catalog.h"
#include "extras.h"
#include "members.h"
#include "runtime_limits.h"
#include "store_limits.h"
#include "db_index.h"
#include <string.h>
#include <time.h>

static BoardJournal journal = {.fd = -1, .version = 4};
static uint32_t user_posts[MEMBER_MAX + 1];
static int body_read_failed;

int board_store_open(const char *path, int moves_fd) {
    if (!board_index_open(path, &journal, moves_fd)) {
        board_journal_close(&journal);
        return 0;
    }
    return 1;
}

void board_store_checkpoint(int moves_fd) {
    if (!journal.failed) {
        board_index_checkpoint(&journal, moves_fd, extras_descriptor());
    }
}

void board_store_close(void) {
    board_journal_close(&journal);
    memset(user_posts, 0, sizeof(user_posts));
    body_read_failed = 0;
    journal.failed = 0;
}

int board_policy_repository_prepare(void) {
    return board_journal_require_v5(&journal);
}

int link_repository_version(void) {
    return journal.version;
}

void board_store_begin_job(void) {
    body_read_failed = 0;
}

int board_store_read_failed(void) {
    return body_read_failed;
}

static int unavailable(uint32_t id) {
    int result = board_index_unavailable(id);
    if (result < 0) {
        /* Discard the entire response if the visibility check could not complete. */
        body_read_failed = 1;
        return 1;
    }
    return result;
}

int article_repository_unavailable(uint32_t id) {
    int hidden = unavailable(id);
    return body_read_failed ? -1 : hidden;
}

/* Borrowed until the next body read. Never expose a partial body on failure. */
static const char *article_body(const Article *a) {
    static char body[CONTENT_BODY + 1];
    if (journal.failed ||
        !db_read_text(journal.fd, a->body_offset, a->body_size, body, sizeof(body))) {
        journal.failed = 1;
        body_read_failed = 1;
        return "";
    }
    return body;
}

int article_repository_body(uint32_t id, char *body, size_t capacity) {
    if (!id || id > article_repository_count() || !body) {
        return 0;
    }
    const Article *a = board_index_article(id);
    size_t length = a->body_size;
    if (capacity <= length) {
        return 0;
    }
    const char *text = article_body(a);
    if (journal.failed || body_read_failed) {
        return 0;
    }
    memcpy(body, text, length + 1);
    return 1;
}

int article_repository_body_contains(uint32_t id, const char *query) {
    if (!id || id > article_repository_count()) {
        return -1;
    }
    const char *body = article_body(board_index_article(id));
    if (journal.failed || body_read_failed) {
        return -1;
    }
    return strstr(body, query) != NULL;
}

int link_repository_body(uint32_t id, char *out, size_t capacity, size_t *size) {
    if (!id || id > article_repository_count() || !out || !size) {
        return 0;
    }
    const char *body = article_body(board_index_article(id));
    if (body_read_failed) {
        return 0;
    }
    *size = strlen(body);
    if (*size >= capacity) {
        return 0;
    }
    memcpy(out, body, *size + 1);
    return 1;
}

int board_store_matches(uint32_t id, uint32_t parent, uint64_t created, const char *alias,
                        const char *title, const char *hash) {
    if (!id || id > article_repository_count()) {
        return 0;
    }
    const Article *article = board_index_article(id);
    const char *body = article_body(article);
    if (body_read_failed) {
        return -1;
    }
    char existing_hash[65];
    return article->parent == parent && article->created == created &&
           !strcmp(article->author, alias) && (!title || !strcmp(article->title, title)) &&
           link_content_hash(body, existing_hash) && !strcmp(existing_hash, hash);
}

int link_repository_matches(uint32_t id, const LinkEvent *event, const char *alias,
                            const char *hash) {
    return board_store_matches(id, event->parent, event->created, alias, NULL, hash);
}

void authentication_repository_unread(uint32_t user, uint32_t *articles, uint32_t *boards) {
    *articles = 0;
    *boards = 0;
    int readable[CATALOG_MAX + 1] = {0};
    int has_unread[CATALOG_MAX + 1] = {0};
    for (uint32_t b = 1; b <= CATALOG_MAX; b++) {
        readable[b] = catalog_read(b, user);
    }
    uint32_t count = article_repository_count();
    for (uint32_t i = 1; i <= count; i++) {
        uint32_t b = board_index_article(i)->board;
        if (readable[b] && !unavailable(i) && !members_seen(user, i)) {
            (*articles)++;
            if (!has_unread[b]) {
                has_unread[b] = 1;
                (*boards)++;
            }
        }
    }
}

void board_store_restore_metadata(void) {
    uint32_t count = article_repository_count();
    for (uint32_t id = 1; id <= count; id++) {
        const char *title = extras_title(id);
        if (*title) {
            article_repository_title_changed(id, title);
        }
    }
    for (uint32_t id = 1; id <= count; id++) {
        const char *author = extras_author(id);
        if (*author) {
            strcpy(board_index_article(id)->author, author);
        }
    }
    for (uint32_t id = 1; id <= count; id++) {
        uint32_t user = members_find(board_index_article(id)->author);
        if (user) {
            user_posts[user]++;
        }
    }
}

void board_store_refresh_titles(void) {
    uint32_t count = article_repository_count();
    for (uint32_t id = 1; id <= count; id++) {
        const char *title = extras_title(id);
        if (*title) {
            strcpy(board_index_article(id)->title, title);
        }
    }
}

void article_repository_author_changed(uint32_t id, uint32_t user, const char *name) {
    Article *a = board_index_article(id);
    uint32_t old = members_find(a->author);
    strcpy(a->author, name);
    if (old && user_posts[old]) {
        user_posts[old]--;
    }
    user_posts[user]++;
}

/* Imported records keep their origin timestamp and never consume the local
 * connector user's quota. Publish IDs and counters only after journal sync. */
static int append_article_record(uint32_t board, uint32_t parent, uint32_t user, const char *author,
                                 const char *title, const char *body, int remote,
                                 uint64_t remote_stamp, uint32_t *id) {
    *id = 0;
    BoardRecord record = {
        .id = article_repository_count() + 1,
        .parent = parent,
        .board = board,
        .title = title,
        .title_size = strlen(title),
        .body = body,
        .body_size = strlen(body),
        .author = author,
        .author_size = journal.version >= 3 ? strlen(author) : 0,
    };
    if (remote) {
        record.created = remote_stamp;
    } else if (journal.version >= 2) {
        time_t now = time(NULL);
        if (now > 0) {
            record.created = (uint64_t)now;
        }
    }
    uint64_t offset;
    if (!board_journal_append(&journal, &record, &offset)) {
        return 0;
    }
    board_index_add(&record, offset);
    if (user && !remote) {
        user_posts[user]++;
    }
    *id = record.id;
    return 1;
}

unsigned board_guest_posting(uint32_t board) {
    sqlite3_stmt *s = feature_stmt("SELECT value FROM guest_boards WHERE id=?");
    if (!s) {
        feature_fail();
        return 0;
    }
    sqlite3_bind_int(s, 1, (int)board);
    int rc = sqlite3_step(s);
    unsigned enabled = rc == SQLITE_ROW ? (unsigned)sqlite3_column_int(s, 0) : 0;
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) {
        feature_fail();
    }
    sqlite3_finalize(s);
    return enabled;
}

int article_repository_guest_save(uint32_t board, unsigned enabled) {
    if (!feature_ready()) {
        return 0;
    }
    sqlite3_stmt *s = feature_stmt(
        "INSERT INTO guest_boards VALUES(?,?) ON CONFLICT(id) DO UPDATE SET value=excluded.value");
    if (!s) {
        return 0;
    }
    sqlite3_bind_int(s, 1, (int)board);
    sqlite3_bind_int(s, 2, (int)enabled);
    int ok = sqlite3_step(s) == SQLITE_DONE;
    sqlite3_finalize(s);
    return ok;
}

int article_repository_posting_policy(uint32_t board, uint32_t user, ArticlePostingPolicy *out) {
    out->version = (unsigned)journal.version;
    out->members_required = members_enabled();
    out->guest_allowed = !user && out->members_required ? (int)board_guest_posting(board) : 0;
    out->storage_failed = journal.failed;
    out->total_limit = limit_articles;
    out->user_limit = limit_user_posts;
    out->user_posts = user ? user_posts[user] : 0;
    out->body_limit = ln_limit("BODY", CONTENT_BODY);
    return board_settings_healthy();
}

int article_repository_post_capacity(uint32_t board, size_t size) {
    int fits = board_topology_capacity(board, 1, size) > 0;
    return policy_broken() || extras_broken() ? -1 : fits;
}

int article_repository_append(uint32_t board, uint32_t parent, uint32_t user, const char *author,
                              const char *title, const char *body, uint32_t *id) {
    return append_article_record(board, parent, user, author, title, body, 0, 0, id);
}

LinkOutcome link_repository_post(const LinkActor *actor, const LinkEvent *event, const char *alias,
                                 int validate_only, uint32_t *id) {
    *id = 0;
    if (members_enabled() && !members_name(actor->user) && !board_guest_posting(event->board)) {
        return LINK_POST_LOGIN;
    }
    if (members_enabled() && journal.version < 3) {
        return LINK_POST_VERSION;
    }
    if (journal.failed) {
        return LINK_POST_STORAGE;
    }
    uint32_t count = article_repository_count();
    if (event->parent > count) {
        return LINK_POST_PARENT;
    }
    size_t body_size = strlen(event->body);
    if (body_size > ln_limit("BODY", CONTENT_BODY)) {
        return LINK_POST_BODY;
    }
    if (count >= CONTENT_ID_MAX || (limit_articles && count >= limit_articles)) {
        return LINK_POST_FULL;
    }
    size_t title_size = strlen(event->title);
    if (board_topology_capacity(event->board, 1, body_size) <= 0) {
        return LINK_POST_FULL;
    }
    if (!title_size || title_size > BOARD_RECORD_TITLE || !body_size || body_size > CONTENT_BODY) {
        return LINK_POST_DRAFT;
    }
    if (validate_only) {
        *id = count + 1;
        return LINK_OK;
    }
    if (body_size > BOARD_RECORD_FIXED_BODY && journal.version != 4) {
        return LINK_POST_CAPACITY;
    }
    if (!append_article_record(event->board, event->parent, actor->user, alias, event->title,
                               event->body, 1, event->created, id)) {
        return LINK_POST_UNCERTAIN;
    }
    return LINK_OK;
}
