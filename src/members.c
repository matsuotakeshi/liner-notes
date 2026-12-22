#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "record_bytes.h"
#include "group_bits.h"
#include "runtime_limits.h"
#include "terminal_limits.h"
#include "preference_record.h"
#include "app_limits.h"
/* Single board-worker ownership. Append-only account/read-state journal. */
#include "members.h"
#include "member_keys.h"
int members_rtbbs_policy;
#include "store_limits.h"
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/crypto.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#define OPEN(p) _open(p, _O_RDWR | _O_CREAT | _O_BINARY, _S_IREAD | _S_IWRITE)
#define READ _read
#define WRITE _write
#define CLOSE _close
#define SYNC _commit
#define SEEK _lseeki64
#else
#include <unistd.h>
#define OPEN(p) storage_open(p, O_RDWR | O_CREAT, 0600)
#define READ storage_read
#define WRITE storage_write
#define CLOSE storage_close
#define SYNC storage_sync
#define SEEK storage_seek
#endif
#define USERS MEMBER_MAX
#define ITERATIONS 600000
typedef struct {
    uint32_t board, parent, revision, length;
    uint64_t offset;
    char title[81];
} DraftIndex;
typedef struct {
    DraftIndex draft;
    int level, pending, deleted;
    uint32_t removed_actor;
    uint64_t removed_time;
    uint32_t groups, group_high[3];
    unsigned columns, rows, aux;
    int editor;
    uint32_t mail_notify_revision, chat_revision, muted[32];
    int mail_notify_deny, chat_deny;
    int preferences, language, pager;
    char name[33];
    unsigned char salt[16], hash[32];
    uint32_t last_seen;
} User;
#include "db_index.h"
static DbIndex account_db, seen_db;
static User *user_at(uint64_t i) {
    return db_at(&account_db, i);
}
static unsigned char *seen_page(uint32_t u, uint32_t article) {
    return db_at(&seen_db, ((uint64_t)u << 32) | (article / 4096));
}

static char first_id[33];
static uint32_t count;
static int automatic_ids, detailed_form;
static char id_prefix[25] = "u";
static unsigned id_digits = 6;
int members_id_format(const char *prefix, unsigned digits) {
    if (strlen(prefix) > 24 || digits < 1 || digits > 8 ||
        strspn(prefix, "abcdefghijklmnopqrstuvwxyz0123456789_-") != strlen(prefix))
        return 0;
    strcpy(id_prefix, prefix);
    id_digits = digits;
    return 1;
}
void members_registration_form(int enabled) {
    detailed_form = enabled;
}
int members_detailed_form(void) {
    return detailed_form;
}
void members_id_mode(int automatic) {
    automatic_ids = automatic;
}
int members_auto_ids(void) {
    return automatic_ids;
}
uint32_t members_find(const char *name) {
    if (!account_db.sql)
        return 0;
    sqlite3_stmt *q = NULL;
    if (sqlite3_prepare_v2(account_db.sql, "SELECT id FROM names WHERE name=?", -1, &q, NULL) !=
        SQLITE_OK)
        db_die(&account_db);
    sqlite3_bind_text(q, 1, name, -1, SQLITE_STATIC);
    int rc = sqlite3_step(q);
    uint32_t id = rc == SQLITE_ROW ? (uint32_t)sqlite3_column_int(q, 0) : 0;
    if (rc != SQLITE_ROW && rc != SQLITE_DONE)
        db_die(&account_db);
    sqlite3_finalize(q);
    return id;
}
static void remember_name(const char *name, uint32_t id) {
    sqlite3_stmt *q = NULL;
    if (sqlite3_prepare_v2(account_db.sql, "INSERT INTO names VALUES(?,?)", -1, &q, NULL) !=
        SQLITE_OK)
        db_die(&account_db);
    sqlite3_bind_text(q, 1, name, -1, SQLITE_STATIC);
    sqlite3_bind_int(q, 2, (int)id);
    if (sqlite3_step(q) != SQLITE_DONE)
        db_die(&account_db);
    sqlite3_finalize(q);
}
static int fd = -1, broken, registration, profile_required;
int members_registration_mode(void) {
    return registration;
}
void members_registration(int mode) {
    registration = mode;
}
static uint32_t crc(const unsigned char *p) {
    return record_fnv1a(p, 124);
}
static int valid_name(const char *s) {
    size_t n = strlen(s);
    if (!n || n > 32)
        return 0;
    for (size_t i = 0; i < n; i++)
        if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') || s[i] == '_' ||
              s[i] == '-'))
            return 0;
    return 1;
}
int members_first_id(const char *name) {
    if (*name && !valid_name(name))
        return 0;
    strcpy(first_id, name);
    return 1;
}
static int append_size(unsigned char *row, size_t size) {
    if (broken || SEEK(fd, 0, SEEK_END) < 0)
        return 0;
    record_put32(row + size - 4, record_fnv1a(row, size - 4));
    size_t offset = 0;
    while (offset < size) {
        int n = (int)WRITE(fd, row + offset, (unsigned)(size - offset));
        if (n <= 0) {
            broken = 1;
            return 0;
        }
        offset += (size_t)n;
    }
    if (SYNC(fd)) {
        broken = 1;
        return 0;
    }
    return 1;
}
static int append(unsigned char *row) {
    return append_size(row, 128);
}

/** Check reserved bytes and field padding over a half-open range. */
static int zero_range(const unsigned char *row, size_t first, size_t end) {
    for (size_t i = first; i < end; i++) {
        if (row[i]) {
            return 0;
        }
    }
    return 1;
}

/** Both the writer and journal replay require a nonempty title and complete CRLF lines.
 * Lengths exclude terminators. Replay supplies byte spans without any terminator.
 */
static int valid_draft(uint32_t board, uint32_t parent, const unsigned char *title,
                       size_t title_len, const unsigned char *body, size_t body_len) {
    if (!board || board > 10000 || parent > CONTENT_ID_MAX || !title_len || title_len > 80 ||
        body_len > CONTENT_BODY) {
        return 0;
    }
    for (size_t i = 0; i < title_len; i++) {
        if (title[i] < 32 || title[i] == 127) {
            return 0;
        }
    }
    for (size_t i = 0; i < body_len; i++) {
        if (body[i] == '\r') {
            if (i + 1 >= body_len || body[i + 1] != '\n') {
                return 0;
            }
            i++;
        } else if (body[i] < 32 || body[i] == 127) {
            return 0;
        }
    }
    return !body_len || (body_len >= 2 && body[body_len - 2] == '\r' && body[body_len - 1] == '\n');
}

enum {
    DRAFT_FIXED_LIMIT = 1024,
    DRAFT_FIXED_SIZE = 1152,
    DRAFT_TITLE_OFFSET = 32,
    DRAFT_BODY_OFFSET = 112
};

/** The checksum follows the payload, with zero padding up to the minimum record size. */
static size_t draft_row_size(unsigned char tag, size_t body_len) {
    if (tag == 'D') {
        return DRAFT_FIXED_SIZE;
    }
    size_t size = DRAFT_BODY_OFFSET + body_len + 4;
    return size < 128 ? 128 : size;
}

/** The first 128 bytes are already in row. Bound the continuation before reading it.
 * D is fixed-width. A compacted d may also contain a short body.
 */
static int replay_draft(unsigned char *row) {
    uint32_t length = record_get32(row + 24);
    if (length > (row[0] == 'D' ? DRAFT_FIXED_LIMIT : CONTENT_BODY)) {
        return 0;
    }
    size_t size = draft_row_size(row[0], length);
    size_t have = 128;
    while (have < size) {
        int received = (int)READ(fd, row + have, (unsigned)(size - have));
        if (received <= 0) {
            return 0;
        }
        have += (size_t)received;
    }
    uint32_t id = record_get32(row + 4);
    if (record_fnv1a(row, size - 4) != record_get32(row + size - 4) || !id || id > count ||
        row[1] > 1 || row[2] || row[3]) {
        return 0;
    }
    DraftIndex *draft = &user_at(id - 1)->draft;
    uint32_t revision = record_get32(row + 16);
    uint32_t title_len = record_get32(row + 20);
    if (draft->revision == UINT32_MAX || revision != draft->revision + 1 || title_len > 80 ||
        length > CONTENT_BODY || !zero_range(row, 28, DRAFT_TITLE_OFFSET) ||
        !zero_range(row, DRAFT_TITLE_OFFSET + title_len, DRAFT_BODY_OFFSET) ||
        !zero_range(row, DRAFT_BODY_OFFSET + length, size - 4)) {
        return 0;
    }
    uint32_t board = record_get32(row + 8);
    uint32_t parent = record_get32(row + 12);
    if (row[1]) {
        if (!valid_draft(board, parent, row + DRAFT_TITLE_OFFSET, title_len,
                         row + DRAFT_BODY_OFFSET, length)) {
            return 0;
        }
    } else if (board || parent || title_len || length) {
        return 0;
    }
    memset(draft, 0, sizeof(*draft));
    draft->revision = revision;
    draft->board = board;
    draft->parent = parent;
    memcpy(draft->title, row + DRAFT_TITLE_OFFSET, title_len);
    draft->length = length;
    draft->offset = (uint64_t)SEEK(fd, 0, SEEK_CUR) - size + DRAFT_BODY_OFFSET;
    return 1;
}

/* Journal timestamps are stored as low and high little-endian words, even on i386. */
#define MEMBER_TIME_MAX UINT64_C(253402300799)

/** Replay refers to previously allocated IDs, including retired accounts. */
static int allocated_id(uint32_t id) {
    return id && id <= count;
}

static void copy_credentials(User *user, const unsigned char *row) {
    memcpy(user->salt, row + 40, sizeof(user->salt));
    memcpy(user->hash, row + 56, sizeof(user->hash));
}

static int replay_account(const unsigned char *row, uint32_t id) {
    if (id != count + 1 || count == USERS || row[1] != (row[0] == 'J') ||
        record_get32(row + 88) != ITERATIONS) {
        return 0;
    }
    char name[33] = {0};
    memcpy(name, row + 8, 32);
    if (!valid_name(name) || members_find(name)) {
        return 0;
    }
    remember_name(name, id);
    User *user = user_at(count);
    user->level = 2;
    user->pending = row[1];
    strcpy(user->name, name);
    copy_credentials(user, row);
    count++;
    return 1;
}

static int replay_rights(const unsigned char *row, uint32_t id) {
    if (!allocated_id(record_get32(row + 16)) || row[8] > 5 || !zero_range(row, 1, 4) ||
        !zero_range(row, 9, 12) || !zero_range(row, 28, 124) ||
        record_get64(row + 20) > MEMBER_TIME_MAX) {
        return 0;
    }
    if (row[0] == 'V') {
        if (row[8] || record_get32(row + 12) || !user_at(id - 1)->pending) {
            return 0;
        }
        user_at(id - 1)->pending = 0;
    } else {
        User *user = user_at(id - 1);
        user->level = row[8];
        user->groups = record_get32(row + 12);
    }
    return 1;
}

static void apply_groups(User *user, const unsigned char *row) {
    user->groups = record_get32(row + 8);
    for (unsigned i = 0; i < 3; i++) {
        user->group_high[i] = record_get32(row + 12 + i * 4);
    }
}

/** Both group numbers have already been checked against the 1..100 range.
 * Resolve both words from the same cache cell, including moves within one word.
 */
static void move_groups(unsigned from, unsigned to) {
    GroupBit old = group_bit(from);
    GroupBit next = group_bit(to);
    for (uint32_t i = 0; i < count; i++) {
        User *user = user_at(i);
        uint32_t *source = old.word ? &user->group_high[old.word - 1] : &user->groups;
        uint32_t *target = next.word ? &user->group_high[next.word - 1] : &user->groups;
        if (*source & old.mask) {
            *source &= ~old.mask;
            *target |= next.mask;
        }
    }
}

static int replay_group_move(const unsigned char *row, unsigned from) {
    unsigned to = record_get32(row + 8);
    if (!from || from > 100 || !to || to > 100 || from == to ||
        !allocated_id(record_get32(row + 12)) || !zero_range(row, 1, 4) ||
        !zero_range(row, 24, 124) || record_get64(row + 16) > MEMBER_TIME_MAX) {
        return 0;
    }
    move_groups(from, to);
    return 1;
}

static void apply_removal(User *user, unsigned kind, uint32_t actor, uint64_t when) {
    user->deleted = (int)kind;
    user->removed_actor = actor;
    user->removed_time = when;
    OPENSSL_cleanse(user->hash, sizeof(user->hash));
    OPENSSL_cleanse(user->salt, sizeof(user->salt));
}

static int replay_removal(const unsigned char *row, uint32_t id) {
    User *user = user_at(id - 1);
    uint32_t actor = record_get32(row + 12);
    uint64_t when = record_get64(row + 16);
    if (user->deleted || row[8] < 1 || row[8] > 4 || !allocated_id(actor) ||
        !zero_range(row, 1, 4) || (row[8] <= 2 && !user->pending) ||
        (row[8] >= 3 && user->pending) || !zero_range(row, 9, 12) || !zero_range(row, 24, 124) ||
        when > MEMBER_TIME_MAX) {
        return 0;
    }
    apply_removal(user, row[8], actor, when);
    return 1;
}

static int replay_password(const unsigned char *row, uint32_t id) {
    if (record_get32(row + 88) != ITERATIONS || !zero_range(row, 1, 4)) {
        return 0;
    }
    /* A reset records its actor and a nonzero time. A self-change has no such fields. */
    if (row[0] == 'Q') {
        uint64_t when = record_get64(row + 12);
        if (!allocated_id(record_get32(row + 8)) || !when || when > MEMBER_TIME_MAX ||
            !zero_range(row, 20, 40)) {
            return 0;
        }
    } else if (!zero_range(row, 8, 40)) {
        return 0;
    }
    if (!zero_range(row, 92, 124)) {
        return 0;
    }
    copy_credentials(user_at(id - 1), row);
    return 1;
}

/* A full record must carry valid dimensions. Never interpret an invalid f as F. */
static int valid_preferences(const PreferenceRecord *value, int full) {
    if (value->language < 0 || value->language > 1 || value->pager < 0 || value->pager > 1) {
        return 0;
    }
    if (!full) {
        return value->columns == 0 && value->rows == 0;
    }
    return value->editor >= 0 && value->editor <= 1 && value->aux <= 15 &&
           terminal_size_valid(value->columns, value->rows);
}

/** An F record changes only language and paging, even after a newer f record. */
static void apply_preferences(User *user, const PreferenceRecord *value) {
    user->preferences = 1;
    user->language = value->language;
    user->pager = value->pager;
    if (value->columns) {
        user->aux = value->aux;
        user->editor = value->editor;
        user->columns = value->columns;
        user->rows = value->rows;
    }
}

static int replay_preferences(const unsigned char *row, uint32_t id) {
    int full = row[0] == 'f';
    if (!zero_range(row, 1, 4) || !zero_range(row, full ? 20 : 10, 124)) {
        return 0;
    }
    PreferenceRecord value = {.language = row[8], .pager = row[9]};
    if (full) {
        value.editor = row[10];
        value.aux = row[11];
        value.columns = record_get32(row + 12);
        value.rows = record_get32(row + 16);
    }
    if (!valid_preferences(&value, full)) {
        return 0;
    }
    apply_preferences(user_at(id - 1), &value);
    return 1;
}

/** Retain the last matching and last free slot to preserve mute ordering on replay. */
static int mute_slot(const User *user, uint32_t target, int enable) {
    int slot = -1;
    int empty = -1;
    for (int i = 0; i < 32; i++) {
        if (user->muted[i] == target) {
            slot = i;
        }
        if (!user->muted[i]) {
            empty = i;
        }
    }
    return enable && slot < 0 ? empty : slot;
}

static int replay_mute(User *user, uint32_t id, const unsigned char *row) {
    if (!zero_range(row, 9, 12) || !zero_range(row, 16, 124)) {
        return 0;
    }
    uint32_t target = record_get32(row + 12);
    if (!allocated_id(target) || target == id) {
        return 0;
    }
    int slot = mute_slot(user, target, row[8]);
    if (slot < 0) {
        return !row[8];
    }
    user->muted[slot] = row[8] ? target : 0;
    return 1;
}

/** Accepted notification records advance their revision even for repeated settings. */
static int replay_notification(const unsigned char *row, uint32_t id) {
    if (row[8] > 1) {
        return 0;
    }
    User *user = user_at(id - 1);
    uint32_t *revision = row[0] == 'N' ? &user->mail_notify_revision : &user->chat_revision;
    if (*revision == UINT32_MAX || !zero_range(row, 1, 4)) {
        return 0;
    }
    if (row[0] == 'M') {
        if (!replay_mute(user, id, row)) {
            return 0;
        }
    } else if (!zero_range(row, 9, 124)) {
        return 0;
    } else if (row[0] == 'C') {
        user->chat_deny = row[8];
    } else {
        user->mail_notify_deny = row[8];
    }
    (*revision)++;
    return 1;
}

static void apply_seen(unsigned char *page, uint32_t article, int seen) {
    unsigned char mask = (unsigned char)(1u << (article % 8));
    if (seen) {
        page[(article % 4096) / 8] |= mask;
    } else {
        page[(article % 4096) / 8] &= (unsigned char)~mask;
    }
}

static int replay_seen(const unsigned char *row, uint32_t id) {
    uint32_t article = record_get32(row + 8);
    if (!article || article > CONTENT_ID_MAX || row[12] > 1) {
        return 0;
    }
    unsigned char *page = seen_page(id, article);
    User *user = user_at(id - 1);
    if (article > user->last_seen) {
        user->last_seen = article;
    }
    apply_seen(page, article, row[12]);
    return 1;
}

/** Fixed-size events share a checksum but not a common meaning for bytes 4..7. */
static int replay_fixed(const unsigned char *row) {
    if (crc(row) != record_get32(row + 124)) {
        return 0;
    }
    uint32_t id = record_get32(row + 4);
    if (row[0] == 'A' || row[0] == 'J') {
        return replay_account(row, id);
    }
    if (row[0] == 'g') {
        return replay_group_move(row, id);
    }
    if (!allocated_id(id)) {
        return 0;
    }
    switch (row[0]) {
    case 'L':
    case 'V':
        return replay_rights(row, id);
    case 'p':
        if (!zero_range(row, 1, 4) || !zero_range(row, 8, 124)) {
            return 0;
        }
        profile_required = 1;
        return 1;
    case 'G':
        if (!allocated_id(record_get32(row + 24)) || !zero_range(row, 1, 4) ||
            record_get32(row + 20) > 15 || !zero_range(row, 36, 124) ||
            record_get64(row + 28) > MEMBER_TIME_MAX) {
            return 0;
        }
        apply_groups(user_at(id - 1), row);
        return 1;
    case 'f':
    case 'F':
        return replay_preferences(row, id);
    case 'X':
        return replay_removal(row, id);
    case 'P':
    case 'Q':
        return replay_password(row, id);
    case 'N':
    case 'C':
    case 'M':
        return replay_notification(row, id);
    case 'R':
        return replay_seen(row, id);
    default:
        return 0;
    }
}

/** Keep the journal locked through index recovery and subsequent writes. */
static int lock_member_journal(const char *path) {
#ifdef _WIN32
    (void)path;
    OVERLAPPED ov = {0};
    return LockFileEx((HANDLE)_get_osfhandle(fd),
                      LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &ov) != 0;
#else
    struct flock lock = {0};
    lock.l_type = F_WRLCK;
    lock.l_whence = SEEK_SET;
    if (storage_lock(fd, &lock)) {
        return 0;
    }
    /* Persist the newly created directory entry as well as journal contents. */
    char dir[4096];
    if (strlen(path) >= sizeof(dir)) {
        return 0;
    }
    strcpy(dir, path);
    char *slash = strrchr(dir, '/');
    if (!slash) {
        strcpy(dir, ".");
    } else if (slash == dir) {
        slash[1] = 0;
    } else {
        *slash = 0;
    }
    int parent = open(dir, O_RDONLY);
    if (parent < 0) {
        return 0;
    }
    int result = storage_sync(parent);
    storage_close(parent);
    return result == 0;
#endif
}

/** Both checkpoints must describe this journal and agree on member metadata. */
static int load_member_indexes(const char *path) {
    db_open_cached(&account_db, path, "accounts-index", sizeof(User));
    db_open_cached(&seen_db, path, "read-index", 512);
    uint32_t meta[2], other[2];
    if (db_cache_load(&account_db, &fd, 1, meta, sizeof(meta)) &&
        db_cache_load(&seen_db, &fd, 1, other, sizeof(other)) &&
        !memcmp(meta, other, sizeof(meta))) {
        count = meta[0];
        profile_required = (int)meta[1];
        return 1;
    }
    return 0;
}

static int replay_member_journal(void) {
    db_reset(&account_db);
    db_reset(&seen_db);
    db_exec(
        &account_db,
        "DROP TABLE IF EXISTS names;CREATE TABLE names(name TEXT PRIMARY KEY,id INTEGER UNIQUE);");
    unsigned char row[CONTENT_BODY + 128];
    int n = (int)READ(fd, row, 8);
    if (n == 0) {
        if (WRITE(fd, "RTMEMB01", 8) != 8 || SYNC(fd)) {
            return 0;
        }
    } else if (n != 8 || memcmp(row, "RTMEMB01", 8)) {
        return 0;
    }
    while ((n = (int)READ(fd, row, 128)) != 0) {
        if (n != 128) {
            return 0;
        }
        int draft = row[0] == 'D' || row[0] == 'd';
        if (!(draft ? replay_draft(row) : replay_fixed(row))) {
            return 0;
        }
    }
    return 1;
}

int members_open(const char *path) {
    fd = OPEN(path);
    if (fd < 0) {
        return 0;
    }
    if (lock_member_journal(path) && (load_member_indexes(path) || replay_member_journal())) {
        return 1;
    }
    CLOSE(fd);
    fd = -1;
    return 0;
}

uint32_t members_count(void) {
    return count;
}
int members_enabled(void) {
    return fd >= 0;
}
void members_close(void) {
    if (fd >= 0 && !broken) {
        uint32_t meta[] = {count, (uint32_t)profile_required};
        db_cache_store(&account_db, &fd, 1, meta, sizeof(meta));
        db_cache_store(&seen_db, &fd, 1, meta, sizeof(meta));
    }
    db_close(&account_db);
    db_close(&seen_db);
    if (fd >= 0)
        CLOSE(fd);
    fd = -1;
    count = 0;
    broken = 0;
    profile_required = 0;
}
int members_active(uint32_t id) {
    return id && id <= count && !(*user_at(id - 1)).deleted;
}
int members_deleted(uint32_t id) {
    return id && id <= count ? (*user_at(id - 1)).deleted : 0;
}
int members_remove(uint32_t id, uint32_t actor, unsigned kind) {
    if (!members_active(id) || !members_active(actor) || kind < 1 || kind > 4 ||
        (kind <= 2 ? !(*user_at(id - 1)).pending : (*user_at(id - 1)).pending))
        return 0;
    unsigned char row[128] = {0};
    row[0] = 'X';
    row[8] = (unsigned char)kind;
    record_put32(row + 4, id);
    record_put32(row + 12, actor);
    uint64_t now = (uint64_t)time(NULL);
    record_put64(row + 16, now);
    if (!append(row))
        return -1;
    apply_removal(user_at(id - 1), kind, actor, now);
    return 1;
}
const char *members_name(uint32_t id) {
    return id && id <= count ? (*user_at(id - 1)).name : NULL;
}
int members_auth(const char *name, const char *password, int create) {
    char generated[33];
    if (create && automatic_ids && !count && *first_id)
        name = first_id;
    else if (create && automatic_ids) {
        uint32_t n = count + 1;
        do {
            snprintf(generated, sizeof(generated), "%s%0*u", id_prefix, (int)id_digits, n++);
        } while (members_find(generated) && n <= MEMBER_MAX + 1);
        name = generated;
    }
    if (fd < 0 || broken || !valid_name(name) || strlen(password) < 8 || strlen(password) > 128)
        return 0;
    uint32_t id = 0;
    id = members_find(name);
    unsigned char salt[16] = {0}, hash[32], row[128] = {0};
    if (create) {
        if (broken || registration == 2 || id || count >= ln_limit("MEMBERS", USERS) ||
            RAND_bytes(salt, 16) != 1)
            return 0;
    } else if (id)
        memcpy(salt, (*user_at(id - 1)).salt, 16);
    if (PKCS5_PBKDF2_HMAC(password, (int)strlen(password), salt, 16, ITERATIONS, EVP_sha256(), 32,
                          hash) != 1)
        return 0;
    if (!create) {
        int okay = id && !(*user_at(id - 1)).deleted && !(*user_at(id - 1)).pending &&
                   CRYPTO_memcmp(hash, (*user_at(id - 1)).hash, 32) == 0;
        OPENSSL_cleanse(hash, sizeof(hash));
        return okay ? (int)id : 0;
    }
    row[0] = registration == 1 ? 'J' : 'A';
    row[1] = (unsigned char)(registration == 1);
    record_put32(row + 4, count + 1);
    memcpy(row + 8, name, strlen(name));
    memcpy(row + 40, salt, 16);
    memcpy(row + 56, hash, 32);
    record_put32(row + 88, ITERATIONS);
    if (!append(row)) {
        OPENSSL_cleanse(hash, sizeof(hash));
        return 0;
    }
    (*user_at(count)).level = 2;
    (*user_at(count)).pending = registration == 1;
    strcpy((*user_at(count)).name, name);
    memcpy((*user_at(count)).salt, salt, 16);
    memcpy((*user_at(count)).hash, hash, 32);
    remember_name(name, count + 1);
    OPENSSL_cleanse(hash, sizeof(hash));
    return (int)++count;
}
int members_seen(uint32_t user, uint32_t article) {
    return members_name(user) && article && article <= CONTENT_ID_MAX &&
           (seen_page(user, article)[(article % 4096) / 8] & (1u << (article % 8)));
}
int members_mark(uint32_t user, uint32_t article, int seen) {
    if (fd < 0 || !members_name(user) || !article || article > CONTENT_ID_MAX || broken)
        return 0;
    if (!!members_seen(user, article) == !!seen)
        return 1;
    unsigned char *page = seen_page(user, article);
    if (article > (*user_at(user - 1)).last_seen)
        (*user_at(user - 1)).last_seen = article;
    unsigned char row[128] = {0};
    row[0] = 'R';
    record_put32(row + 4, user);
    record_put32(row + 8, article);
    row[12] = (unsigned char)seen;
    if (!append(row))
        return 0;
    apply_seen(page, article, seen);
    return 1;
}

int members_broken(void) {
    return broken;
}

/**
 * @brief Persist one authorized password replacement before publishing it to the live index.
 * @param user Existing member whose credential changes.
 * @param reset_actor Validated reset operator, or zero for a self-change.
 * @param replacement Borrowed replacement valid for this call.
 * @param length Validated length in bytes (8 to 128).
 * @return 1 on commit, -1 if generation or persistence fails.
 */
static int store_password_change(uint32_t user, uint32_t reset_actor, const char *replacement,
                                 size_t length) {
    unsigned char row[128] = {0};
    row[0] = reset_actor ? 'Q' : 'P';
    record_put32(row + 4, user);
    if (reset_actor) {
        record_put32(row + 8, reset_actor);
        record_put64(row + 12, (uint64_t)time(NULL));
    }
    record_put32(row + 88, ITERATIONS);
    int result = -1;
    if (RAND_bytes(row + 40, 16) != 1) {
        goto cleanup;
    }
    if (PKCS5_PBKDF2_HMAC(replacement, (int)length, row + 40, 16, ITERATIONS, EVP_sha256(), 32,
                          row + 56) != 1) {
        goto cleanup;
    }
    if (append(row)) {
        copy_credentials(user_at(user - 1), row);
        result = 1;
    }
cleanup:
    OPENSSL_cleanse(row, sizeof(row));
    return result;
}

int members_reset_password(uint32_t user, uint32_t actor, const char *replacement) {
    if (fd < 0 || broken || !members_active(user) || !members_active(actor)) {
        return -1;
    }
    size_t n = strlen(replacement);
    if (n < 8 || n > 128) {
        return 0;
    }
    return store_password_change(user, actor, replacement, n);
}

int members_password(uint32_t user, const char *current, const char *replacement) {
    if (fd < 0 || broken || !members_name(user)) {
        return -1;
    }
    size_t n = strlen(replacement);
    if (n < 8 || n > 128 || !strcmp(current, replacement)) {
        return 0;
    }
    if (members_auth(members_name(user), current, 0) != (int)user) {
        return 0;
    }
    return store_password_change(user, 0, replacement, n);
}

/** Fixed journal rows use zero padding and an allocated account ID. */
static void fixed_event(unsigned char *row, unsigned char tag, uint32_t id) {
    memset(row, 0, 128);
    row[0] = tag;
    record_put32(row + 4, id);
}

/* The same 128-byte event is sealed by append or by the offline snapshot writer. */
static void preference_event(unsigned char *row, uint32_t id, const PreferenceRecord *value) {
    fixed_event(row, value->columns ? 'f' : 'F', id);
    row[8] = (unsigned char)value->language;
    row[9] = (unsigned char)value->pager;
    if (value->columns) {
        row[10] = (unsigned char)value->editor;
        row[11] = (unsigned char)value->aux;
        record_put32(row + 12, value->columns);
        record_put32(row + 16, value->rows);
    }
}

static int store_preferences(uint32_t id, const PreferenceRecord *value, int full) {
    if (!members_name(id) || !valid_preferences(value, full)) {
        return 0;
    }
    /* append does not touch account_db, so this cache slot stays valid until publication. */
    User *user = user_at(id - 1);
    if (user->preferences && user->language == value->language && user->pager == value->pager &&
        (!full || (user->editor == value->editor && user->columns == value->columns &&
                   user->rows == value->rows && user->aux == value->aux))) {
        return 1;
    }
    unsigned char row[128];
    preference_event(row, id, value);
    if (!append(row)) {
        return 0;
    }
    apply_preferences(user, value);
    return 1;
}

int members_preferences(uint32_t user, int *language, int *pager) {
    if (!members_name(user)) {
        return 0;
    }
    const User *stored = user_at(user - 1);
    if (!stored->preferences) {
        return 0;
    }
    *language = stored->language;
    *pager = stored->pager;
    return 1;
}

int members_save_preferences(uint32_t user, int language, int pager) {
    if (fd < 0 || broken) {
        return 0;
    }
    const PreferenceRecord value = {.language = language, .pager = pager};
    return store_preferences(user, &value, 0);
}

int members_draft(uint32_t user, MemberDraft *draft) {
    if (!members_name(user))
        return 0;
    DraftIndex *d = &(*user_at(user - 1)).draft;
    memset(draft, 0, sizeof(*draft));
    if (!memchr(d->title, 0, sizeof(d->title)) ||
        (d->board && !db_read_text(fd, d->offset, d->length, draft->body, sizeof(draft->body)))) {
        broken = 1;
        return 0;
    }
    draft->board = d->board;
    draft->parent = d->parent;
    draft->revision = d->revision;
    strcpy(draft->title, d->title);
    return draft->board != 0;
}
/* A NULL draft records removal. The destination writer seals the row. */
static size_t draft_event(unsigned char *row, unsigned char tag, uint32_t id, uint32_t revision,
                          const MemberDraft *draft, size_t body_len) {
    size_t size = draft_row_size(tag, body_len);
    memset(row, 0, size);
    row[0] = tag;
    record_put32(row + 4, id);
    record_put32(row + 16, revision);
    if (draft) {
        size_t title_len = strlen(draft->title);
        row[1] = 1;
        record_put32(row + 8, draft->board);
        record_put32(row + 12, draft->parent);
        record_put32(row + 20, (uint32_t)title_len);
        record_put32(row + 24, (uint32_t)body_len);
        memcpy(row + DRAFT_TITLE_OFFSET, draft->title, title_len);
        memcpy(row + DRAFT_BODY_OFFSET, draft->body, body_len);
    }
    return size;
}

int members_store_draft(uint32_t user, const MemberDraft *draft, uint32_t expected, int remove,
                        uint32_t *revision) {
    if (fd < 0 || broken || !members_name(user))
        return -1;
    DraftIndex *current = &(*user_at(user - 1)).draft;
    if (expected != current->revision && !(expected == 0 && !current->board && !remove))
        return 0;
    if (remove && !current->board)
        return 0;
    if (current->revision == UINT32_MAX)
        return -1;
    size_t tl = remove ? 0 : strlen(draft->title);
    size_t bl = remove ? 0 : strlen(draft->body);
    if (!remove && !valid_draft(draft->board, draft->parent, (const unsigned char *)draft->title,
                                tl, (const unsigned char *)draft->body, bl)) {
        return -1;
    }
    unsigned char row[CONTENT_BODY + 128];
    unsigned char tag = bl > DRAFT_FIXED_LIMIT ? 'd' : 'D';
    size_t row_size = draft_event(row, tag, user, current->revision + 1, remove ? NULL : draft, bl);
    if (!append_size(row, row_size)) {
        OPENSSL_cleanse(row, sizeof(row));
        return -1;
    }
    *revision = current->revision + 1;
    memset(current, 0, sizeof(*current));
    if (!remove) {
        current->board = draft->board;
        current->parent = draft->parent;
        strcpy(current->title, draft->title);
        current->length = (uint32_t)bl;
        current->offset = (uint64_t)SEEK(fd, 0, SEEK_CUR) - row_size + DRAFT_BODY_OFFSET;
    }
    current->revision = *revision;
    OPENSSL_cleanse(row, sizeof(row));
    return 1;
}

void members_chat_preferences(uint32_t user, ChatPreferences *out) {
    memset(out, 0, sizeof(*out));
    if (!members_name(user))
        return;
    out->revision = (*user_at(user - 1)).chat_revision;
    out->deny = (*user_at(user - 1)).chat_deny;
    for (int i = 0; i < 32; i++)
        if ((*user_at(user - 1)).muted[i])
            strcpy(out->muted[i], members_name((*user_at(user - 1)).muted[i]));
}

static void notification_event(unsigned char *row, unsigned char tag, uint32_t id, int enabled,
                               uint32_t target) {
    fixed_event(row, tag, id);
    row[8] = (unsigned char)enabled;
    record_put32(row + 12, target);
}

/* Resolve the name before borrowing the owner's cell. A long scan can evict it. */
static uint32_t mute_target(const char *name) {
    uint32_t target = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (!strcmp(name, user_at(i)->name)) {
            target = i + 1;
        }
    }
    return target;
}

int members_chat_update(uint32_t user, ChatPreferenceAction action, const char *name) {
    if (fd < 0 || broken || !members_name(user))
        return -1;
    if (action < CHAT_PREF_QUERY || action > CHAT_PREF_UNMUTE)
        return 0;
    int target_action = action == CHAT_PREF_MUTE || action == CHAT_PREF_UNMUTE;
    if (target_action ? !name : name != NULL)
        return 0;
    if (action == CHAT_PREF_QUERY)
        return 1;
    uint32_t target = target_action ? mute_target(name) : 0;
    if (target_action && (!target || target == user)) {
        return 0;
    }
    User *owner = user_at(user - 1);
    int enabled = action == CHAT_PREF_RECEIVE_OFF || action == CHAT_PREF_MUTE;
    int slot = -1;
    if (target_action) {
        slot = mute_slot(owner, target, enabled);
        if (slot < 0) {
            return !enabled;
        }
        if (enabled && owner->muted[slot] == target) {
            return 1;
        }
    } else if (owner->chat_deny == enabled) {
        return 1;
    }

    unsigned char row[128];
    notification_event(row, target_action ? 'M' : 'C', user, enabled, target);
    if (owner->chat_revision == UINT32_MAX || !append(row)) {
        return -1;
    }
    if (target_action) {
        owner->muted[slot] = enabled ? target : 0;
    } else {
        owner->chat_deny = enabled;
    }
    owner->chat_revision++;
    return 1;
}

void members_mail_notify(uint32_t user, int *deny, uint32_t *revision) {
    *deny = 0;
    *revision = 0;
    if (!members_name(user))
        return;
    *deny = (*user_at(user - 1)).mail_notify_deny;
    *revision = (*user_at(user - 1)).mail_notify_revision;
}
int members_set_mail_notify(uint32_t user, int deny) {
    if (fd < 0 || broken || !members_name(user) || (deny != 0 && deny != 1))
        return 0;
    User *owner = user_at(user - 1);
    if (owner->mail_notify_deny == deny) {
        return 1;
    }
    unsigned char row[128];
    notification_event(row, 'N', user, deny, 0);
    if (owner->mail_notify_revision == UINT32_MAX || !append(row)) {
        return 0;
    }
    owner->mail_notify_deny = deny;
    owner->mail_notify_revision++;
    return 1;
}

int members_level(uint32_t user) {
    return members_name(user) ? (*user_at(user - 1)).level : 0;
}
uint32_t members_groups(uint32_t user) {
    return members_name(user) ? (*user_at(user - 1)).groups : 0;
}
int members_pending(uint32_t user) {
    return members_active(user) && (*user_at(user - 1)).pending;
}
/* V and L share the actor and time fields. Snapshots use the owner and leave time zero. */
static void rights_event(unsigned char *row, unsigned char tag, uint32_t user, uint32_t actor,
                         int level, uint32_t groups) {
    fixed_event(row, tag, user);
    row[8] = (unsigned char)level;
    record_put32(row + 12, groups);
    record_put32(row + 16, actor);
}

static int append_rights(unsigned char *row) {
    time_t now = time(NULL);
    record_put64(row + 20, now > 0 ? (uint64_t)now : 0);
    return append(row);
}

int members_rights(uint32_t user, uint32_t actor, int level, uint32_t groups) {
    if (!members_name(user) || !members_name(actor) || level < 0 || level > 5)
        return 0;
    if ((*user_at(user - 1)).level == level && (*user_at(user - 1)).groups == groups)
        return 2;
    unsigned char row[128];
    rights_event(row, 'L', user, actor, level, groups);
    if (!append_rights(row))
        return -1;
    (*user_at(user - 1)).level = level;
    (*user_at(user - 1)).groups = groups;
    return 1;
}
int members_approve(uint32_t user, uint32_t actor) {
    if (!members_pending(user) || !members_name(actor))
        return 0;
    unsigned char row[128];
    rights_event(row, 'V', user, actor, 0, 0);
    if (!append_rights(row))
        return -1;
    (*user_at(user - 1)).pending = 0;
    return 1;
}

uint32_t members_group_word(uint32_t user, unsigned word) {
    return !members_name(user) || word > 3 ? 0
           : word                          ? (*user_at(user - 1)).group_high[word - 1]
                                           : (*user_at(user - 1)).groups;
}
int members_in_group(uint32_t user, unsigned group) {
    if (!group || group > 100) {
        return 0;
    }
    GroupBit bit = group_bit(group);
    return (members_group_word(user, bit.word) & bit.mask) != 0;
}

static void group_event(unsigned char *row, uint32_t user, uint32_t actor) {
    fixed_event(row, 'G', user);
    for (unsigned i = 0; i < 4; i++) {
        record_put32(row + 8 + 4 * i, members_group_word(user, i));
    }
    record_put32(row + 24, actor);
}

int members_group_change(uint32_t user, uint32_t actor, unsigned group, int add) {
    if (!members_name(user) || !members_name(actor) || !group || group > 100)
        return 0;
    if (members_in_group(user, group) == !!add)
        return 2;
    unsigned char row[128];
    group_event(row, user, actor);
    GroupBit bit = group_bit(group);
    unsigned at = 8 + 4 * bit.word;
    uint32_t word = record_get32(row + at);
    record_put32(row + at, add ? word | bit.mask : word & ~bit.mask);
    uint64_t now = (uint64_t)time(NULL);
    record_put64(row + 28, now);
    if (!append(row))
        return -1;
    apply_groups(user_at(user - 1), row);
    return 1;
}
int members_group_move(uint32_t actor, unsigned from, unsigned to) {
    if (!members_name(actor) || !from || from > 100 || !to || to > 100 || from == to)
        return 0;
    unsigned char row[128] = {0};
    row[0] = 'g';
    record_put32(row + 4, from);
    record_put32(row + 8, to);
    record_put32(row + 12, actor);
    uint64_t now = (uint64_t)time(NULL);
    record_put64(row + 16, now);
    if (!append(row))
        return -1;
    move_groups(from, to);
    return 1;
}
void members_ui_preferences(uint32_t user, int *editor, unsigned *columns, unsigned *rows,
                            unsigned *aux) {
    *editor = 0;
    *columns = 0;
    *rows = 0;
    *aux = 0;
    if (!members_name(user)) {
        return;
    }
    const User *stored = user_at(user - 1);
    *aux = stored->aux;
    *editor = stored->editor;
    if (stored->columns) {
        *columns = stored->columns;
    }
    if (stored->rows) {
        *rows = stored->rows;
    }
}

int members_save_ui_preferences(uint32_t user, int language, int pager, int editor,
                                unsigned columns, unsigned rows, unsigned aux) {
    const PreferenceRecord value = {.language = language,
                                    .pager = pager,
                                    .editor = editor,
                                    .columns = columns,
                                    .rows = rows,
                                    .aux = aux};
    return store_preferences(user, &value, 1);
}

int members_profile_marker(uint32_t user) {
    if (!user)
        return profile_required;
    if (profile_required)
        return 1;
    if (!members_name(user))
        return 0;
    unsigned char row[128] = {0};
    row[0] = 'p';
    record_put32(row + 4, user);
    if (!append(row))
        return 0;
    profile_required = 1;
    return 1;
}

/* Offline snapshot; source stays locked and untouched. Internal setting/draft
 * revisions restart because no live sessions may retain them across this copy. */
static int snapshot_row(int out, unsigned char *row, size_t size) {
    record_put32(row + size - 4, record_fnv1a(row, size - 4));
    size_t done = 0;
    while (done < size) {
        int n = (int)WRITE(out, row + done, (unsigned)(size - done));
        if (n <= 0)
            return 0;
        done += (size_t)n;
    }
    return 1;
}

static int snapshot_account(int out, unsigned char *row, uint32_t id, const User *user) {
    fixed_event(row, user->pending ? 'J' : 'A', id);
    row[1] = (unsigned char)user->pending;
    memcpy(row + 8, user->name, strlen(user->name));
    memcpy(row + 40, user->salt, sizeof(user->salt));
    memcpy(row + 56, user->hash, sizeof(user->hash));
    record_put32(row + 88, ITERATIONS);
    return snapshot_row(out, row, 128);
}

static int snapshot_rights(int out, unsigned char *row, uint32_t id, const User *user) {
    rights_event(row, 'L', id, id, user->level, user->groups);
    if (!snapshot_row(out, row, 128)) {
        return 0;
    }
    if (!user->group_high[0] && !user->group_high[1] && !user->group_high[2]) {
        return 1;
    }
    group_event(row, id, id);
    return snapshot_row(out, row, 128);
}

static int snapshot_preferences(int out, unsigned char *row, uint32_t id, const User *user) {
    if (!user->preferences) {
        return 1;
    }
    const PreferenceRecord value = {.language = user->language,
                                    .pager = user->pager,
                                    .editor = user->editor,
                                    .columns = user->columns,
                                    .rows = user->rows,
                                    .aux = user->aux};
    preference_event(row, id, &value);
    return snapshot_row(out, row, 128);
}

static int snapshot_notification(int out, unsigned char *row, uint32_t id, unsigned char tag,
                                 uint32_t target) {
    notification_event(row, tag, id, 1, target);
    return snapshot_row(out, row, 128);
}

static int snapshot_notifications(int out, unsigned char *row, uint32_t id, const User *user) {
    if (user->chat_deny && !snapshot_notification(out, row, id, 'C', 0)) {
        return 0;
    }
    for (unsigned i = 0; i < 32; i++) {
        if (user->muted[i] && !snapshot_notification(out, row, id, 'M', user->muted[i])) {
            return 0;
        }
    }
    return !user->mail_notify_deny || snapshot_notification(out, row, id, 'N', 0);
}

static int snapshot_seen_byte(int out, unsigned char *row, uint32_t id, uint32_t start,
                              unsigned char bits) {
    for (unsigned bit = 0; bit < 8; bit++) {
        if (bits & (1u << bit)) {
            fixed_event(row, 'R', id);
            record_put32(row + 8, start + bit);
            row[12] = 1;
            if (!snapshot_row(out, row, 128)) {
                return 0;
            }
        }
    }
    return 1;
}

/** Visit each 4096-article bitmap once and emit set bits in article order.
 * The borrowed page is used only until the next seen_page lookup.
 */
static int snapshot_seen(int out, unsigned char *row, uint32_t id, uint32_t last_seen) {
    size_t bytes = (size_t)last_seen / 8 + 1;
    for (size_t offset = 0; offset < bytes; offset += 512) {
        const unsigned char *page = seen_page(id, (uint32_t)(offset * 8));
        for (size_t i = 0; i < 512 && offset + i < bytes; i++) {
            if (page[i] &&
                !snapshot_seen_byte(out, row, id, (uint32_t)((offset + i) * 8), page[i])) {
                return 0;
            }
        }
    }
    return 1;
}

static int snapshot_draft(int out, unsigned char *row, uint32_t id) {
    MemberDraft draft;
    int ok = members_draft(id, &draft);
    if (ok) {
        /* Snapshots always restart at revision one, even for short drafts. */
        size_t size = draft_event(row, 'd', id, 1, &draft, strlen(draft.body));
        ok = snapshot_row(out, row, size);
    }
    OPENSSL_cleanse(&draft, sizeof(draft));
    return ok;
}

static int snapshot_member_state(int out, unsigned char *row, uint32_t id) {
    const User *user = user_at(id - 1);
    if (user->deleted) {
        fixed_event(row, 'X', id);
        row[8] = (unsigned char)user->deleted;
        record_put32(row + 12, user->removed_actor);
        record_put64(row + 16, user->removed_time);
        return snapshot_row(out, row, 128);
    }
    return snapshot_rights(out, row, id, user) && snapshot_preferences(out, row, id, user) &&
           snapshot_notifications(out, row, id, user) &&
           snapshot_seen(out, row, id, user->last_seen) &&
           (!user->draft.board || snapshot_draft(out, row, id));
}

int members_compact(const char *output) {
    if (fd < 0 || broken) {
        return 0;
    }
#ifdef _WIN32
    int out = _open(output, _O_RDWR | _O_CREAT | _O_EXCL | _O_BINARY, _S_IREAD | _S_IWRITE);
#else
    int out = open(output, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
#endif
    if (out < 0) {
        return 0;
    }
    int ok = WRITE(out, "RTMEMB01", 8) == 8;
    unsigned char row[CONTENT_BODY + 128];
    /* Actors and muted targets may have larger IDs than the member referring to them. */
    for (uint32_t id = 1; ok && id <= count; id++) {
        ok = snapshot_account(out, row, id, user_at(id - 1));
    }
    for (uint32_t id = 1; ok && id <= count; id++) {
        ok = snapshot_member_state(out, row, id);
    }
    if (ok && profile_required) {
        fixed_event(row, 'p', 1);
        ok = snapshot_row(out, row, 128);
    }
    if (ok) {
        ok = SYNC(out) == 0;
    }
    CLOSE(out);
    OPENSSL_cleanse(row, sizeof(row));
    return ok;
}

/* Key proofs are only submitted by the SSH transport after libssh verifies the
 * signature. Reload the administrator's allowlist at each login for revocation.
 * This never bypasses pending/deleted/member-store checks or Core suspension. */
static const char *ssh_keys_path;
void members_keys_path(const char *path) {
    ssh_keys_path = path;
}
int members_key_auth(const char *name, const char *fingerprint) {
    if (fd < 0 || broken || !ssh_keys_path || !name || !fingerprint || strlen(fingerprint) != 64 ||
        strspn(fingerprint, "0123456789abcdef") != 64)
        return 0;
    uint32_t id = members_find(name);
    if (!id || !members_active(id) || members_pending(id))
        return 0;
    return member_key_allowed(ssh_keys_path, id, fingerprint) ? (int)id : 0;
}
