#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "record_bytes.h"
/* Single worker owns this private journal; callers supply authenticated IDs. */
#include "mailbox.h"
#include "members.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <fcntl.h>
#include <sys/stat.h>
#include "journal_lock.h"
#include "journal_io.h"
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#define OPEN(p) _open(p, _O_RDWR | _O_CREAT | _O_BINARY, _S_IREAD | _S_IWRITE)
#define CLOSE _close
#define SYNC _commit
#define SEEK _lseeki64
#else
#include <unistd.h>
#define OPEN(p) storage_open(p, O_RDWR | O_CREAT, 0600)
#define CLOSE storage_close
#define SYNC storage_sync
#define SEEK storage_seek
#endif

#include "store_limits.h"
#include "app_limits.h"
#include "vault.h"

/* LNMAIL01 stores a fixed header, body, optional attachment IDs and checksum.
 * Uppercase tags reserve the entire legacy body area, even for flag changes. */
enum {
    MAIL_TITLE_OFFSET = 44,
    MAIL_TITLE_BYTES = 80,
    MAIL_BODY_OFFSET = MAIL_TITLE_OFFSET + MAIL_TITLE_BYTES,
    MAIL_ROW_BASE = MAIL_BODY_OFFSET + 4,
    MAIL_LEGACY_BODY = 1024,
    MAIL_LEGACY_ROW = MAIL_ROW_BASE + MAIL_LEGACY_BODY,
    MAIL_MAX_ROW = MAIL_ROW_BASE + CONTENT_BODY + 4 * MAIL_ATTACH_MAX
};

_Static_assert(MAIL_MAX_ROW >= MAIL_LEGACY_ROW, "mail buffer must hold legacy records");

static int fd = -1, broken;
static uint32_t sequence, count;
typedef struct {
    unsigned used, references;
} AttachmentState;
#include "db_index.h"
static DbIndex attachment_db;
static AttachmentState *attachment_at(uint32_t id) {
    return db_at(&attachment_db, id);
}
static uint32_t attachment_last;
static uint64_t record_offset;
static int remember(uint32_t id) {
    if (!id || id > VAULT_ID_MAX) {
        return 0;
    }
    attachment_at(id)->used = 1;
    if (id > attachment_last) {
        attachment_last = id;
    }
    return 1;
}
static DbIndex message_db, draft_db;
static DbIndex *const mail_indexes[] = {&message_db, &draft_db, &attachment_db};
enum { MAIL_INDEX_COUNT = sizeof(mail_indexes) / sizeof(mail_indexes[0]) };

typedef enum {
    MAIL_UNREAD_COUNT,
    MAIL_LINK_READABLE,
    MAIL_INDEX_FLAGS,
    MAIL_INDEX_LINK,
    MAIL_STATEMENTS
} MailStatement;

static sqlite3_stmt *mail_statements[MAIL_STATEMENTS];

/* Cache only the SQL on the worker's message connection. Recheck access on every lookup. */
static sqlite3_stmt *mail_statement(MailStatement operation) {
    static const char *const sql[MAIL_STATEMENTS] = {
        [MAIL_UNREAD_COUNT] =
            "SELECT count(*) FROM mail_flags WHERE recipient=? AND unread=1 AND deleted=0",
        [MAIL_LINK_READABLE] =
            "SELECT 1 FROM mail_links a JOIN mail_flags m ON a.message=m.id "
            "WHERE a.file=? AND m.deleted=0 AND (m.sender=? OR m.recipient=?) LIMIT 1",
        [MAIL_INDEX_FLAGS] =
            "INSERT INTO mail_flags VALUES(?,?,?,?,?) ON CONFLICT(id) DO UPDATE SET "
            "unread=excluded.unread,deleted=excluded.deleted",
        [MAIL_INDEX_LINK] = "INSERT INTO mail_links VALUES(?,?)",
    };
    return db_statement_prepare(&message_db, &mail_statements[operation], sql[operation]);
}

static MailMessage *message_at(uint64_t i) {
    return db_at(&message_db, i);
}
static MailMessage *draft_at(uint64_t i) {
    return db_at(&draft_db, i);
}

/* A journal field ends at n. Attachment IDs or a checksum may immediately follow. */
static int text_ok(const char *s, size_t n, int body) {
    if (!n || n > (body ? CONTENT_BODY : MAIL_TITLE_BYTES)) {
        return 0;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned c = (unsigned char)s[i];
        if (body && c == '\r' && i + 1 < n && s[i + 1] == '\n') {
            i++;
            continue;
        }
        if (c < 32 || c == 127) {
            return 0;
        }
    }
    return !body || (n >= 2 && s[n - 2] == '\r' && s[n - 1] == '\n');
}

static int body_ok(char kind, const char *body, size_t length) {
    return (kind == 'W' && !length) || text_ok(body, length, 1);
}

void mailbox_close(void) {
    if (fd >= 0 && !broken) {
        uint32_t meta[] = {count, sequence, attachment_last};
        DbCheckpointSignature signature = db_checkpoint_signature(&fd, 1);
        db_checkpoint_store_group(mail_indexes, MAIL_INDEX_COUNT, &signature, meta, sizeof(meta));
    }
    db_statements_finalize(&message_db, mail_statements, MAIL_STATEMENTS);
    db_close(&message_db);
    db_close(&draft_db);
    if (fd >= 0) {
        CLOSE(fd);
    }
    fd = -1;
    count = sequence = 0;
    db_close(&attachment_db);
    attachment_last = 0;
}
int mailbox_broken(void) {
    return broken;
}
uint32_t mailbox_search_next(uint32_t start, const char *text) {
    return db_search_next(&message_db, start, text, 0);
}
uint32_t mailbox_count(void) {
    return count;
}
static MailMessage *visible_message(uint32_t id, uint32_t user) {
    if (broken || !id || id > count || !user) {
        return NULL;
    }
    MailMessage *m = message_at(id - 1);
    return !m->deleted && (m->sender == user || m->recipient == user) ? m : NULL;
}
const MailMessage *mailbox_get(uint32_t id, uint32_t user) {
    return visible_message(id, user);
}

/* The sender of a reply must have received its parent from the new recipient. */
static int valid_reply(uint32_t parent, uint32_t from, uint32_t to) {
    const MailMessage *m = mailbox_get(parent, from);
    return m && m->recipient == from && m->sender == to;
}

unsigned mailbox_unread(uint32_t user) {
    if (!message_db.sql || !user) {
        return 0;
    }
    sqlite3_stmt *q = mail_statement(MAIL_UNREAD_COUNT);
    if (sqlite3_bind_int64(q, 1, user) != SQLITE_OK || sqlite3_step(q) != SQLITE_ROW) {
        db_die(&message_db);
    }
    unsigned n = (unsigned)sqlite3_column_int64(q, 0);
    db_statement_reset(&message_db, q);
    return n;
}
const MailMessage *mailbox_draft(uint32_t user) {
    if (broken || !user || user > MEMBER_MAX) {
        return NULL;
    }
    const MailMessage *draft = draft_at(user);
    return draft->id ? draft : NULL;
}
uint32_t mailbox_attachment_last(void) {
    return attachment_last;
}
const char *mailbox_body(const MailMessage *m) {
    static char body[CONTENT_BODY + 1];
    if (broken || !m || !db_read_text(fd, m->body_offset, m->body_size, body, sizeof(body))) {
        broken = 1;
        return "";
    }
    return body;
}
int mailbox_attachment_used(uint32_t id) {
    return id && id <= attachment_last && attachment_at(id)->used;
}
int mailbox_attachment_referenced(uint32_t id) {
    return id <= attachment_last && attachment_at(id)->references;
}
static void reference(const MailMessage *m, int add) {
    for (unsigned i = 0; i < m->attachments.count; i++) {
        AttachmentState *state = attachment_at(m->attachments.ids[i]);
        if (add) {
            state->references++;
        } else if (state->references) {
            state->references--;
        }
    }
}
int mailbox_attachment_readable(uint32_t id, uint32_t user) {
    if (broken || !user || !id) {
        return 0;
    }
    sqlite3_stmt *q = mail_statement(MAIL_LINK_READABLE);
    if (sqlite3_bind_int64(q, 1, id) != SQLITE_OK || sqlite3_bind_int64(q, 2, user) != SQLITE_OK ||
        sqlite3_bind_int64(q, 3, user) != SQLITE_OK) {
        db_die(&message_db);
    }
    int rc = sqlite3_step(q);
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) {
        db_die(&message_db);
    }
    db_statement_reset(&message_db, q);
    return rc == SQLITE_ROW;
}
static int multiple_attachments(unsigned char type) {
    return type == 'u' || type == 'x';
}
static unsigned row_attachment_count(const unsigned char *row) {
    if (multiple_attachments(row[0])) {
        return row[2];
    }
    return row[0] == 't' || row[0] == 'v';
}
static int valid_attachment(const MailAttachments *attachments, unsigned index, uint32_t file) {
    if (!file || file > VAULT_ID_MAX) {
        return 0;
    }
    for (unsigned i = 0; i < index; i++) {
        if (attachments->ids[i] == file) {
            return 0;
        }
    }
    return 1;
}
static void clear_draft(MailMessage *draft) {
    reference(draft, 0);
    memset(draft, 0, sizeof(*draft));
}
static void index_flags(uint32_t id, const MailMessage *m) {
    sqlite3_stmt *q = mail_statement(MAIL_INDEX_FLAGS);
    if (sqlite3_bind_int64(q, 1, id) != SQLITE_OK ||
        sqlite3_bind_int64(q, 2, m->sender) != SQLITE_OK ||
        sqlite3_bind_int64(q, 3, m->recipient) != SQLITE_OK ||
        sqlite3_bind_int(q, 4, !m->read) != SQLITE_OK ||
        sqlite3_bind_int(q, 5, m->deleted) != SQLITE_OK || sqlite3_step(q) != SQLITE_DONE) {
        db_die(&message_db);
    }
    db_statement_reset(&message_db, q);
}

static void index_links(uint32_t id, const MailMessage *m) {
    for (unsigned i = 0; i < m->attachments.count; i++) {
        sqlite3_stmt *q = mail_statement(MAIL_INDEX_LINK);
        if (sqlite3_bind_int64(q, 1, m->attachments.ids[i]) != SQLITE_OK ||
            sqlite3_bind_int64(q, 2, id) != SQLITE_OK || sqlite3_step(q) != SQLITE_DONE) {
            db_die(&message_db);
        }
        db_statement_reset(&message_db, q);
    }
}

static int apply_message(const unsigned char *r, size_t row_size, char kind, uint32_t id,
                         uint32_t actor, unsigned attach_count) {
    uint32_t from = record_get32(r + 16), to = record_get32(r + 20), parent = record_get32(r + 24),
             tl = record_get32(r + 28), bl = record_get32(r + 32);
    uint64_t stamp = record_get64(r + 36);
    if (((kind == 'S' || kind == 'G') && (count >= CONTENT_ID_MAX || id != count + 1)) ||
        (kind == 'W' && id != record_get32(r + 4)) || actor != from ||
        (kind == 'G' && (from || parent || r[1])) || !members_name(to) || parent > count ||
        tl > MAIL_TITLE_BYTES || bl > CONTENT_BODY || bl > row_size - MAIL_ROW_BASE ||
        stamp > 253402300799ULL) {
        return 0;
    }
    if (parent && !valid_reply(parent, from, to)) {
        return 0;
    }
    if (!record_zero_range(r, MAIL_TITLE_OFFSET + tl, MAIL_BODY_OFFSET)) {
        return 0;
    }
    MailAttachments attachments = {0};
    attachments.count = attach_count;
    if (attach_count && row_size != MAIL_ROW_BASE + bl + 4 * attach_count) {
        return 0;
    }
    for (unsigned i = 0; i < attach_count; i++) {
        uint32_t file = record_get32(r + MAIL_BODY_OFFSET + bl + 4 * i);
        if (!valid_attachment(&attachments, i, file)) {
            return 0;
        }
        attachments.ids[i] = file;
    }
    if (!record_zero_range(r, MAIL_BODY_OFFSET + bl + 4 * attach_count, row_size - 4)) {
        return 0;
    }
    if (memchr(r + MAIL_TITLE_OFFSET, 0, tl) || memchr(r + MAIL_BODY_OFFSET, 0, bl)) {
        return 0;
    }
    MailMessage m = {0};
    m.id = id;
    m.sender = from;
    m.recipient = to;
    m.parent = parent;
    m.time = stamp;
    m.attachments = attachments;
    m.body_size = bl;
    m.body_offset = record_offset + MAIL_BODY_OFFSET;
    for (unsigned i = 0; i < attach_count; i++) {
        if (!remember(attachments.ids[i])) {
            return 0;
        }
    }
    /* db_search_set clears the borrowed binding before this row is reused. */
    const char *body = (const char *)r + MAIL_BODY_OFFSET;
    memcpy(m.title, r + MAIL_TITLE_OFFSET, tl);
    if (!text_ok(m.title, tl, 0) || !body_ok(kind, body, bl)) {
        return 0;
    }
    if (kind == 'W') {
        MailMessage *draft = draft_at(actor);
        if (draft->id) {
            reference(draft, 0);
        }
        *draft = m;
        reference(&m, 1);
        return 1;
    }
    db_search_set(&message_db, id, m.title, body, bl);
    *message_at(count++) = m;
    reference(&m, 1);
    if (r[1]) {
        clear_draft(draft_at(actor));
    }
    index_flags(id, &m);
    index_links(id, &m);
    return 1;
}

static int apply_change(const unsigned char *r, size_t row_size, char kind, uint32_t id,
                        uint32_t actor) {
    if (!record_zero_range(r, 16, row_size - 4)) {
        return 0;
    }
    if (kind == 'A') {
        return remember(id);
    }
    if (kind == 'C') {
        MailMessage *draft = draft_at(actor);
        if (!draft->id || draft->id != id) {
            return 0;
        }
        clear_draft(draft);
        return 1;
    }
    MailMessage *m = visible_message(id, actor);
    if (!m) {
        return 0;
    }
    if (kind == 'R' && m->recipient == actor) {
        m->read = 1;
    } else if (kind == 'D') {
        reference(m, 0);
        m->deleted = 1;
    } else {
        return 0;
    }
    index_flags(id, m);
    return 1;
}

static int apply(const unsigned char *r, size_t row_size) {
    int multiple = multiple_attachments(r[0]);
    unsigned attach_count = row_attachment_count(r);
    if (attach_count > MAIL_ATTACH_MAX || (multiple && attach_count < 2)) {
        return 0;
    }
    char kind = (r[0] == 't' || r[0] == 'u')   ? 'S'
                : (r[0] == 'v' || r[0] == 'x') ? 'W'
                                               : (char)r[0];
    if (kind >= 'a' && kind <= 'z') {
        kind -= ('a' - 'A');
    }
    uint32_t id = record_get32(r + 8), actor = record_get32(r + 12);
    if ((r[2] && !multiple) || r[3] || (!(kind == 'G' && actor == 0) && !members_name(actor)) ||
        actor > MEMBER_MAX || (r[1] && (kind != 'S' || r[1] != 1 || !draft_at(actor)->id))) {
        return 0;
    }
    if (kind == 'S' || kind == 'G' || kind == 'W') {
        return apply_message(r, row_size, kind, id, actor, attach_count);
    }
    return apply_change(r, row_size, kind, id, actor);
}

/* The three indexes share one journal position. Never mix checkpoints. */
static int restore_indexes(const char *path) {
    db_open_cached(&message_db, path, "mail-index", sizeof(MailMessage));
    db_open_cached(&draft_db, path, "draft-index", sizeof(MailMessage));
    db_open_cached(&attachment_db, path, "attachment-index", sizeof(AttachmentState));
    uint32_t meta[3];
    DbCheckpointSignature signature = db_checkpoint_signature(&fd, 1);
    if (db_checkpoint_load_group(mail_indexes, MAIL_INDEX_COUNT, &signature, meta, sizeof(meta))) {
        count = meta[0];
        sequence = meta[1];
        attachment_last = meta[2];
        return 1;
    }
    return 0;
}

static void reset_indexes(void) {
    db_statements_finalize(&message_db, mail_statements, MAIL_STATEMENTS);
    db_reset(&message_db);
    db_reset(&draft_db);
    db_reset(&attachment_db);
    db_search_open(&message_db);
    db_exec(
        &message_db,
        "DROP TABLE IF EXISTS mail_flags;DROP TABLE IF EXISTS mail_links;CREATE TABLE mail_flags(id INTEGER PRIMARY KEY,sender INTEGER NOT NULL,recipient INTEGER NOT NULL,unread INTEGER NOT NULL,deleted INTEGER NOT NULL);CREATE INDEX mail_unread ON mail_flags(recipient,unread,deleted);CREATE TABLE mail_links(file INTEGER,message INTEGER,PRIMARY KEY(file,message)) WITHOUT ROWID;");
}

/* Legacy rows occupy 1152 bytes. Lowercase tags encode compact rows. */
static size_t journal_row_size(const unsigned char *row) {
    if (!row[0] || !strchr("swrdctvagux", row[0])) {
        return MAIL_LEGACY_ROW;
    }
    uint32_t body_size = record_get32(row + 32);
    unsigned attachments = row_attachment_count(row);
    if (body_size > CONTENT_BODY || attachments > MAIL_ATTACH_MAX) {
        return 0;
    }
    return MAIL_ROW_BASE + body_size + 4 * attachments;
}

static int replay_journal(void) {
    unsigned char row[MAIL_MAX_ROW];
    int n = journal_read_bytes(fd, row, 8);
    if (!n) {
        if (!journal_write_exact(fd, "LNMAIL01", 8) || SYNC(fd)) {
            return 0;
        }
    } else if (n != 8 || memcmp(row, "LNMAIL01", 8)) {
        return 0;
    }
    while ((n = journal_read_bytes(fd, row, MAIL_ROW_BASE)) != 0) {
        if (n != MAIL_ROW_BASE) {
            return 0;
        }
        size_t row_size = journal_row_size(row);
        if (!row_size) {
            return 0;
        }
        record_offset = (uint64_t)SEEK(fd, 0, SEEK_CUR) - MAIL_ROW_BASE;
        if (!journal_read_exact(fd, row + MAIL_ROW_BASE, row_size - MAIL_ROW_BASE) ||
            record_fnv1a(row, row_size - 4) != record_get32(row + row_size - 4) ||
            sequence == UINT32_MAX || record_get32(row + 4) != sequence + 1 ||
            !apply(row, row_size)) {
            return 0;
        }
        sequence++;
    }
    return 1;
}

int mailbox_open(const char *base) {
    mailbox_close();
    broken = 0;
    if (!base) {
        return 1;
    }
    char path[4096];
    int n = snprintf(path, sizeof(path), "%s.mail", base);
    if (n < 0 || (size_t)n >= sizeof(path)) {
        return 0;
    }
    fd = OPEN(path);
    if (fd < 0) {
        return 0;
    }
    if (journal_lock_and_sync_parent(fd, path)) {
        if (restore_indexes(path)) {
            return 1;
        }
        reset_indexes();
        if (replay_journal()) {
            return 1;
        }
    }
    broken = 1;
    mailbox_close();
    return 0;
}

/** Complete one encoded row, persist it, then update the working indexes.
 * @param row Borrowed mutable buffer with a fully initialized header and payload.
 * @param capacity Bytes available including the checksum.
 * @return Nonzero on success. A write, sync or apply failure stops further appends.
 */
static int append(unsigned char *row, size_t capacity) {
    if (fd < 0 || broken || sequence == UINT32_MAX || capacity < MAIL_ROW_BASE) {
        return 0;
    }
    size_t row_size = journal_row_size(row);
    if (!row_size || row_size > capacity) {
        return 0;
    }
    record_put32(row + 4, sequence + 1);
    record_put32(row + row_size - 4, record_fnv1a(row, row_size - 4));
    int64_t start = SEEK(fd, 0, SEEK_END);
    record_offset = (uint64_t)start;
    if (start < 0 || !journal_write_exact(fd, row, row_size) || SYNC(fd)) {
        broken = 1;
        return 0;
    }
    if (!apply(row, row_size)) {
        broken = 1;
        return 0;
    }
    sequence++;
    return 1;
}

static int encode_tag_and_attachments(unsigned char *row, const MailAttachments *a,
                                      size_t body_size, char kind) {
    if (!a || !a->count) {
        row[0] = (unsigned char)(body_size > MAIL_LEGACY_BODY ? kind + ('a' - 'A') : kind);
        return 1;
    }
    if (a->count > MAIL_ATTACH_MAX || kind == 'G') {
        return 0;
    }
    row[0] =
        (unsigned char)(kind == 'W' ? (a->count == 1 ? 'v' : 'x') : (a->count == 1 ? 't' : 'u'));
    if (a->count > 1) {
        row[2] = (unsigned char)a->count;
    }
    for (unsigned i = 0; i < a->count; i++) {
        if (!valid_attachment(a, i, a->ids[i])) {
            return 0;
        }
        record_put32(row + MAIL_BODY_OFFSET + body_size + 4 * i, a->ids[i]);
    }
    return 1;
}

static int append_message(char kind, uint32_t from, uint32_t to, uint32_t parent, const char *title,
                          const char *body, const MailAttachments *attachments, int consume_draft) {
    size_t title_size = strlen(title);
    if (!text_ok(title, title_size, 0)) {
        return 0;
    }
    size_t body_size = strlen(body);
    if (!body_ok(kind, body, body_size)) {
        return 0;
    }
    if (parent && !valid_reply(parent, from, to)) {
        return 0;
    }
    /* Legacy padding must stay zero. Compact rows overwrite every byte after
     * the header with the body, attachment IDs and checksum. */
    unsigned char row[MAIL_MAX_ROW];
    memset(row, 0, MAIL_LEGACY_ROW);
    if (!encode_tag_and_attachments(row, attachments, body_size, kind)) {
        return 0;
    }
    row[1] = consume_draft ? 1 : 0;
    record_put32(row + 8, kind == 'W' ? sequence + 1 : count + 1);
    record_put32(row + 12, from);
    record_put32(row + 16, from);
    record_put32(row + 20, to);
    record_put32(row + 24, parent);
    record_put32(row + 28, (uint32_t)title_size);
    record_put32(row + 32, (uint32_t)body_size);
    if (kind != 'W') {
        time_t now = time(NULL);
        uint64_t stamp = now > 0 ? (uint64_t)now : 0;
        record_put64(row + 36, stamp);
    }
    memcpy(row + MAIL_TITLE_OFFSET, title, title_size);
    memcpy(row + MAIL_BODY_OFFSET, body, body_size);
    return append(row, sizeof(row));
}

static int append_change(unsigned char kind, uint32_t id, uint32_t user) {
    unsigned char row[MAIL_LEGACY_ROW] = {0};
    row[0] = kind;
    record_put32(row + 8, id);
    record_put32(row + 12, user);
    return append(row, sizeof(row));
}

int mailbox_send(uint32_t from, uint32_t to, uint32_t parent, const char *title, const char *body,
                 const MailAttachments *attachments, uint32_t revision, uint32_t *id) {
    if (revision) {
        const MailMessage *draft = mailbox_draft(from);
        if (!draft || draft->id != revision) {
            return 0;
        }
    }
    if (count >= CONTENT_ID_MAX || (limit_mail && count >= limit_mail) ||
        (from && !members_name(from)) ||
        (!from && (parent || (attachments && attachments->count) || revision)) ||
        !members_name(to)) {
        return 0;
    }
    if (!append_message(from ? 'S' : 'G', from, to, parent, title, body, attachments,
                        revision != 0)) {
        return 0;
    }
    *id = count;
    return 1;
}
int mailbox_mark(uint32_t id, uint32_t user) {
    const MailMessage *m = mailbox_get(id, user);
    if (!m) {
        return 0;
    }
    if (m->recipient != user || m->read) {
        return 1;
    }
    return append_change('R', id, user);
}
int mailbox_remove(uint32_t id, uint32_t user) {
    if (!mailbox_get(id, user)) {
        return 0;
    }
    return append_change('D', id, user);
}

int mailbox_save_draft(uint32_t user, uint32_t to, uint32_t parent, const char *title,
                       const char *body, const MailAttachments *attachments, uint32_t expected,
                       uint32_t *revision) {
    if (!user || user > MEMBER_MAX || !members_name(user) || !members_name(to) ||
        draft_at(user)->id != expected) {
        return 0;
    }
    if (!append_message('W', user, to, parent, title, body, attachments, 0)) {
        return 0;
    }
    *revision = draft_at(user)->id;
    return 1;
}
int mailbox_delete_draft(uint32_t user, uint32_t expected) {
    const MailMessage *d = mailbox_draft(user);
    if (!d || d->id != expected) {
        return 0;
    }
    return append_change('C', expected, user);
}
