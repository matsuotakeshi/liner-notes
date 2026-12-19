#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "runtime_limits.h"
#include "app_limits.h"
#include "activity.h"
/* Stage 2: single-owner board store, bounded asynchronous request queue. */
#include "board.h"
#include "board_request.h"
#include "board_mail.h"
#include "board_member.h"
#include "board_article.h"
#include "board_traversal.h"
#include "article_core.h"
#include "catalog_policy_core.h"
#include "catalog_group_core.h"
#include "board_topology_core.h"
#include "board_topology_repository.h"
#include "member_core.h"
#include "link_core.h"
#include "link_repository.h"
#include "authentication_core.h"
#include "authentication_form.h"
#include "authentication_repository.h"
#include "mail_core.h"
#include "mail_repository.h"
#include "article_repository.h"
#include "vault_bridge.h"
#include "vault_worker.h"
#include "wwiv_core.h"
#include "erika_k_core.h"
#include "identity_legacy.h"
#include "members.h"
#include "catalog.h"
#include "board_policy.h"
#include "durable.h"
#include "moderation.h"
#include "extras.h"
#include "profile_store.h"
#include "mailbox.h"
#include "chat_core.h"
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
#include <process.h>
static CRITICAL_SECTION mutex;
static CONDITION_VARIABLE condition;
static HANDLE worker;
#define LOCK() EnterCriticalSection(&mutex)
#define UNLOCK() LeaveCriticalSection(&mutex)
#define WAKE() WakeConditionVariable(&condition)
#define WAIT() SleepConditionVariableCS(&condition, &mutex, INFINITE)
#define SYNC(fd) _commit(fd)
#define CLOSE(fd) _close(fd)
#define READ(fd, b, n) _read(fd, b, (unsigned)(n))
#define WRITE(fd, b, n) _write(fd, b, (unsigned)(n))
#define SEEK(fd, n, w) _lseeki64(fd, n, w)
#else
#include <pthread.h>
#include <unistd.h>
#include <errno.h>
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t condition = PTHREAD_COND_INITIALIZER;
static pthread_t worker;
#define LOCK() pthread_mutex_lock(&mutex)
#define UNLOCK() pthread_mutex_unlock(&mutex)
#define WAKE() pthread_cond_signal(&condition)
#define WAIT() pthread_cond_wait(&condition, &mutex)
#define SYNC(fd) storage_sync(fd)
#define CLOSE(fd) storage_close(fd)
#define READ(fd, b, n) storage_read(fd, b, n)
#define WRITE(fd, b, n) storage_write(fd, b, n)
#define SEEK(fd, n, w) storage_seek(fd, n, w)
#endif
#include "store_limits.h"
/* Completion notifications wake the socket loop without busy polling. A full
 * pipe already represents pending work; notifications may safely coalesce. */
#ifndef _WIN32
static int completion_pipe[2] = {-1, -1};
static void completion_close(void) {
    for (unsigned i = 0; i < 2; i++)
        if (completion_pipe[i] >= 0) {
            close(completion_pipe[i]);
            completion_pipe[i] = -1;
        }
}
static int completion_open(void) {
    if (pipe(completion_pipe))
        return 0;
    for (unsigned i = 0; i < 2; i++)
        if (fcntl(completion_pipe[i], F_SETFL, O_NONBLOCK) ||
            fcntl(completion_pipe[i], F_SETFD, FD_CLOEXEC)) {
            completion_close();
            return 0;
        }
    return 1;
}
int board_completion_fd(void) {
    return completion_pipe[0];
}
void board_completion_notify(void) {
    if (completion_pipe[1] >= 0) {
        int saved = errno;
        char byte = 1;
        ssize_t n;
        do {
            n = write(completion_pipe[1], &byte, 1);
        } while (n < 0 && errno == EINTR);
        errno = saved;
    }
}
void board_completion_drain(void) {
    if (completion_pipe[0] >= 0) {
        char bytes[128];
        while (read(completion_pipe[0], bytes, sizeof(bytes)) > 0) {
        }
    }
}
#else
static int completion_open(void) {
    return 1;
}
static void completion_close(void) {
}
int board_completion_fd(void) {
    return -1;
}
void board_completion_notify(void) {
}
void board_completion_drain(void) {
}
#endif
uint32_t limit_articles, limit_mail, limit_user_posts;
#define QUEUE 32
/* Disk format: magic(8), then fixed-size records, explicit little endian.
   id,parent,title length,body length: 4 bytes each; title 80, body 1024,
   FNV-1a checksum 4. No compiler struct layout is written to disk. */
#define RECORD_SIZE (16 + BOARD_TITLE + 1024 + 4)
#define RECORD_MAX (16 + BOARD_TITLE + BOARD_BODY + 48)
typedef struct {
    uint32_t parent, root, depth, child, last_child, next, prev, replies, latest;
    uint64_t created;
    uint32_t board, origin;
    char author[33];
    char title[BOARD_TITLE + 1];
    uint64_t body_offset;
    uint32_t body_size;
} Article;
#include "db_index.h"
static DbIndex article_db;
static Article *article_at(uint64_t i) {
    return db_at(&article_db, i);
}
static uint32_t user_posts[(MEMBER_MAX + 1)];
static int version = 4, format5;
static uint32_t article_count;
static int store = -1, failed, ending, running, body_read_failed;
static ConferenceActor conference_sessions[CONNECTION_MAX];

void board_conference_session(int slot, unsigned long session, uint32_t user, uint32_t epoch) {
    if (!running || slot < 0 || slot >= CONNECTION_MAX)
        return;
    LOCK();
    conference_sessions[slot] = (ConferenceActor){session, slot, user, epoch};
    UNLOCK();
}
typedef struct UiSave {
    struct UiSave *next;
    uint64_t ticket;
    BoardRequest request;
} UiSave;
static UiSave *ui_head, *ui_tail;
typedef enum { JOB_FREE, JOB_PENDING, JOB_RUNNING, JOB_READY } BoardJobState;
static struct {
    BoardJobState state;
    uint64_t ticket;
    BoardRequest request;
    BoardResult result;
} jobs[QUEUE];
static uint64_t next_ticket;
static int on_board(uint32_t id, uint32_t board) {
    return id && id <= article_count && (*article_at(id - 1)).board == board;
}
static int unavailable(uint32_t id);
static int link_imported(uint32_t id);
static uint32_t get32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void put32(unsigned char *p, uint32_t n) {
    for (int i = 0; i < 4; i++)
        p[i] = (unsigned char)(n >> (8 * i));
}
static const char *article_body(const Article *);
static int require_v5(void);
#include "board_features.inc"
/* Derived visibility only: never alter descendants or their signed provenance.
 * The board owner thread invalidates this cache on every relevant mutation.
 * Iterative memoization keeps deep threads linear, without recursion. */
static unsigned char *visibility;
static size_t visibility_capacity, visibility_moves;
static uint32_t visibility_articles, visibility_moderation, visibility_extras;
static int unavailable(uint32_t id) {
    uint32_t moderation = moderation_count(), extras = extras_audit_count();
    if (!id || id > article_count)
        return 1;
    if (!store_reserve((void **)&visibility, &visibility_capacity, (size_t)article_count + 1, 1)) {
        body_read_failed = 1;
        return 1;
    }
    if (visibility_articles != article_count || visibility_moderation != moderation ||
        visibility_extras != extras || visibility_moves != move_count) {
        memset(visibility, 0, (size_t)article_count + 1);
        visibility_articles = article_count;
        visibility_moderation = moderation;
        visibility_extras = extras;
        visibility_moves = move_count;
    }
    uint32_t at = id;
    unsigned char state = 1;
    while (at) {
        if (at > article_count) {
            state = 2;
            break;
        }
        if (visibility[at]) {
            state = visibility[at] == 1 ? 1 : 2;
            break;
        }
        visibility[at] = 3;
        if (moderation_hidden(at) || extras_removed(at)) {
            state = 2;
            break;
        }
        at = article_at(at - 1)->parent;
    }
    at = id;
    while (at && at <= article_count && visibility[at] == 3) {
        visibility[at] = state;
        at = article_at(at - 1)->parent;
    }
    return state != 1;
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

static void index_article(uint32_t id) {
    Article *a = &(*article_at(id - 1));
    a->root = id;
    a->latest = id;
    if (a->parent) {
        Article *p = &(*article_at(a->parent - 1));
        a->root = p->root;
        a->depth = p->depth + 1;
        a->prev = p->last_child;
        if (p->last_child)
            (*article_at(p->last_child - 1)).next = id;
        else
            p->child = id;
        p->last_child = id;
        Article *root = &(*article_at(a->root - 1));
        root->replies++;
        root->latest = id;
    }
}
static uint32_t tree_next(uint32_t id) {
    if ((*article_at(id - 1)).child)
        return (*article_at(id - 1)).child;
    while (id) {
        if ((*article_at(id - 1)).next)
            return (*article_at(id - 1)).next;
        id = (*article_at(id - 1)).parent;
    }
    return 0;
}
uint32_t article_repository_tree_next(uint32_t id) {
    return tree_next(id);
}
static uint32_t board_of(uint32_t id) {
    return id && id <= article_count ? (*article_at(id - 1)).board : 0;
}
static const char *article_body(const Article *a) {
    static char body[BOARD_BODY + 1];
    if (failed || !db_read_text(store, a->body_offset, a->body_size, body, sizeof(body))) {
        failed = body_read_failed = 1;
        return "";
    }
    return body;
}
int article_repository_body(uint32_t id, char *body, size_t capacity) {
    if (!id || id > article_count || !body)
        return 0;
    const Article *a = article_at(id - 1);
    size_t length = a->body_size;
    if (capacity <= length)
        return 0;
    const char *text = article_body(a);
    if (failed || body_read_failed)
        return 0;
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
    if (!id || id > article_count)
        return -1;
    const char *body = article_body(article_at(id - 1));
    if (failed || body_read_failed)
        return -1;
    return strstr(body, query) != NULL;
}
static uint32_t checksum(const unsigned char *p, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++)
        h = (h ^ p[i]) * 16777619u;
    return h;
}
static int write_all(const void *data, size_t n) {
    const char *p = data;
    while (n) {
        int k = (int)WRITE(store, p, n);
        if (k <= 0)
            return 0;
        p += k;
        n -= (size_t)k;
    }
    return 1;
}
static int require_v5(void) {
    if (format5)
        return 1;
    if (version != 4 || failed)
        return 0;
    if (SEEK(store, 0, SEEK_SET) < 0 || !write_all("RTBOARD5", 8) || SYNC(store)) {
        failed = 1;
        return 0;
    }
    format5 = 1;
    return 1;
}
/* Return length actually read, or -1. Short final records are never discarded. */
static int read_record(void *data, size_t n) {
    char *p = data;
    size_t done = 0;
    while (done < n) {
        int k = (int)READ(store, p + done, n - done);
        if (k < 0)
            return -1;
        if (k == 0)
            break;
        done += (size_t)k;
    }
    return (int)done;
}
#ifndef _WIN32
/* Persist creation of the directory entry before accepting any posts. */
static int sync_store_parent(const char *path) {
    char *dir = strdup(path);
    if (!dir) {
        return 0;
    }
    char *slash = strrchr(dir, '/');
    if (slash) {
        if (slash == dir) {
            slash[1] = 0;
        } else {
            *slash = 0;
        }
    } else {
        free(dir);
        dir = strdup(".");
        if (!dir) {
            return 0;
        }
    }
    int d = open(dir, O_RDONLY);
    free(dir);
    if (d < 0) {
        return 0;
    }
    int sync_result = storage_sync(d);
    storage_close(d);
    return sync_result == 0;
}
#endif

/* The caller owns the store descriptor even if the lock or sync fails. */
static int lock_article_store(const char *path) {
#ifdef _WIN32
    store = _open(path, _O_RDWR | _O_CREAT | _O_BINARY, _S_IREAD | _S_IWRITE);
    OVERLAPPED ov = {0};
    if (store < 0) {
        return 0;
    }
    if (!LockFileEx((HANDLE)_get_osfhandle(store),
                    LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &ov)) {
        return 0;
    }
    return 1;
#else
    store = storage_open(path, O_RDWR | O_CREAT, 0600);
    struct flock lock = {0};
    lock.l_type = F_WRLCK;
    lock.l_whence = SEEK_SET;
    if (store < 0 || storage_lock(store, &lock)) {
        return 0;
    }
    return sync_store_parent(path);
#endif
}

/* A cache miss permits replay. Invalid metadata after a hit must fail startup. */
static int load_article_cache(const char *path) {
    uint32_t meta[3];
    char overlay[4096];
    snprintf(overlay, sizeof(overlay), "%s.extras", path);
    int extra_fd = storage_open(overlay, O_RDONLY, 0);
    int sources[] = {store, move_journal.fd, extra_fd};
    int cached = extra_fd >= 0 && db_cache_load(&article_db, sources, 3, meta, sizeof(meta));
    if (extra_fd >= 0) {
        CLOSE(extra_fd);
    }
    if (cached) {
        article_count = meta[0];
        version = (int)meta[1];
        format5 = (int)meta[2];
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

/* RTBOARD5 uses the version 4 record layout and a separate format flag. */
static int read_store_header(unsigned char *raw) {
    version = 4;
    format5 = 0;
    int n = read_record(raw, 8);
    if (n == 0) {
        if (!write_all("RTBOARD4", 8) || SYNC(store)) {
            return 0;
        }
    } else if (n == 8 && !memcmp(raw, "RTBOARD1", 8)) {
        version = 1;
    } else if (n == 8 && !memcmp(raw, "RTBOARD2", 8)) {
        version = 2;
    } else if (n == 8 && !memcmp(raw, "RTBOARD3", 8)) {
        version = 3;
    } else if (n == 8 && !memcmp(raw, "RTBOARD5", 8)) {
        format5 = 1;
    } else if (n != 8 || memcmp(raw, "RTBOARD4", 8)) {
        return 0;
    }
    return 1;
}

/* The first 16 bytes are already in raw. Validate the remainder before
 * indexing, then apply moves at this article ID before reading the next. */
static int replay_article(unsigned char *raw) {
    uint32_t encoded = get32(raw), parent = get32(raw + 4), tl = get32(raw + 8),
             bl = get32(raw + 12);
    int compact = (encoded & 0x80000000u) != 0;
    uint32_t id = encoded & 0x7fffffffu;
    if ((compact && version != 4) || bl > (compact ? BOARD_BODY : 1024u)) {
        return 0;
    }
    size_t base = compact ? 100 + bl : RECORD_SIZE;
    size_t record_size =
        base + (version >= 2 ? 8 : 0) + (version >= 3 ? 32 : 0) + (version == 4 ? 4 : 0);
    if (read_record(raw + 16, record_size - 16) != (int)record_size - 16) {
        return 0;
    }
    if (id != article_count + 1 || parent >= id || tl == 0 || tl > BOARD_TITLE || bl == 0 ||
        bl > BOARD_BODY || checksum(raw, record_size - 4) != get32(raw + record_size - 4) ||
        memchr(raw + 16, 0, tl) || memchr(raw + 16 + BOARD_TITLE, 0, bl)) {
        return 0;
    }
    Article *a = article_at(article_count++);
    a->parent = parent;
    memcpy(a->title, raw + 16, tl);
    a->body_size = bl;
    a->body_offset = (uint64_t)SEEK(store, 0, SEEK_CUR) - record_size + 96;
    if (version >= 2) {
        a->created = get32(raw + base - 4) | ((uint64_t)get32(raw + base) << 32);
        if (a->created > 253402300799ULL) {
            return 0;
        }
    }
    if (version >= 3) {
        memcpy(a->author, raw + base + 4, 32);
    }
    a->board = version == 4 ? get32(raw + base + 36) : 1;
    a->origin = a->board;
    if (!catalog_known(a->board) || (a->parent && article_at(a->parent - 1)->board != a->board)) {
        return 0;
    }
    db_search_set(&article_db, article_count, a->title, (const char *)raw + 96, bl);
    index_article(article_count);
    return moves_at(article_count);
}

static int rebuild_article_index(void) {
    db_reset(&article_db);
    db_search_open(&article_db);
    db_exec(
        &article_db,
        "DROP TABLE IF EXISTS locations;CREATE TABLE locations(id INTEGER,board INTEGER,PRIMARY KEY(id,board));");
    unsigned char raw[RECORD_MAX];
    if (!read_store_header(raw)) {
        return 0;
    }
    int n;
    while ((n = read_record(raw, 16)) != 0) {
        if (n != 16 || article_count >= CONTENT_ID_MAX || !replay_article(raw)) {
            return 0;
        }
    }
    return move_replayed == move_count;
}

static int open_store(const char *path) {
    if (!lock_article_store(path)) {
        return 0;
    }
    if (load_article_cache(path)) {
        if (article_count > CONTENT_ID_MAX || version < 1 || version > 4 || format5 > 1) {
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

static int conference_guest(const char *login) {
    const char guest[] = "guest";
    if (strlen(login) != sizeof(guest) - 1)
        return 0;
    for (unsigned i = 0; i < sizeof(guest) - 1; i++) {
        unsigned char ch = (unsigned char)login[i];
        if (ch >= 'A' && ch <= 'Z')
            ch = (unsigned char)(ch + 'a' - 'A');
        if (ch != (unsigned char)guest[i])
            return 0;
    }
    return 1;
}

static ConferenceStatus conference_identity(void *unused, const ConferenceActor *actor,
                                            ConferenceIdentity *who) {
    (void)unused;
    if (actor->slot < 0 || actor->slot >= CONNECTION_MAX)
        return CONFERENCE_EXPIRED;
    LOCK();
    ConferenceActor live = conference_sessions[actor->slot];
    UNLOCK();
    if (live.session != actor->session || live.user != actor->user || live.epoch != actor->epoch)
        return CONFERENCE_EXPIRED;

    IdentityProvider auth = identity_legacy_provider();
    Principal principal;
    if (!auth.resolve(auth.context, actor->user, actor->epoch, &principal) ||
        !members_active(actor->user) || members_pending(actor->user))
        return CONFERENCE_EXPIRED;
    const char *login = members_name(actor->user);
    const char *name = profile_value(actor->user, 0);
    if (strlen(name) > 80 || !chat_core_text_valid(name))
        name = login;
    snprintf(who->name, sizeof(who->name), "%s", name);
    who->guest = conference_guest(login);
    who->administrator = moderation_admin(actor->user);
    return CONFERENCE_OK;
}

static void conference_execute(const BoardRequest *q, BoardResult *r) {
    ConferenceActor actor = {q->session, q->slot, q->user, q->user_epoch};
    r->page.kind = OPERATION_PAGE_CONFERENCE;
    ConferenceStatus status = conference_run(features_db, conference_identity, NULL, &actor,
                                             &q->conference, &r->page.data.conference);
    if (status != CONFERENCE_OK)
        r->feedback.failed = 1;
}

static int append_article_record(uint32_t board, uint32_t parent, uint32_t user, const char *author,
                                 const char *title, const char *body, int remote,
                                 uint64_t remote_stamp, uint32_t *id) {
    *id = 0;
    size_t tl = strlen(title), bl = strlen(body);
    unsigned char raw[RECORD_MAX] = {0};
    int compact = bl > 1024;
    size_t base = compact ? 100 + bl : RECORD_SIZE;
    size_t record_size =
        base + (version >= 2 ? 8 : 0) + (version >= 3 ? 32 : 0) + (version == 4 ? 4 : 0);
    time_t clock_now = time(NULL);
    uint64_t stamp = remote                          ? remote_stamp
                     : version >= 2 && clock_now > 0 ? (uint64_t)clock_now
                                                     : 0;
    put32(raw, (article_count + 1) | (compact ? 0x80000000u : 0));
    put32(raw + 4, parent);
    put32(raw + 8, (uint32_t)tl);
    put32(raw + 12, (uint32_t)bl);
    memcpy(raw + 16, title, tl);
    memcpy(raw + 16 + BOARD_TITLE, body, bl);
    if (version >= 2) {
        put32(raw + base - 4, (uint32_t)stamp);
        put32(raw + base, (uint32_t)(stamp >> 32));
    }
    if (version >= 3)
        memcpy(raw + base + 4, author, strlen(author));
    if (version == 4)
        put32(raw + base + 36, board);
    put32(raw + record_size - 4, checksum(raw, record_size - 4));
    int64_t record_offset = SEEK(store, 0, SEEK_END);
    if (record_offset < 0 || !write_all(raw, record_size) || SYNC(store)) {
        failed = 1;
        return 0;
    }
    Article *a = &(*article_at(article_count++));
    a->parent = parent;
    strcpy(a->title, title);
    a->body_size = (uint32_t)bl;
    a->body_offset = (uint64_t)record_offset + 96;
    if (version >= 3)
        strcpy(a->author, author);
    a->board = board;
    a->origin = board;
    a->created = stamp;
    db_search_set(&article_db, article_count, a->title, body, bl);
    if (user && !remote)
        user_posts[user]++;
    index_article(article_count);
    *id = article_count;
    return 1;
}

int article_repository_posting_policy(uint32_t board, uint32_t user, ArticlePostingPolicy *out) {
    out->version = (unsigned)version;
    out->members_required = members_enabled();
    out->guest_allowed =
        !user && out->members_required ? (int)feature_setting("guest_boards", board) : 0;
    out->storage_failed = failed;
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
        !feature_setting("guest_boards", event->board))
        return LINK_POST_LOGIN;
    if (members_enabled() && version < 3)
        return LINK_POST_VERSION;
    if (failed)
        return LINK_POST_STORAGE;
    if (event->parent > article_count)
        return LINK_POST_PARENT;
    if (strlen(event->body) > ln_limit("BODY", BOARD_BODY))
        return LINK_POST_BODY;
    if (article_count >= CONTENT_ID_MAX || (limit_articles && article_count >= limit_articles))
        return LINK_POST_FULL;
    size_t tl = strlen(event->title), bl = strlen(event->body);
    if (!board_usage(event->board, 1, bl))
        return LINK_POST_FULL;
    if (!tl || tl > BOARD_TITLE || !bl || bl > BOARD_BODY)
        return LINK_POST_DRAFT;
    if (validate_only) {
        *id = article_count + 1;
        return LINK_OK;
    }
    if (bl > 1024 && version != 4)
        return LINK_POST_CAPACITY;
    if (!append_article_record(event->board, event->parent, actor->user, alias, event->title,
                               event->body, 1, event->created, id))
        return LINK_POST_UNCERTAIN;
    return LINK_OK;
}
#include "board_link.inc"
#include "link_adapter.inc"
int authentication_repository_healthy(void) {
    return !features_broken && !policy_broken() && !move_journal.broken && !access_journal.broken;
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
/* Preserve an allocated ID on partial failure. Only session setup may
 * promote the receipt from reserved to active. */
static void initial_registration_receipt(RegistrationReceipt *receipt,
                                         AuthenticationOutcome outcome, const char *account_name) {
    receipt->automatic = members_auto_ids();
    strcpy(receipt->login, account_name);
    if (*receipt->login) {
        receipt->status = outcome == AUTH_APPLICATION_PENDING ? REG_PENDING : REG_RESERVED;
    } else if (outcome == AUTH_REGISTRATION_CLOSED) {
        receipt->status = REG_CLOSED;
    } else if (outcome == AUTH_APPLICATION_INVALID) {
        receipt->status = REG_INVALID;
    } else if (outcome == AUTH_REJECTED) {
        receipt->status = REG_REJECTED;
    } else {
        receipt->status = REG_STORAGE;
    }
}

/* UI lookup is required. The other preferences have independent defaults. */
static void authenticated_session_result(const AuthenticationSession *a, AuthenticationMode mode,
                                         BoardResult *r) {
    MemberActor actor = {a->user, a->epoch};
    MemberOutcome preference = member_core_ui_get(&actor, r->ui_profile);
    if (preference != MEMBER_CORE_OK) {
        board_member_result(preference, r);
        return;
    }
    if (member_core_language_get(&actor, r->display_language) != MEMBER_CORE_OK) {
        r->display_language[0] = 0;
    }
    if (member_core_theme_get(&actor, &r->saved_theme) != MEMBER_CORE_OK) {
        r->saved_theme = DISPLAY_THEME_UNSET;
    }
    if (member_core_charset_get(&actor, &r->saved_charset) != MEMBER_CORE_OK) {
        r->saved_charset = CHARSET_UNSET;
    }
    if (mode == AUTH_REGISTER) {
        r->registration.status = REG_ACTIVE;
    }
    r->auth = (int)a->user;
    r->user_epoch = a->epoch;
    r->mail_notice = a->mail_unread;
    r->mail_draft_notice = a->mail_draft;
    r->mail_notify_user = a->user;
    r->mail_notify_deny = a->mail_deny;
    r->mail_notify_revision = a->mail_revision;
    r->chat_admin = a->admin;
    r->chat_user = a->user;
    r->chat_preferences = a->chat;
    strcpy(r->chat_login, a->login);
    strcpy(r->chat_name, a->handle);
    r->menu_mode = a->menu_mode;
    r->preferences = a->preferences;
    r->language = a->language;
    r->pager = a->pager;
    r->saved_draft_notice = a->saved_draft;
    r->unread_articles_notice = a->unread_articles;
    r->unread_boards_notice = a->unread_boards;
    r->birthday = a->birthday;
    snprintf(r->text, sizeof(r->text), "LOGGED IN %s\r\n", a->login);
}

/* Keep the legacy distinction between an authentication failure (-1)
 * and a storage failure that leaves the session identity untouched (0). */
static void authentication_failure(AuthenticationOutcome outcome, const char *account_name,
                                   BoardResult *r) {
    switch (outcome) {
    case AUTH_APPLICATION_STORAGE:
        r->feedback.failed = 1;
        snprintf(r->text, sizeof(r->text), "ERR application storage; account %s reserved\r\n",
                 account_name);
        break;
    case AUTH_REGISTRATION_CLOSED:
        board_fail(r, "ERR registration closed\r\n");
        break;
    case AUTH_APPLICATION_INVALID:
        board_fail(r, "ERR application values\r\n");
        break;
    case AUTH_MODERATION_STORAGE:
        board_fail(r, "ERR moderation storage unavailable\r\n");
        break;
    case AUTH_BOARD_STORAGE:
        r->auth = 0;
        board_fail(r, "ERR board policy storage\r\n");
        break;
    case AUTH_EXTRAS_STORAGE:
        r->auth = 0;
        board_fail(r, "ERR extras storage\r\n");
        break;
    case AUTH_MEMBER_STORAGE:
        r->auth = 0;
        board_fail(r, "ERR member storage unavailable\r\n");
        break;
    default:
        board_fail(r, "ERR authentication\r\n");
        break;
    }
}

static void authentication_execute(const BoardRequest *q, BoardResult *r) {
    AuthenticationDecodedForm decoded;
    AuthenticationRequest request = {.mode = q->op == BOARD_SSH_KEY ? AUTH_SSH_KEY
                                             : q->op == 'g'         ? AUTH_REGISTER
                                                                    : AUTH_LOGIN,
                                     .login = q->username,
                                     .password = q->password};
    if (request.mode == AUTH_REGISTER) {
        authentication_form_decode(q->body, &decoded);
        request.form = &decoded.form;
    }
    AuthenticationResult result;
    AuthenticationOutcome outcome = authentication_core(&request, &result);
    if (request.mode == AUTH_REGISTER) {
        OPENSSL_cleanse(&decoded, sizeof(decoded));
        initial_registration_receipt(&r->registration, outcome, result.account_name);
    }
    r->auth = -1;
    switch (outcome) {
    case AUTHENTICATED:
        authenticated_session_result(&result.session, request.mode, r);
        break;
    case AUTH_APPLICATION_PENDING:
        if (result.automatic_id) {
            snprintf(r->text, sizeof(r->text), "APPLICATION SAVED %s\r\n", result.account_name);
        } else {
            strcpy(r->text, "APPLICATION SAVED\r\n");
        }
        break;
    default:
        authentication_failure(outcome, result.account_name, r);
        break;
    }
}

/* Binary mail uses the mail switch. Personal transfers do not require the vault. */
static int request_feature_enabled(const BoardRequest *q) {
    if (q->op == 'm' || q->op == BOARD_MAIL_TRANSFER ||
        (q->op == '@' && q->action == BOARD_BINARY_MAIL)) {
        return board_feature_enabled("mail");
    }
    if (q->op == '&') {
        return board_feature_enabled("chat");
    }
    if (q->op == '@' && q->action == BOARD_BINARY_PERSONAL) {
        return 1;
    }
    return !strchr("@Y$^", q->op) || board_feature_enabled("vault");
}

static int request_available(const BoardRequest *q, BoardResult *r) {
    if (features_broken || policy_broken() || move_journal.broken || access_journal.broken) {
        board_fail(r, "ERR board policy storage\r\n");
        return 0;
    }
    if (extras_broken() || profile_store_broken()) {
        board_fail(r, "ERR extras storage\r\n");
        return 0;
    }
    if (members_broken()) {
        board_fail(r, "ERR member storage unavailable\r\n");
        return 0;
    }
    if (!request_feature_enabled(q)) {
        board_fail(r, "ERR feature disabled\r\n");
        return 0;
    }
    return 1;
}

/* These services have their own checks. A rejected request is still handled
 * and must never fall through to the board operations below. */
static int dispatch_service(const BoardRequest *q, BoardResult *r) {
    switch (q->op) {
    case '}':
        advanced_execute(q, r);
        break;
    case BOARD_WWIV:
        board_wwiv_execute(q, r);
        break;
    case BOARD_ERIKA:
        board_erika_execute(q, r);
        break;
    case BOARD_NOTE_VIEW:
        board_note_execute(q, r);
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
        conference_execute(q, r);
        break;
    case BOARD_LINK:
        link_execute(q, r);
        break;
    case '(':
        board_features(q, r);
        break;
    case '?':
        if (q->action != 'M') {
            return 0;
        }
        board_mail_sysop(q, r);
        break;
    case '!':
        activity_execute(q, r);
        break;
    default:
        return board_member_service(q, r);
    }
    return 1;
}

static void execute_mail_request(const BoardRequest *q, BoardResult *r) {
    if (!members_name(q->user)) {
        board_fail(r, "ERR login required\r\n");
        return;
    }
    board_mail_execute(q, r);
}

static void kick_chat_member(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    MemberChatKick removal;
    MemberOutcome result = member_core_chat_kick(&actor, q->body, &removal);
    if (result != MEMBER_CORE_OK) {
        r->chat_action = '!';
        if (result == MEMBER_CORE_NOT_FOUND) {
            board_fail(r, "ERR member not found\r\n");
        } else {
            board_member_result(result, r);
        }
        return;
    }
    r->chat_action = 'K';
    r->chat_kick_user = removal.user;
    strcpy(r->chat_login, removal.name);
    strcpy(r->text, removal.name);
}

static void execute_chat_request(const BoardRequest *q, BoardResult *r) {
    Principal p = {0};
    IdentityProvider identity = identity_legacy_provider();
    if (!identity.resolve(identity.context, q->user, q->user_epoch, &p)) {
        board_fail(r, "ERR login required\r\n");
        return;
    }
    if (q->action == 'K') {
        kick_chat_member(q, r);
        return;
    }
    ChatPreferenceAction action = CHAT_PREF_QUERY;
    const char *login = NULL;
    if (q->action == 'p') {
        if (q->number > CHAT_PREF_UNMUTE) {
            board_fail(r, "ERR command\r\n");
            return;
        }
        action = (ChatPreferenceAction)q->number;
        if (action == CHAT_PREF_MUTE || action == CHAT_PREF_UNMUTE) {
            login = q->body;
        }
    } else if (q->action == 'P') {
        if (!strcmp(q->body, "/MUTES")) {
            action = CHAT_PREF_QUERY;
        } else if (!strcmp(q->body, "/TALK ON")) {
            action = CHAT_PREF_RECEIVE_ON;
        } else if (!strcmp(q->body, "/TALK OFF")) {
            action = CHAT_PREF_RECEIVE_OFF;
        } else if (!strncmp(q->body, "/MUTE ", 6)) {
            action = CHAT_PREF_MUTE;
            login = q->body + 6;
        } else if (!strncmp(q->body, "/UNMUTE ", 8)) {
            action = CHAT_PREF_UNMUTE;
            login = q->body + 8;
        } else {
            r->chat_action = 'E';
            return;
        }
    }
    MemberActor actor = {q->user, q->user_epoch};
    MemberOutcome result =
        member_core_chat_preferences(&actor, action, login, &r->chat_preferences);
    if (result != MEMBER_CORE_OK) {
        if (result == MEMBER_CORE_INVALID && q->action != 'p') {
            r->chat_action = 'E';
        } else {
            board_member_result(result, r);
        }
        return;
    }
    r->chat_user = q->user;
    r->chat_action = q->action;
    r->chat_target = q->chat_target;
    r->chat_generation = q->chat_generation;
    snprintf(r->chat_login, sizeof(r->chat_login), "%s", members_name(q->user));
    const char *name = profile_value(q->user, 0);
    snprintf(r->chat_name, sizeof(r->chat_name), "%s", *name ? name : r->chat_login);
    snprintf(r->text, sizeof(r->text), "%s", q->body);
}

static void execute_vault_request(const BoardRequest *q, BoardResult *r) {
    Principal p = {0};
    IdentityProvider identity = identity_legacy_provider();
    if (!identity.resolve(identity.context, q->user, q->user_epoch, &p)) {
        board_fail(r, "ERR login required\r\n");
        return;
    }
    memcpy(p.vault_grants, q->vault_grants, sizeof(p.vault_grants));
    if (q->op == '@') {
        r->binary_enter = 1;
        return;
    }
    BoardRequest copy = *q;
    if (q->op == 'Y' && (q->action == VAULT_CMD_OWNER || q->action == VAULT_CMD_BOARDSIGOP)) {
        Principal target = {0};
        if (q->cursor &&
            !identity.resolve(identity.context, q->cursor, moderation_epoch(q->cursor), &target)) {
            board_fail(r, "ERR no member\r\n");
            return;
        }
        if (q->action == VAULT_CMD_OWNER) {
            if (!q->cursor) {
                board_fail(r, "ERR no member\r\n");
                return;
            }
            strcpy(copy.body, target.subject);
        } else {
            snprintf(copy.body, sizeof(copy.body), "%s|%s", q->title, target.subject);
        }
    }
    if (vault_worker_submit(&copy, &p)) {
        r->deferred = 1;
    } else {
        board_fail(r, "ERR vault busy\r\n");
    }
}

static void execute_draft(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = {q->user, q->user_epoch, q->board_grants};
    ArticleDraftView draft = {0};
    uint32_t revision = 0;
    ArticleOutcome result;
    if (q->op == 'd') {
        result = article_draft_status(&actor, &revision);
    } else if (q->op == 'X') {
        result = article_draft_remove(&actor, q->cursor, &revision);
    } else if (q->op == 'w') {
        result = article_draft_save(&actor, q->board, q->number, q->title, q->body, q->cursor,
                                    &revision);
    } else {
        result = article_draft_resume(&actor, &draft, r->draft_body, sizeof(r->draft_body));
    }
    if (result != ARTICLE_OK) {
        board_post_result(result, r);
        return;
    }
    if (q->op == 'X') {
        strcpy(r->text, "DRAFT REMOVED\r\n");
    } else if (q->op == 'w') {
        r->draft_revision = revision;
        snprintf(r->text, sizeof(r->text), "DRAFT STORED %u\r\n", revision);
    } else if (q->op == 'd') {
        r->draft_revision = revision;
        if (revision) {
            snprintf(r->text, sizeof(r->text), "DRAFT STORED %u\r\n", revision);
        } else {
            strcpy(r->text, "DRAFT NONE\r\n");
        }
    } else if (!draft.revision) {
        strcpy(r->text, "DRAFT NONE\r\n");
    } else {
        r->draft_loaded = 1;
        r->draft_revision = draft.revision;
        r->draft_parent = draft.parent;
        r->board = draft.board;
        r->editing = 1;
        strcpy(r->draft_title, draft.title);
        strcpy(r->text, "DRAFT RESUMED\r\n");
    }
}

static void dispatch_operation(const BoardRequest *q, BoardResult *r) {
    switch (q->op) {
    case BOARD_MAIL_TRANSFER:
    case 'm':
        execute_mail_request(q, r);
        return;
    case '&':
        execute_chat_request(q, r);
        return;
    case '@':
    case 'Y':
    case '$':
    case '^':
        execute_vault_request(q, r);
        return;
    case 'Z':
        if (!board_article_extra(q, r)) {
            board_member_extra(q, r);
        }
        return;
    case 'd':
    case 'w':
    case 'o':
    case 'X':
        execute_draft(q, r);
        return;
    default:
        if (!board_member_execute(q, r)) {
            board_article_execute(q, r);
        }
    }
}

static void execute(const BoardRequest *q, BoardResult *r) {
    memset(r, 0, sizeof(*r));
    r->structured = q->structured;
    r->session = q->session;
    r->slot = q->slot;
    r->zcontrol = q->zcontrol;
    r->saved_charset = CHARSET_UNSET;
    r->feedback.charset_reply = q->op == BOARD_SAVE_CHARSET;
    r->feedback.display_theme_reply = q->op == 'V' && q->number == BOARD_PREF_SAVE_THEME;
    policy_context(q->board_grants);
    /* Reply routing is required even when storage or session validation fails. */
    if (!request_available(q, r)) {
        return;
    }
    if (q->op == 'a' || q->op == 'g' || q->op == BOARD_SSH_KEY) {
        authentication_execute(q, r);
        return;
    }
    if (q->user && (moderation_suspended(q->user) || q->user_epoch != moderation_epoch(q->user))) {
        r->revoked = 1;
        board_fail(r, "ERR session revoked\r\n");
        return;
    }
    if (dispatch_service(q, r)) {
        return;
    }
    if (strchr("hri", q->op) && !catalog_manage(q->board, q->user)) {
        board_fail(r, "ERR admin required\r\n");
        return;
    }
    if (moderation_broken()) {
        board_fail(r, "ERR moderation storage unavailable\r\n");
        return;
    }
    dispatch_operation(q, r);
}

static int oldest_pending_job(void) {
    int job = -1;
    for (int i = 0; i < QUEUE; i++) {
        if (jobs[i].state == JOB_PENDING && (job < 0 || jobs[i].ticket < jobs[job].ticket)) {
            job = i;
        }
    }
    return job;
}

static UiSave *take_disconnect_save(int job) {
    if (!ui_head || (job >= 0 && ui_head->ticket >= jobs[job].ticket)) {
        return NULL;
    }
    UiSave *save = ui_head;
    ui_head = save->next;
    if (!ui_head) {
        ui_tail = NULL;
    }
    return save;
}

static void finish_disconnect_save(UiSave *save) {
    BoardResult *result = calloc(1, sizeof(*result));
    if (result) {
        execute(&save->request, result);
        if (!result->feedback.preferences_saved && !result->revoked) {
            fprintf(stderr, "disconnect preferences: %s", result->text);
        }
        free(result);
    } else {
        fprintf(stderr, "disconnect preferences: allocation failed\n");
    }
    free(save);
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
static void process_board_job(BoardRequest *q, BoardResult *r) {
    body_read_failed = 0;
    execute(q, r);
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

#ifdef _WIN32
static unsigned __stdcall work(void *unused)
#else
static void *work(void *unused)
#endif
{
    (void)unused;
    LOCK();
    for (;;) {
        /* Both queues use next_ticket. Select under the lock and drain before stopping. */
        int job = oldest_pending_job();
        UiSave *save = take_disconnect_save(job);
        if (save) {
            UNLOCK();
            finish_disconnect_save(save);
            LOCK();
            continue;
        }
        if (job < 0) {
            if (ending) {
                break;
            }
            WAIT();
            continue;
        }
        jobs[job].state = JOB_RUNNING;
        UNLOCK();
        process_board_job(&jobs[job].request, &jobs[job].result);
        LOCK();
        /* A deferred request completes through the vault worker. */
        jobs[job].state = jobs[job].result.deferred ? JOB_FREE : JOB_READY;
        if (jobs[job].state == JOB_READY) {
            board_completion_notify();
        }
    }
    UNLOCK();
#ifdef _WIN32
    return 0;
#else
    return NULL;
#endif
}

int board_start(const char *path, const char *members, const char *catalog) {
    return board_start_config(path, members, catalog, NULL);
}

static int check_board_sidecars(const char *path) {
    /* A stage60 store must not silently lose protection or moves when a sidecar
     * was omitted from a backup/restore. Check before dj_open can create it. */
    char marker[8];
    int needs_sidecars = storage_probe(path, marker, 8) && !memcmp(marker, "RTBOARD5", 8);
    if (!needs_sidecars) {
        return 1;
    }
    const char *suffixes[] = {".boardpolicy", ".boardmoves", ".boardaccess"};
    for (size_t i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); i++) {
        char required[4096];
        struct stat st;
        int n = snprintf(required, sizeof(required), "%s%s", path, suffixes[i]);
        if (n <= 0 || (size_t)n >= sizeof(required) || storage_stat(required, &st) ||
            !S_ISREG(st.st_mode) || st.st_size < 8) {
            fprintf(stderr, "board policy: missing required stage60 sidecar\n");
            return 0;
        }
    }
    return 1;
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
        if (store >= 0) {
            CLOSE(store);
        }
        store = -1;
        members_close();
        return 0;
    }
    if (!check_board_history()) {
        return 0;
    }
    strcpy(access_path, side);
    if (!moderation_open(path, article_count, board_of, article_was_on)) {
        fprintf(stderr, "moderation: cannot open/lock/validate journal; original bytes retained\n");
        CLOSE(store);
        store = -1;
        members_close();
        return 0;
    }
    if (!extras_open(path, article_count)) {
        fprintf(stderr, "extras: cannot open/lock/validate journal; original bytes retained\n");
        moderation_close();
        CLOSE(store);
        store = -1;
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
    CLOSE(store);
    store = -1;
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

static int start_board_worker(void) {
    if (!completion_open()) {
        return 0;
    }
    memset(conference_sessions, 0, sizeof(conference_sessions));
#ifdef _WIN32
    InitializeCriticalSection(&mutex);
    InitializeConditionVariable(&condition);
    worker = (HANDLE)_beginthreadex(NULL, 32 * 1024 * 1024, work, NULL, 0, NULL);
    if (!worker) {
        mail_files_close();
        mailbox_close();
        close_article_stores();
        DeleteCriticalSection(&mutex);
        return 0;
    }
#else
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 32 * 1024 * 1024);
    int created = pthread_create(&worker, &attr, work, NULL);
    pthread_attr_destroy(&attr);
    if (created) {
        completion_close();
        mail_files_close();
        mailbox_close();
        close_article_stores();
        return 0;
    }
#endif
    return 1;
}

int board_start_config(const char *path, const char *members, const char *catalog,
                       const char *admins) {
    if (!check_board_sidecars(path) || !open_member_catalog(path, members, catalog, admins) ||
        !open_article_store(path)) {
        return 0;
    }
    rebuild_article_metadata();
    if (!open_board_services(path, members) || !start_board_worker()) {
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

int board_save_disconnect(const BoardRequest *q) {
    if (!running || !q->user) {
        return 1;
    }
    UiSave *save = calloc(1, sizeof(*save));
    if (!save) {
        return 0;
    }
    save->request = *q;
    LOCK();
    save->ticket = next_ticket++;
    if (ui_tail) {
        ui_tail->next = save;
    } else {
        ui_head = save;
    }
    ui_tail = save;
    WAKE();
    UNLOCK();
    return 1;
}
int board_submit(const BoardRequest *q) {
    if (!running) {
        return 0;
    }
    LOCK();
    for (int i = 0; i < QUEUE; i++) {
        if (jobs[i].state == JOB_FREE) {
            jobs[i].request = *q;
            jobs[i].state = JOB_PENDING;
            jobs[i].ticket = next_ticket++;
            WAKE();
            UNLOCK();
            return 1;
        }
    }
    UNLOCK();
    return 0;
}
int board_poll(BoardResult *r) {
    if (!running) {
        return 0;
    }
    LOCK();
    for (int i = 0; i < QUEUE; i++) {
        if (jobs[i].state == JOB_READY) {
            *r = jobs[i].result;
            jobs[i].state = JOB_FREE;
            UNLOCK();
            return 1;
        }
    }
    UNLOCK();
    return vault_worker_poll(r);
}
void board_stop(void) {
    if (!running)
        return;
    LOCK();
    ending = 1;
    WAKE();
    UNLOCK();
#ifdef _WIN32
    WaitForSingleObject(worker, INFINITE);
    CloseHandle(worker);
    DeleteCriticalSection(&mutex);
#else
    pthread_join(worker, NULL);
#endif
    vault_worker_stop();
    free(visibility);
    visibility = NULL;
    visibility_capacity = 0;
    visibility_articles = visibility_moderation = visibility_extras = 0;
    visibility_moves = 0;
    completion_close();
    if (!failed && !move_journal.broken) {
        uint32_t meta[] = {article_count, (uint32_t)version, (uint32_t)format5};
        int sources[] = {store, move_journal.fd, extras_descriptor()};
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
    CLOSE(store);
    running = 0;
    article_count = 0;
    memset(user_posts, 0, sizeof(user_posts));
}

static unsigned disabled_features;
static unsigned feature_bit(const char *name) {
    return !strcmp(name, "chat")    ? 1u
           : !strcmp(name, "mail")  ? 2u
           : !strcmp(name, "vault") ? 4u
                                    : 0u;
}
int board_disable_feature(const char *name) {
    unsigned bit = feature_bit(name);
    if (!bit)
        return 0;
    disabled_features |= bit;
    return 1;
}
int board_feature_enabled(const char *name) {
    unsigned bit = feature_bit(name);
    return bit && !(disabled_features & bit);
}
