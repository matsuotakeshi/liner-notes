#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "runtime_limits.h"
#include "app_limits.h"
#include "activity.h"
/* Single-owner board store. The queue hands off one job at a time. */
#include "board.h"
#include "board_worker.h"
#include "board_dispatch.h"
#include "board_record.h"
#include "board_journal.h"
#include "board_thread.h"
#include "board_request.h"
#include "board_mail.h"
#include "board_conference.h"
#include "article_core.h"
#include "catalog_policy_core.h"
#include "catalog_group_core.h"
#include "board_topology_core.h"
#include "board_topology_repository.h"
#include "link_core.h"
#include "link_repository.h"
#include "authentication_repository.h"
#include "mail_core.h"
#include "mail_repository.h"
#include "article_repository.h"
#include "vault_worker.h"
#include "members.h"
#include "catalog.h"
#include "board_policy.h"
#include "durable.h"
#include "moderation.h"
#include "extras.h"
#include "profile_store.h"
#include "mailbox.h"
#include "mail_files.h"
#include <openssl/crypto.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <fcntl.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#define CLOSE(fd) _close(fd)
#else
#include <unistd.h>
#include <errno.h>
#define CLOSE(fd) storage_close(fd)
#endif
#include "store_limits.h"
uint32_t limit_articles, limit_mail, limit_user_posts;
_Static_assert(BOARD_TITLE == BOARD_RECORD_TITLE, "article title width must match storage");
_Static_assert(BOARD_BODY == CONTENT_BODY, "article body capacity must match storage");
#include "db_index.h"
static DbIndex article_db;
static Article *article_at(uint64_t i) {
    return db_at(&article_db, i);
}

/* Thread links use persistent IDs. Only the store uses zero-based slots. */
static Article *thread_article(uint32_t id) {
    return article_at(id - 1);
}
static BoardThreadIndex threads = {.lookup = thread_article};
static uint32_t user_posts[(MEMBER_MAX + 1)];
static BoardJournal journal = {.fd = -1, .version = 4};
static uint32_t article_count;
static int running;
static int body_read_failed;

int board_worker_running(void) {
    return running;
}

static int on_board(uint32_t id, uint32_t board) {
    return id && id <= article_count && (*article_at(id - 1)).board == board;
}
static int link_imported(uint32_t id);
static const char *article_body(const Article *);
#include "board_features.inc"
static int unavailable(uint32_t id) {
    int result = board_thread_unavailable(&threads, id, article_count, move_count);
    if (result < 0) {
        /* Discard the entire response if the visibility check could not complete. */
        body_read_failed = 1;
        return 1;
    }
    return result;
}

int article_repository_find(uint32_t id, ArticleMetadata *out) {
    if (!id || id > article_count)
        return 0;
    const Article *a = article_at(id - 1);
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
int article_repository_unavailable(uint32_t id) {
    int hidden = unavailable(id);
    return body_read_failed ? -1 : hidden;
}
int article_repository_imported(uint32_t id) {
    return link_imported(id);
}
void article_repository_title_changed(uint32_t id, const char *title) {
    Article *a = article_at(id - 1);
    strcpy(a->title, title);
    db_search_title(&article_db, id, title);
}

uint32_t article_repository_tree_next(uint32_t id) {
    return board_thread_next(&threads, id);
}
static uint32_t board_of(uint32_t id) {
    return id && id <= article_count ? (*article_at(id - 1)).board : 0;
}
static const char *article_body(const Article *a) {
    static char body[BOARD_BODY + 1];
    if (journal.failed ||
        !db_read_text(journal.fd, a->body_offset, a->body_size, body, sizeof(body))) {
        journal.failed = 1;
        body_read_failed = 1;
        return "";
    }
    return body;
}
int article_repository_body(uint32_t id, char *body, size_t capacity) {
    if (!id || id > article_count || !body) {
        return 0;
    }
    const Article *a = article_at(id - 1);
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
uint32_t article_repository_count(void) {
    return article_count;
}
uint32_t article_repository_search_next(uint32_t start, const char *query) {
    return db_search_next(&article_db, start, query, 0);
}
uint32_t article_repository_search_ordered(uint32_t start, const char *query, int descending) {
    return db_search_next(&article_db, start, query, descending);
}
int article_repository_body_contains(uint32_t id, const char *query) {
    if (!id || id > article_count) {
        return -1;
    }
    const char *body = article_body(article_at(id - 1));
    if (journal.failed || body_read_failed) {
        return -1;
    }
    return strstr(body, query) != NULL;
}
/* A cache miss permits replay. Invalid metadata after a hit must fail startup. */
static int load_article_cache(const char *path) {
    uint32_t meta[3];
    char overlay[4096];
    snprintf(overlay, sizeof(overlay), "%s.extras", path);
    int extra_fd = storage_open(overlay, O_RDONLY, 0);
    int sources[] = {journal.fd, move_journal.fd, extra_fd};
    int cached = extra_fd >= 0 && db_cache_load(&article_db, sources, 3, meta, sizeof(meta));
    if (extra_fd >= 0) {
        CLOSE(extra_fd);
    }
    if (cached) {
        article_count = meta[0];
        journal.version = (int)meta[1];
        journal.format5 = (int)meta[2];
        move_replayed = move_count;
    }
    return cached;
}

static int known_article_boards(void) {
    for (uint32_t i = 0; i < article_count; i++) {
        if (!catalog_known(article_at(i)->board)) {
            return 0;
        }
    }
    return 1;
}

/* The index owns metadata only. Body bytes remain in the article store. */
static Article *cache_article(const BoardRecord *record, uint64_t offset) {
    Article *article = article_at(article_count++);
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
    return article;
}

/* Apply moves at this ID before reading the next record. */
static int replay_article(const BoardRecord *record, uint64_t offset) {
    Article *article = cache_article(record, offset);
    if (!catalog_known(article->board) ||
        (article->parent && article_at(article->parent - 1)->board != article->board)) {
        return 0;
    }
    db_search_set(&article_db, article_count, article->title, record->body, record->body_size);
    board_thread_append(&threads, article_count);
    return moves_at(article_count);
}

static int rebuild_article_index(void) {
    db_reset(&article_db);
    db_search_open(&article_db);
    db_exec(
        &article_db,
        "DROP TABLE IF EXISTS locations;CREATE TABLE locations(id INTEGER,board INTEGER,PRIMARY KEY(id,board));");
    if (!board_journal_header(&journal)) {
        return 0;
    }
    BoardRecordBuffer buffer;
    BoardRecord record;
    uint64_t offset;
    BoardJournalRead status;
    while ((status = board_journal_next(&journal, article_count + 1, &buffer, &record, &offset)) ==
           BOARD_JOURNAL_RECORD) {
        if (!replay_article(&record, offset)) {
            return 0;
        }
    }
    return status == BOARD_JOURNAL_END && move_replayed == move_count;
}

static int open_store(const char *path) {
    if (!board_journal_lock(&journal, path)) {
        return 0;
    }
    if (load_article_cache(path)) {
        if (article_count > CONTENT_ID_MAX || journal.version < 1 || journal.version > 4 ||
            journal.format5 > 1) {
            return 0;
        }
    } else if (!rebuild_article_index()) {
        return 0;
    }
    return known_article_boards();
}

static uint32_t user_named(const char *name) {
    return members_find(name);
}
int mail_repository_enabled(void) {
    return board_feature_enabled("mail");
}
int mail_repository_buffer_save(uint32_t user, const char *body) {
    return profile_set(user, PROFILE_BUFFER, body) == 1;
}

#include "link_schema.h"
#include "features64.inc"

static int append_article_record(uint32_t board, uint32_t parent, uint32_t user, const char *author,
                                 const char *title, const char *body, int remote,
                                 uint64_t remote_stamp, uint32_t *id) {
    *id = 0;
    time_t clock_now = time(NULL);
    BoardRecord record = {
        .id = article_count + 1,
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
    } else if (journal.version >= 2 && clock_now > 0) {
        record.created = (uint64_t)clock_now;
    }
    uint64_t offset;
    if (!board_journal_append(&journal, &record, &offset)) {
        return 0;
    }
    Article *article = cache_article(&record, offset);
    db_search_set(&article_db, article_count, article->title, body, record.body_size);
    if (user && !remote) {
        user_posts[user]++;
    }
    board_thread_append(&threads, article_count);
    *id = article_count;
    return 1;
}

int article_repository_posting_policy(uint32_t board, uint32_t user, ArticlePostingPolicy *out) {
    out->version = (unsigned)journal.version;
    out->members_required = members_enabled();
    out->guest_allowed =
        !user && out->members_required ? (int)feature_setting("guest_boards", board) : 0;
    out->storage_failed = journal.failed;
    out->total_limit = limit_articles;
    out->user_limit = limit_user_posts;
    out->user_posts = user ? user_posts[user] : 0;
    out->body_limit = ln_limit("BODY", BOARD_BODY);
    return !features_broken;
}
int article_repository_post_capacity(uint32_t board, size_t size) {
    int fits = board_usage(board, 1, size);
    return policy_broken() || extras_broken() ? -1 : fits;
}
int article_repository_append(uint32_t board, uint32_t parent, uint32_t user, const char *author,
                              const char *title, const char *body, uint32_t *id) {
    return append_article_record(board, parent, user, author, title, body, 0, 0, id);
}

LinkOutcome link_repository_post(const LinkActor *actor, const LinkEvent *event, const char *alias,
                                 int validate_only, uint32_t *id) {
    *id = 0;
    if (members_enabled() && !members_name(actor->user) &&
        !feature_setting("guest_boards", event->board)) {
        return LINK_POST_LOGIN;
    }
    if (members_enabled() && journal.version < 3) {
        return LINK_POST_VERSION;
    }
    if (journal.failed) {
        return LINK_POST_STORAGE;
    }
    if (event->parent > article_count) {
        return LINK_POST_PARENT;
    }
    if (strlen(event->body) > ln_limit("BODY", BOARD_BODY)) {
        return LINK_POST_BODY;
    }
    if (article_count >= CONTENT_ID_MAX || (limit_articles && article_count >= limit_articles)) {
        return LINK_POST_FULL;
    }
    size_t tl = strlen(event->title), bl = strlen(event->body);
    if (!board_usage(event->board, 1, bl)) {
        return LINK_POST_FULL;
    }
    if (!tl || tl > BOARD_TITLE || !bl || bl > BOARD_BODY) {
        return LINK_POST_DRAFT;
    }
    if (validate_only) {
        *id = article_count + 1;
        return LINK_OK;
    }
    if (bl > 1024 && journal.version != 4) {
        return LINK_POST_CAPACITY;
    }
    if (!append_article_record(event->board, event->parent, actor->user, alias, event->title,
                               event->body, 1, event->created, id)) {
        return LINK_POST_UNCERTAIN;
    }
    return LINK_OK;
}
#include "board_link.inc"
#include "link_adapter.inc"

int board_policy_storage_healthy(void) {
    return !features_broken && !policy_broken() && !move_journal.broken && !access_journal.broken;
}

int authentication_repository_healthy(void) {
    return board_policy_storage_healthy();
}

void authentication_repository_unread(uint32_t user, uint32_t *articles, uint32_t *boards) {
    *articles = 0;
    *boards = 0;
    int readable[CATALOG_MAX + 1] = {0}, has_unread[CATALOG_MAX + 1] = {0};
    for (uint32_t b = 1; b <= CATALOG_MAX; b++)
        readable[b] = catalog_read(b, user);
    for (uint32_t i = 1; i <= article_count; i++) {
        uint32_t b = (*article_at(i - 1)).board;
        if (readable[b] && !unavailable(i) && !members_seen(user, i)) {
            (*articles)++;
            if (!has_unread[b]) {
                has_unread[b] = 1;
                (*boards)++;
            }
        }
    }
}

int board_store_service(const BoardRequest *q, BoardResult *r) {
    switch (q->op) {
    case '}':
        advanced_execute(q, r);
        break;
    case BOARD_VS:
        vs_operation(q, r);
        break;
    case BOARD_NET_COCK:
        net_cock_operation(q, r);
        break;
    case BOARD_WANI:
        wani_configure(q, r);
        break;
    case BOARD_CONFERENCE:
        board_conference_execute(features_db, q, r);
        break;
    case BOARD_LINK:
        link_execute(q, r);
        break;
    case '(':
        board_features(q, r);
        break;
    default:
        return 0;
    }
    return 1;
}

static void discard_failed_body(BoardResult *r, uint32_t board) {
    unsigned long session = r->session;
    int slot = r->slot;
    memset(r, 0, sizeof(*r));
    r->session = session;
    r->slot = slot;
    r->board = board;
    board_fail(r, "ERR storage unavailable\r\n");
}

static void record_job_access(const BoardRequest *q, BoardResult *r) {
    if (r->service_action == '6') {
        r->feedback.article_access = 'R';
        r->feedback.article_access_id = q->number;
    }
    if (r->feedback.article_access_id &&
        !access_record(r->feedback.article_access, r->feedback.article_access_id, q->user)) {
        if (r->feedback.article_access == 'P') {
            r->feedback.audit_failed = 1;
            snprintf(r->text, sizeof(r->text), "POST SAVED LOG FAILED %u\r\n", r->selected);
        } else {
            r->service_action = 0;
            r->selected = 0;
            memset(&r->content, 0, sizeof(r->content));
            memset(&r->page, 0, sizeof(r->page));
            OPENSSL_cleanse(r->draft_body, sizeof(r->draft_body));
            board_fail(r, "ERR board access storage\r\n");
        }
    }
    if (access_changed) {
        r->access_refresh = 1;
        access_changed = 0;
    }
}

static void complete_job_identity(const BoardRequest *q, BoardResult *r) {
    uint32_t who = r->auth > 0 ? (uint32_t)r->auth : q->user;
    r->member_level = members_level(who);
    if (r->preferences && q->op != 'V') {
        members_ui_preferences(who, &r->editor_preference, &r->columns, &r->rows, &r->ui_aux);
    }
    uint32_t board = q->role_board ? q->role_board : r->board ? r->board : q->board;
    r->sigop = catalog_sigop(board, who);
    if (r->account_user2) {
        vault_worker_account(r->account_user2, r->account_epoch2);
    }
    if (r->account_user) {
        vault_worker_account(r->account_user, r->account_epoch);
    }
    vault_worker_health(!members_broken() && !moderation_broken());
}

/* The worker owns the running slot until it publishes the result under the lock. */
void board_process_job(BoardRequest *q, BoardResult *r) {
    body_read_failed = 0;
    board_dispatch_request(q, r);
    /* Mail reports body failures on this job and never writes the article
     * store's private failure flag. Neither path may publish partial data. */
    if (body_read_failed || r->mail_outcome == MAIL_CORE_BODY_STORAGE) {
        discard_failed_body(r, q->board);
    }
    r->ssh_auth_request = q->ssh_auth_request;
    r->zcontrol = q->zcontrol;
    record_job_access(q, r);
    complete_job_identity(q, r);
    OPENSSL_cleanse(q->password, sizeof(q->password));
    OPENSSL_cleanse(q->new_password, sizeof(q->new_password));
}

int board_start(const char *path, const char *members, const char *catalog) {
    return board_start_config(path, members, catalog, NULL);
}

static int open_member_catalog(const char *path, const char *members, const char *catalog,
                               const char *admins) {
    if (members && !members_open(members)) {
        fprintf(stderr, "members: cannot open/lock/validate journal\n");
        return 0;
    }
    if (!moderation_admins(admins)) {
        fprintf(stderr, "admins: invalid member IDs or configuration\n");
        members_close();
        return 0;
    }
    if (!catalog_load(catalog)) {
        fprintf(stderr, "catalog: invalid hierarchy or ACL\n");
        members_close();
        return 0;
    }
    if (!catalog_open_changes(path)) {
        fprintf(stderr, "catalog: cannot open/lock/validate online settings\n");
        members_close();
        return 0;
    }
    return 1;
}

static int open_board_journals(const char *path, char *side, size_t capacity) {
    int side_size = snprintf(side, capacity, "%s.boardmoves", path);
    if (!policy_open(path) || side_size <= 0 || (size_t)side_size >= capacity ||
        !dj_open(&move_journal, side, "LNBMOV01", move_load, NULL)) {
        fprintf(stderr, "board policy: cannot open/lock/validate\n");
        return 0;
    }
    side_size = snprintf(side, capacity, "%s.boardaccess", path);
    if (side_size <= 0 || (size_t)side_size >= capacity ||
        !dj_open(&access_journal, side, "LNBACC01", access_load, NULL)) {
        fprintf(stderr, "board access: cannot open/lock/validate\n");
        return 0;
    }
    return 1;
}

static int check_board_history(void) {
    for (uint32_t b = 1; b <= CATALOG_MAX; b++) {
        if (catalog_exists(b) && catalog_parent(b) && !catalog_exists(catalog_parent(b))) {
            fprintf(stderr, "catalog: deleted parent\n");
            return 0;
        }
    }
    for (size_t i = 0; i < access_count; i++) {
        if (!article_was_on(access_at((uint32_t)i)->article, access_at((uint32_t)i)->board)) {
            fprintf(stderr, "board access: unknown article/location\n");
            return 0;
        }
    }
    return 1;
}

static int open_article_store(const char *path) {
    char side[sizeof(access_path)];
    if (!open_board_journals(path, side, sizeof(side))) {
        members_close();
        return 0;
    }
    db_open_cached(&article_db, path, "article-index", sizeof(Article));
    if (!open_store(path)) {
        fprintf(stderr, "board: cannot open/lock/validate store; original bytes retained\n");
        board_journal_close(&journal);
        members_close();
        return 0;
    }
    if (!check_board_history()) {
        board_journal_close(&journal);
        members_close();
        return 0;
    }
    strcpy(access_path, side);
    if (!moderation_open(path, article_count, board_of, article_was_on)) {
        fprintf(stderr, "moderation: cannot open/lock/validate journal; original bytes retained\n");
        board_journal_close(&journal);
        members_close();
        return 0;
    }
    if (!extras_open(path, article_count)) {
        fprintf(stderr, "extras: cannot open/lock/validate journal; original bytes retained\n");
        moderation_close();
        board_journal_close(&journal);
        members_close();
        return 0;
    }
    return 1;
}

static void rebuild_article_metadata(void) {
    for (uint32_t i = 1; i <= article_count; i++) {
        if (*extras_title(i)) {
            strcpy(article_at(i - 1)->title, extras_title(i));
            db_search_title(&article_db, i, extras_title(i));
        }
    }
    for (uint32_t i = 1; i <= article_count; i++) {
        if (*extras_author(i)) {
            strcpy(article_at(i - 1)->author, extras_author(i));
        }
    }
    for (uint32_t i = 0; i < article_count; i++) {
        uint32_t user = user_named(article_at(i)->author);
        if (user) {
            user_posts[user]++;
        }
    }
}

static void close_article_stores(void) {
    extras_close();
    moderation_close();
    members_close();
    board_journal_close(&journal);
}

static int open_board_services(const char *path, const char *members) {
    mail_files_config(members);
    if (!mailbox_open(members)) {
        fprintf(stderr, "mailbox: cannot open/lock/validate journal\n");
        close_article_stores();
        return 0;
    }
    if (!profile_store_open(members)) {
        fprintf(stderr, "profile: cannot open/validate journal\n");
        return 0;
    }
    if (!features_open(path)) {
        fprintf(stderr, "settings database: cannot open/recover\n");
        return 0;
    }
    if (!link_open()) {
        fprintf(stderr, "link: configuration or recovery failed\n");
        return 0;
    }
    for (uint32_t b = 1; b <= CATALOG_MAX; b++) {
        catalog_guest(b, (int)feature_setting("guest_boards", b));
    }
    if (!activity_open(path)) {
        fprintf(stderr, "activity: cannot open/lock/validate journal\n");
        mailbox_close();
        close_article_stores();
        return 0;
    }
    if (!access_prune(1)) {
        fprintf(stderr, "board access: retention failed\n");
        return 0;
    }
    /* Preserve the title refresh after settings recovery and access-log retention. */
    for (uint32_t id = 1; id <= article_count; id++) {
        if (*extras_title(id)) {
            strcpy(article_at(id - 1)->title, extras_title(id));
        }
    }
    return 1;
}

int board_start_config(const char *path, const char *members, const char *catalog,
                       const char *admins) {
    /* Check before the journal open routines can create missing sidecars. */
    if (!board_journal_sidecars_ready(path)) {
        fprintf(stderr, "board policy: missing required stage60 sidecar\n");
        return 0;
    }
    if (!open_member_catalog(path, members, catalog, admins) || !open_article_store(path)) {
        return 0;
    }
    rebuild_article_metadata();
    if (!open_board_services(path, members) || !board_completion_open()) {
        return 0;
    }
    if (!board_worker_start()) {
        board_completion_close();
        mail_files_close();
        mailbox_close();
        close_article_stores();
        return 0;
    }
    if (!vault_worker_start()) {
        running = 1;
        board_stop();
        return 0;
    }
    running = 1;
    return 1;
}

void board_stop(void) {
    if (!running) {
        return;
    }
    board_worker_join();
    vault_worker_stop();
    board_thread_clear(&threads);
    board_completion_close();
    if (!journal.failed && !move_journal.broken) {
        uint32_t meta[] = {article_count, (uint32_t)journal.version, (uint32_t)journal.format5};
        int sources[] = {journal.fd, move_journal.fd, extras_descriptor()};
        db_cache_store(&article_db, sources, 3, meta, sizeof(meta));
    }
    policy_close();
    dj_close(&move_journal);
    dj_close(&access_journal);
    db_close(&moves_db);
    db_close(&accesses_db);
    move_count = move_replayed = 0;
    access_count = 0;
    sqlite3_close(features_db);
    features_db = NULL;
    profile_store_close();
    catalog_close_changes();
    activity_close();
    mail_files_close();
    mailbox_close();
    extras_close();
    moderation_close();
    members_close();
    db_close(&article_db);
    board_journal_close(&journal);
    running = 0;
    article_count = 0;
    memset(user_posts, 0, sizeof(user_posts));
}
