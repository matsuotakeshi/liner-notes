#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "record_bytes.h"
#include "mail_record.h"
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

_Static_assert(CONTENT_BODY == MAIL_RECORD_BODY_MAX, "check journal body limits");
_Static_assert(MAIL_ATTACH_MAX == MAIL_RECORD_FILES_MAX, "check journal attachment limits");
_Static_assert(sizeof(((MailMessage *)0)->title) == MAIL_TITLE_BYTES + 1, "check mail title size");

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
static const unsigned char mail_header[] = "LNMAIL01";
enum { MAIL_HEADER_BYTES = sizeof(mail_header) - 1 };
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

/* The caller has checked body and count bounds. Compact messages with
 * attachments have no padding. A fixed row must have a zero-filled suffix. */
static int decode_attachments(const unsigned char *row, size_t bytes, size_t body_end,
                              unsigned files, MailAttachments *out) {
    out->count = files;
    if (!files) {
        return record_zero_range(row, body_end, bytes - MAIL_CHECKSUM_BYTES);
    }
    if (bytes != body_end + mail_record_tail_bytes(files)) {
        return 0;
    }
    for (unsigned i = 0; i < files; i++) {
        uint32_t id = record_get32(row + body_end + MAIL_FILE_ID_BYTES * i);
        if (!valid_attachment(out, i, id)) {
            return 0;
        }
        out->ids[i] = id;
    }
    return 1;
}

static int apply_message(const unsigned char *r, size_t row_size, char kind, uint32_t id,
                         uint32_t actor, unsigned attach_count, uint64_t record_offset) {
    uint32_t from = record_get32(r + MAIL_SENDER_OFFSET);
    uint32_t to = record_get32(r + MAIL_RECIPIENT_OFFSET);
    uint32_t parent = record_get32(r + MAIL_PARENT_OFFSET);
    uint32_t title_bytes = record_get32(r + MAIL_TITLE_LENGTH_OFFSET);
    uint32_t body_bytes = record_get32(r + MAIL_BODY_LENGTH_OFFSET);
    uint64_t stamp = record_get64(r + MAIL_TIME_OFFSET);
    if (((kind == 'S' || kind == 'G') && (count >= CONTENT_ID_MAX || id != count + 1)) ||
        (kind == 'W' && id != record_get32(r + MAIL_SEQUENCE_OFFSET)) || actor != from ||
        (kind == 'G' && (from || parent || r[MAIL_DRAFT_FLAG_OFFSET])) || !members_name(to) ||
        parent > count || title_bytes > MAIL_TITLE_BYTES || body_bytes > CONTENT_BODY ||
        body_bytes > row_size - MAIL_ROW_BASE || stamp > 253402300799ULL) {
        return 0;
    }
    if (parent && !valid_reply(parent, from, to)) {
        return 0;
    }
    if (!record_zero_range(r, MAIL_TITLE_OFFSET + title_bytes, MAIL_BODY_OFFSET)) {
        return 0;
    }
    MailMessage m = {0};
    if (!decode_attachments(r, row_size, MAIL_BODY_OFFSET + body_bytes, attach_count,
                            &m.attachments)) {
        return 0;
    }
    if (memchr(r + MAIL_TITLE_OFFSET, 0, title_bytes) ||
        memchr(r + MAIL_BODY_OFFSET, 0, body_bytes)) {
        return 0;
    }
    m.id = id;
    m.sender = from;
    m.recipient = to;
    m.parent = parent;
    m.time = stamp;
    m.body_size = body_bytes;
    m.body_offset = record_offset + MAIL_BODY_OFFSET;
    for (unsigned i = 0; i < attach_count; i++) {
        if (!remember(m.attachments.ids[i])) {
            return 0;
        }
    }
    /* db_search_set clears the borrowed binding before this row is reused. */
    const char *body = (const char *)r + MAIL_BODY_OFFSET;
    memcpy(m.title, r + MAIL_TITLE_OFFSET, title_bytes);
    if (!text_ok(m.title, title_bytes, 0) || !body_ok(kind, body, body_bytes)) {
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
    db_search_set(&message_db, id, m.title, body, body_bytes);
    *message_at(count++) = m;
    reference(&m, 1);
    if (r[MAIL_DRAFT_FLAG_OFFSET]) {
        clear_draft(draft_at(actor));
    }
    index_flags(id, &m);
    index_links(id, &m);
    return 1;
}

static int apply_change(const unsigned char *r, size_t row_size, char kind, uint32_t id,
                        uint32_t actor) {
    if (!record_zero_range(r, MAIL_SENDER_OFFSET, row_size - MAIL_CHECKSUM_BYTES)) {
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

static int apply(const unsigned char *r, size_t row_size, uint64_t record_offset) {
    int multiple = mail_record_has_count(r[0]);
    unsigned attach_count = mail_record_attachment_count(r);
    if (attach_count > MAIL_ATTACH_MAX || (multiple && attach_count < 2)) {
        return 0;
    }
    char kind = (r[0] == 't' || r[0] == 'u')   ? 'S'
                : (r[0] == 'v' || r[0] == 'x') ? 'W'
                                               : (char)r[0];
    if (kind >= 'a' && kind <= 'z') {
        kind -= ('a' - 'A');
    }
    uint32_t id = record_get32(r + MAIL_ID_OFFSET);
    uint32_t actor = record_get32(r + MAIL_ACTOR_OFFSET);
    if ((r[MAIL_COUNT_OFFSET] && !multiple) || r[MAIL_RESERVED_OFFSET] ||
        (!(kind == 'G' && actor == 0) && !members_name(actor)) || actor > MEMBER_MAX ||
        (r[MAIL_DRAFT_FLAG_OFFSET] &&
         (kind != 'S' || r[MAIL_DRAFT_FLAG_OFFSET] != 1 || !draft_at(actor)->id))) {
        return 0;
    }
    if (kind == 'S' || kind == 'G' || kind == 'W') {
        return apply_message(r, row_size, kind, id, actor, attach_count, record_offset);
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

/* Replay consumes a complete legacy frame before validating its fields. */
static size_t journal_row_size(const unsigned char *row) {
    return mail_record_compact(row[0]) ? mail_record_compact_size(row) : MAIL_LEGACY_ROW;
}

static int replay_journal(void) {
    unsigned char row[MAIL_MAX_ROW];
    uint64_t offset = MAIL_HEADER_BYTES;
    int n = journal_read_bytes(fd, row, MAIL_HEADER_BYTES);
    if (!n) {
        if (!journal_write_exact(fd, mail_header, MAIL_HEADER_BYTES) || SYNC(fd)) {
            return 0;
        }
    } else if (n != MAIL_HEADER_BYTES || memcmp(row, mail_header, MAIL_HEADER_BYTES)) {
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
        /* Check the signed cursor before indexing a body. A stale positive
         * position must not point the next message at an earlier row. */
        int64_t position = SEEK(fd, 0, SEEK_CUR);
        if (position < 0 || (uint64_t)position != offset + MAIL_ROW_BASE) {
            return 0;
        }
        size_t checksum_at = row_size - MAIL_CHECKSUM_BYTES;
        if (!journal_read_exact(fd, row + MAIL_ROW_BASE, row_size - MAIL_ROW_BASE) ||
            record_fnv1a(row, checksum_at) != record_get32(row + checksum_at) ||
            sequence == UINT32_MAX || record_get32(row + MAIL_SEQUENCE_OFFSET) != sequence + 1 ||
            !apply(row, row_size, offset)) {
            return 0;
        }
        offset += row_size;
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
    record_put32(row + MAIL_SEQUENCE_OFFSET, sequence + 1);
    size_t checksum_at = row_size - MAIL_CHECKSUM_BYTES;
    record_put32(row + checksum_at, record_fnv1a(row, checksum_at));
    int64_t start = SEEK(fd, 0, SEEK_END);
    if (start < MAIL_HEADER_BYTES || !journal_write_exact(fd, row, row_size) || SYNC(fd)) {
        broken = 1;
        return 0;
    }
    if (!apply(row, row_size, (uint64_t)start)) {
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
        row[MAIL_COUNT_OFFSET] = (unsigned char)a->count;
    }
    for (unsigned i = 0; i < a->count; i++) {
        if (!valid_attachment(a, i, a->ids[i])) {
            return 0;
        }
        record_put32(row + MAIL_BODY_OFFSET + body_size + MAIL_FILE_ID_BYTES * i, a->ids[i]);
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
    row[MAIL_DRAFT_FLAG_OFFSET] = consume_draft ? 1 : 0;
    record_put32(row + MAIL_ID_OFFSET, kind == 'W' ? sequence + 1 : count + 1);
    record_put32(row + MAIL_ACTOR_OFFSET, from);
    record_put32(row + MAIL_SENDER_OFFSET, from);
    record_put32(row + MAIL_RECIPIENT_OFFSET, to);
    record_put32(row + MAIL_PARENT_OFFSET, parent);
    record_put32(row + MAIL_TITLE_LENGTH_OFFSET, (uint32_t)title_size);
    record_put32(row + MAIL_BODY_LENGTH_OFFSET, (uint32_t)body_size);
    if (kind != 'W') {
        time_t now = time(NULL);
        uint64_t stamp = now > 0 ? (uint64_t)now : 0;
        record_put64(row + MAIL_TIME_OFFSET, stamp);
    }
    memcpy(row + MAIL_TITLE_OFFSET, title, title_size);
    memcpy(row + MAIL_BODY_OFFSET, body, body_size);
    return append(row, sizeof(row));
}

static int append_change(unsigned char kind, uint32_t id, uint32_t user) {
    unsigned char row[MAIL_LEGACY_ROW] = {0};
    row[0] = kind;
    record_put32(row + MAIL_ID_OFFSET, id);
    record_put32(row + MAIL_ACTOR_OFFSET, user);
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
