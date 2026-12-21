/* Schema 2: authoritative domain rows. Encoded record headers retain ancillary
 * event attributes; title/body/identity/credentials live only in named columns.
 * This adapter keeps the established validators and offline compaction format. */
#define ROW_MAX (262144 + 256)
static int structured_requested, storage_version;
static const char *row_tables[] = {"",
                                   "article_records",
                                   "mail_records",
                                   "member_records",
                                   "profile_events",
                                   "board_access_events",
                                   "download_events",
                                   "userlog_events",
                                   "chat_events",
                                   "activity_events",
                                   "board_policy_events",
                                   "catalog_events",
                                   "sigop_events",
                                   "board_move_events",
                                   "userlog_lock_events",
                                   "moderation_events",
                                   "content_events",
                                   "vault_records"};
static const char *event_magics[] = {"LNPROF01", "LNBACC01", "LNDOWN01", "LNUSER01", "LNCHAT01",
                                     "LNACTV01", "LNBDP001", "LNCAT001", "LNSIG001", "LNBMOV01",
                                     "LNULOCK1", "RTMOD001", "RTEXTRA1"};
static uint32_t event_sum(const unsigned char *r, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n - 4; i++)
        h = (h ^ r[i]) * 16777619u;
    return h;
}

static uint32_t rget(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void rput(unsigned char *p, uint32_t n) {
    for (unsigned i = 0; i < 4; i++)
        p[i] = (unsigned char)(n >> (8 * i));
}
#include "storage_normalized.inc"
#include "storage_vault.inc"
static int row_schema(sqlite3 *db) {
    char schema[512];
    snprintf(
        schema, sizeof(schema),
        "CREATE TABLE IF NOT EXISTS record_streams(stream INTEGER PRIMARY KEY REFERENCES streams(id) ON DELETE CASCADE,kind INTEGER NOT NULL CHECK(kind BETWEEN 1 AND %u),magic BLOB NOT NULL CHECK(length(magic)=8));",
        storage_version >= 5   ? 17
        : storage_version >= 3 ? 16
                               : 3);
    if (!sql(db, schema))
        return 0;
    if (storage_version >= 3)
        for (unsigned i = 4; i < 17; i++) {
            char query[2048];
            snprintf(
                query, sizeof(query),
                "CREATE TABLE IF NOT EXISTS %s(stream INTEGER NOT NULL REFERENCES streams(id) ON DELETE CASCADE,offset INTEGER NOT NULL,event_type INTEGER NOT NULL,sequence INTEGER NOT NULL,actor_id INTEGER NOT NULL,target_id INTEGER NOT NULL,created_at INTEGER NOT NULL,text TEXT NOT NULL,checksum INTEGER NOT NULL,flags INTEGER NOT NULL,context_id INTEGER NOT NULL,PRIMARY KEY(stream,offset)) WITHOUT ROWID;"
                "CREATE INDEX IF NOT EXISTS %s_target ON %s(stream,target_id,created_at);"
                "CREATE INDEX IF NOT EXISTS %s_actor ON %s(stream,actor_id,created_at);",
                row_tables[i], row_tables[i], row_tables[i], row_tables[i], row_tables[i]);
            if (!sql(db, query))
                return 0;
        }
    for (unsigned i = 1; i <= 3; i++) {
        char query[4096];
        snprintf(
            query, sizeof(query),
            "CREATE TABLE IF NOT EXISTS %s(stream INTEGER NOT NULL REFERENCES streams(id) ON DELETE CASCADE,offset INTEGER NOT NULL,length INTEGER NOT NULL CHECK(length BETWEEN 128 AND 262400),record_id INTEGER NOT NULL,parent_id INTEGER NOT NULL,actor_id INTEGER NOT NULL,recipient_id INTEGER NOT NULL,created_at INTEGER NOT NULL,title TEXT NOT NULL,body TEXT NOT NULL,login TEXT NOT NULL,salt BLOB NOT NULL,password_hash BLOB NOT NULL,attributes BLOB NOT NULL,event_type INTEGER NOT NULL,sender_id INTEGER NOT NULL,PRIMARY KEY(stream,offset)) WITHOUT ROWID;"
            "CREATE INDEX IF NOT EXISTS %s_identity ON %s(stream,record_id);"
            "CREATE INDEX IF NOT EXISTS %s_actor ON %s(stream,actor_id,created_at);",
            row_tables[i], row_tables[i], row_tables[i], row_tables[i], row_tables[i]);
        if (!sql(db, query))
            return 0;
    }
    if (storage_version >= 4 &&
        !sql(
            db,
            "CREATE TABLE IF NOT EXISTS mail_attachments("
            "stream INTEGER NOT NULL,offset INTEGER NOT NULL,"
            "ordinal INTEGER NOT NULL CHECK(typeof(ordinal)='integer' AND ordinal BETWEEN 0 AND 15),"
            "file_id INTEGER NOT NULL CHECK(typeof(file_id)='integer' AND file_id BETWEEN 1 AND 2147483647),"
            "PRIMARY KEY(stream,offset,ordinal),UNIQUE(stream,offset,file_id),"
            "FOREIGN KEY(stream,offset) REFERENCES mail_records(stream,offset) ON DELETE CASCADE) WITHOUT ROWID;"
            "CREATE INDEX IF NOT EXISTS mail_attachments_file ON mail_attachments(file_id,stream,offset);"))
        return 0;
    if (storage_version >= 5 && (!normal_schema(db) || !vault_row_schema(db)))
        return 0;
    return 1;
}
static int row_kind(Store *s) {
    if (storage_version < 2)
        return 0;
    sqlite3_stmt *q = NULL;
    int kind = 0;
    if (sqlite3_prepare_v2(s->db, "SELECT kind FROM record_streams WHERE stream=?", -1, &q, NULL) !=
        SQLITE_OK)
        return -1;
    sqlite3_bind_int64(q, 1, s->id);
    int rc = sqlite3_step(q);
    if (rc == SQLITE_ROW)
        kind = sqlite3_column_int(q, 0);
    else if (rc != SQLITE_DONE)
        kind = -1;
    sqlite3_finalize(q);
    return kind < 0 || kind > (storage_version >= 5   ? 17
                               : storage_version >= 3 ? 16
                                                      : 3)
               ? -1
               : kind;
}
static size_t row_size(unsigned kind, const unsigned char *r) {
    if (kind == 17)
        return 640;
    if (kind >= 4)
        return kind == 15 ? 32 : kind == 16 ? 512 : 4096;
    if (kind == 1) {
        unsigned body = rget(r + 12);
        if (!(rget(r) & 0x80000000u))
            return body <= 1024 ? 1168 : 0;
        return body <= 262144 ? 144 + body : 0;
    }
    if (kind == 2) {
        unsigned body = rget(r + 32);
        if (!r[0] || !strchr("swrdctvagux", r[0]))
            return body <= 1024 ? 1152 : 0;
        unsigned count = (r[0] == 'u' || r[0] == 'x') ? r[2] : (r[0] == 't' || r[0] == 'v');
        return body <= 262144 && count <= 16 ? 128 + body + 4 * count : 0;
    }
    if (r[0] == 'D' || r[0] == 'd') {
        unsigned body = rget(r + 24);
        if (r[0] == 'D')
            return body <= 1024 ? 1152 : 0;
        if (body > 262144)
            return 0;
        return 116 + body < 128 ? 128 : 116 + body;
    }
    return 128;
}
/* Only the fixed-size event streams (kinds 4..16) share these journal fields.
 * An offset of zero denotes an absent context or text field. */
typedef struct {
    unsigned actor;
    unsigned target;
    unsigned context;
    unsigned stamp;
    unsigned text;
    unsigned limit;
} EventRowLayout;

static EventRowLayout event_row_layout(int kind) {
    if (kind == 15) {
        return (EventRowLayout){.actor = 16, .target = 8, .context = 12, .stamp = 20};
    }
    if (kind == 16) {
        return (EventRowLayout){.actor = 12, .target = 8, .context = 348,
                                .stamp = 340, .text = 20, .limit = 320};
    }
    return (EventRowLayout){.actor = 8, .target = 12, .stamp = 16,
                            .text = 28, .limit = 3000};
}

static int decode_event_row(Store *s, sqlite3_int64 at, sqlite3_stmt *q) {
    const EventRowLayout layout = event_row_layout(s->kind);
    const size_t bytes = row_size((unsigned)s->kind, NULL);
    const sqlite3_int64 offset = sqlite3_column_int64(q, 0);
    const int n = sqlite3_column_bytes(q, 6);
    const int event = sqlite3_column_int(q, 1);
    const int flags = sqlite3_column_int(q, 8);
    if (offset < 8 || (offset - 8) % (sqlite3_int64)bytes != 0 || at < offset ||
        at - offset >= (sqlite3_int64)bytes || n < 0 || (unsigned)n > layout.limit ||
        event < 1 || event > 255 || flags < 0 || flags > (layout.context ? 1 : 0)) {
        return 0;
    }
    unsigned char *r = s->row_cache;
    memset(r, 0, bytes);
    r[0] = (unsigned char)event;
    r[1] = (unsigned char)flags;
    rput(r + 4, (uint32_t)sqlite3_column_int64(q, 2));
    rput(r + layout.target, (uint32_t)sqlite3_column_int64(q, 4));
    rput(r + layout.actor, (uint32_t)sqlite3_column_int64(q, 3));
    const uint64_t stamp = (uint64_t)sqlite3_column_int64(q, 5);
    rput(r + layout.stamp, (uint32_t)stamp);
    rput(r + layout.stamp + 4, (uint32_t)(stamp >> 32));
    if (layout.context) {
        rput(r + layout.context, (uint32_t)sqlite3_column_int64(q, 9));
    }
    if (layout.text) {
        rput(r + layout.text - 4, (uint32_t)n);
        if (n) {
            memcpy(r + layout.text, sqlite3_column_blob(q, 6), (size_t)n);
        }
    }
    rput(r + bytes - 4, (uint32_t)sqlite3_column_int64(q, 7));
    if (event_sum(r, bytes) != rget(r + bytes - 4) ||
        (layout.text && memchr(r + layout.text, 0, (size_t)n))) {
        return 0;
    }
    s->row_at = offset;
    s->row_bytes = bytes;
    return 1;
}

static int load_event_row(Store *s, sqlite3_int64 at) {
    char query[350];
    snprintf(
        query, sizeof(query),
        "SELECT offset,event_type,sequence,actor_id,target_id,created_at,text,checksum,flags,context_id FROM %s WHERE stream=? AND offset<=? ORDER BY offset DESC LIMIT 1",
        row_tables[s->kind]);
    sqlite3_stmt *q = NULL;
    if (sqlite3_prepare_v2(s->db, query, -1, &q, NULL) != SQLITE_OK)
        return 0;
    sqlite3_bind_int64(q, 1, s->id);
    sqlite3_bind_int64(q, 2, at);
    int ok = sqlite3_step(q) == SQLITE_ROW && decode_event_row(s, at, q);
    sqlite3_finalize(q);
    return ok;
}

static int insert_event_row(Store *s, sqlite3_int64 offset, const unsigned char *r, size_t n) {
    const EventRowLayout layout = event_row_layout(s->kind);
    const unsigned text_size = layout.text ? rget(r + layout.text - 4) : 0;
    if (n != row_size((unsigned)s->kind, NULL) || !r[0] || r[1] > (layout.context ? 1 : 0) ||
        r[2] || r[3] || text_size > layout.limit ||
        memchr(r + layout.text, 0, text_size) || event_sum(r, n) != rget(r + n - 4)) {
        return 0;
    }
    if (layout.text) {
        /* Content events keep their timestamp and context after the text field. */
        for (size_t i = layout.text + text_size; i < n - 4; i++) {
            if (!(s->kind == 16 && i >= layout.stamp && i < layout.context + 4) && r[i]) {
                return 0;
            }
        }
    }
    char query[240];
    snprintf(query, sizeof(query), "INSERT INTO %s VALUES(?,?,?,?,?,?,?,?,?,?,?)",
             row_tables[s->kind]);
    sqlite3_stmt *q = NULL;
    if (sqlite3_prepare_v2(s->db, query, -1, &q, NULL) != SQLITE_OK)
        return 0;
    sqlite3_bind_int64(q, 1, s->id);
    sqlite3_bind_int64(q, 2, offset);
    sqlite3_bind_int(q, 3, r[0]);
    sqlite3_bind_int64(q, 4, rget(r + 4));
    sqlite3_bind_int64(q, 5, rget(r + layout.actor));
    sqlite3_bind_int64(q, 6, rget(r + layout.target));
    uint64_t stamp = rget(r + layout.stamp) | ((uint64_t)rget(r + layout.stamp + 4) << 32);
    sqlite3_bind_int64(q, 7, (sqlite3_int64)stamp);
    sqlite3_bind_text(q, 8, (const char *)r + layout.text, (int)text_size, SQLITE_STATIC);
    sqlite3_bind_int64(q, 9, rget(r + n - 4));
    sqlite3_bind_int(q, 10, r[1]);
    sqlite3_bind_int64(q, 11, layout.context ? rget(r + layout.context) : 0);
    int ok = sqlite3_step(q) == SQLITE_DONE;
    sqlite3_finalize(q);
    return ok;
}

/* Reconstruction uses one bounded row cache per open stream, not all bodies. */
static int row_load(Store *s, sqlite3_int64 at) {
    if (s->row_cache && at >= s->row_at && at - s->row_at < (sqlite3_int64)s->row_bytes)
        return 1;
    /* Rebuilding a different row overwrites the buffer before all checks finish. */
    s->row_bytes = 0;
    if (!s->row_cache && !(s->row_cache = malloc(ROW_MAX)))
        return 0;
    if (s->kind == 17)
        return vault_row_load(s, at);
    if (s->kind >= 4) {
        return load_event_row(s, at);
    }
    char sqltext[512];
    snprintf(
        sqltext, sizeof(sqltext),
        "SELECT offset,length,record_id,parent_id,actor_id,recipient_id,created_at,title,body,login,salt,password_hash,attributes,event_type,sender_id FROM %s WHERE stream=? AND offset<=? ORDER BY offset DESC LIMIT 1",
        row_tables[s->kind]);
    sqlite3_stmt *q = NULL;
    if (sqlite3_prepare_v2(s->db, sqltext, -1, &q, NULL) != SQLITE_OK)
        return 0;
    sqlite3_bind_int64(q, 1, s->id);
    sqlite3_bind_int64(q, 2, at);
    int ok = sqlite3_step(q) == SQLITE_ROW;
    if (ok) {
        sqlite3_int64 offset = sqlite3_column_int64(q, 0);
        int n = sqlite3_column_int(q, 1), an = sqlite3_column_bytes(q, 12),
            tl = sqlite3_column_bytes(q, 7), bl = sqlite3_column_bytes(q, 8),
            nl = sqlite3_column_bytes(q, 9);
        ok = n >= 128 && n <= ROW_MAX && offset >= 8 && offset <= at && at - offset < n &&
             tl <= 80 && bl <= 262144 && nl <= 32 && an >= 0 && an <= 256;
        if (ok && storage_version >= 5) {
            const int columns[] = {2, 3, 4, 5, 14};
            for (unsigned i = 0; i < sizeof(columns) / sizeof(*columns); i++) {
                sqlite3_int64 value = sqlite3_column_int64(q, columns[i]);
                if (sqlite3_column_type(q, columns[i]) != SQLITE_INTEGER || value < 0 ||
                    value > UINT32_MAX)
                    ok = 0;
            }
            sqlite3_int64 event = sqlite3_column_int64(q, 13);
            if (sqlite3_column_type(q, 6) != SQLITE_INTEGER || sqlite3_column_int64(q, 6) < 0 ||
                sqlite3_column_type(q, 13) != SQLITE_INTEGER || event < 0 || event > 255 ||
                (s->kind == 1 && event))
                ok = 0;
        }
        unsigned char *r = s->row_cache;
        if (ok) {
            memset(r, 0, (size_t)n);
            const unsigned char *a = sqlite3_column_blob(q, 12);
            unsigned char mail_attr[112], normalized_attr[128];
            if (storage_version >= 5) {
                size_t count = 0;
                if (an || sqlite3_column_type(q, 12) != SQLITE_BLOB ||
                    !normal_fields(s, offset, sqlite3_column_int(q, 13), normalized_attr, &count,
                                   0)) {
                    sqlite3_finalize(q);
                    return 0;
                }
                a = normalized_attr;
                an = (int)count;
            }
            if (storage_version >= 4 && s->kind == 2) {
                if (an != 48)
                    ok = 0;
                else {
                    unsigned count =
                        (a[0] == 'u' || a[0] == 'x') ? a[2] : (a[0] == 't' || a[0] == 'v');
                    ok = count <= 16 && n >= 128 + bl + (int)(4 * count);
                    if (ok) {
                        memcpy(mail_attr, a, 44);
                        memcpy(mail_attr + 44 + 4 * count, a + 44, 4);
                        sqlite3_stmt *attachments = NULL;
                        unsigned seen = 0;
                        ok =
                            sqlite3_prepare_v2(
                                s->db,
                                "SELECT ordinal,file_id FROM mail_attachments WHERE stream=? AND offset=? ORDER BY ordinal",
                                -1, &attachments, NULL) == SQLITE_OK;
                        if (ok) {
                            sqlite3_bind_int64(attachments, 1, s->id);
                            sqlite3_bind_int64(attachments, 2, offset);
                            int rc;
                            while ((rc = sqlite3_step(attachments)) == SQLITE_ROW) {
                                sqlite3_int64 file = sqlite3_column_int64(attachments, 1);
                                if (seen >= count ||
                                    sqlite3_column_int(attachments, 0) != (int)seen || file < 1 ||
                                    file > 2147483647) {
                                    ok = 0;
                                    break;
                                }
                                rput(mail_attr + 44 + 4 * seen, (uint32_t)file);
                                seen++;
                            }
                            if (rc != SQLITE_DONE || seen != count)
                                ok = 0;
                        }
                        sqlite3_finalize(attachments);
                        a = mail_attr;
                        an = 48 + (int)(4 * count);
                    }
                }
                if (!ok) {
                    sqlite3_finalize(q);
                    return 0;
                }
            }
            if (s->kind == 1) {
                ok = an == 64 && n >= 144 + bl;
                if (ok) {
                    memcpy(r, a, 16);
                    size_t base = (size_t)n - 44;
                    memcpy(r + base - 4, a + 16, 48);
                    rput(r, ((uint32_t)sqlite3_column_int64(q, 2)) | (rget(r) & 0x80000000u));
                    rput(r + 4, (uint32_t)sqlite3_column_int64(q, 3));
                    rput(r + 8, (unsigned)tl);
                    rput(r + 12, (unsigned)bl);
                    if (tl)
                        memcpy(r + 16, sqlite3_column_blob(q, 7), (size_t)tl);
                    if (bl)
                        memcpy(r + 96, sqlite3_column_blob(q, 8), (size_t)bl);
                    uint64_t t = (uint64_t)sqlite3_column_int64(q, 6);
                    rput(r + base - 4, (uint32_t)t);
                    rput(r + base, (uint32_t)(t >> 32));
                    if (nl)
                        memcpy(r + base + 4, sqlite3_column_blob(q, 9), (size_t)nl);
                    rput(r + base + 36, (uint32_t)sqlite3_column_int64(q, 5));
                }
            } else if (s->kind == 2) {
                ok = an >= 48;
                if (ok) {
                    unsigned count =
                        (a[0] == 'u' || a[0] == 'x') ? a[2] : (a[0] == 't' || a[0] == 'v');
                    ok = count <= 16 && an == 48 + (int)(4 * count) &&
                         n >= 128 + bl + (int)(4 * count);
                }
                if (ok) {
                    memcpy(r, a, 44);
                    memcpy(r + n - (an - 44), a + 44, (size_t)(an - 44));
                    rput(r + 8, (uint32_t)sqlite3_column_int64(q, 2));
                    rput(r + 12, (uint32_t)sqlite3_column_int64(q, 4));
                    rput(r + 16, (uint32_t)sqlite3_column_int64(q, 14));
                    rput(r + 24, (uint32_t)sqlite3_column_int64(q, 3));
                    rput(r + 20, (uint32_t)sqlite3_column_int64(q, 5));
                    rput(r + 28, (unsigned)tl);
                    rput(r + 32, (unsigned)bl);
                    uint64_t t = (uint64_t)sqlite3_column_int64(q, 6);
                    rput(r + 36, (uint32_t)t);
                    rput(r + 40, (uint32_t)(t >> 32));
                    if (tl)
                        memcpy(r + 44, sqlite3_column_blob(q, 7), (size_t)tl);
                    if (bl)
                        memcpy(r + 124, sqlite3_column_blob(q, 8), (size_t)bl);
                }
            } else {
                int draft = sqlite3_column_int(q, 13) == 'D' || sqlite3_column_int(q, 13) == 'd';
                ok = an == (draft ? 36 : 128) && (!draft || n >= 116 + bl);
                if (ok) {
                    if (draft) {
                        memcpy(r, a, 32);
                        memcpy(r + n - 4, a + 32, 4);
                        rput(r + 20, (unsigned)tl);
                        rput(r + 24, (unsigned)bl);
                        if (tl)
                            memcpy(r + 32, sqlite3_column_blob(q, 7), (size_t)tl);
                        if (bl)
                            memcpy(r + 112, sqlite3_column_blob(q, 8), (size_t)bl);
                    } else
                        memcpy(r, a, 128);
                    rput(r + 4, (uint32_t)sqlite3_column_int64(q, 2));
                    if (r[0] == 'A' || r[0] == 'J')
                        if (nl)
                            memcpy(r + 8, sqlite3_column_blob(q, 9), (size_t)nl);
                    if (strchr("AJPQ", r[0])) {
                        ok = sqlite3_column_bytes(q, 10) == 16 && sqlite3_column_bytes(q, 11) == 32;
                        if (ok) {
                            memcpy(r + 40, sqlite3_column_blob(q, 10), 16);
                            memcpy(r + 56, sqlite3_column_blob(q, 11), 32);
                        }
                    }
                }
            }
            if (ok)
                ok = row_size((unsigned)s->kind, r) == (size_t)n;
            if (ok && storage_version >= 5)
                ok = event_sum(r, (size_t)n) == rget(r + n - 4);
            if (ok) {
                s->row_at = offset;
                s->row_bytes = (size_t)n;
            }
        }
    }
    sqlite3_finalize(q);
    return ok;
}
static int row_block(Store *s, sqlite3_int64 number, unsigned char *out) {
    if (number < 0 || number > INT64_MAX / BLOCK)
        return 0;
    sqlite3_int64 begin = number * BLOCK;
    sqlite3_int64 end = s->length;
    if (end > begin && end - begin > BLOCK)
        end = begin + BLOCK;
    memset(out, 0, BLOCK);
    if (begin == 0 && end) {
        sqlite3_stmt *q = NULL;
        int ok = sqlite3_prepare_v2(s->db, "SELECT magic FROM record_streams WHERE stream=?", -1,
                                    &q, NULL) == SQLITE_OK;
        if (ok) {
            sqlite3_bind_int64(q, 1, s->id);
            ok = sqlite3_step(q) == SQLITE_ROW && sqlite3_column_bytes(q, 0) == 8;
            if (ok)
                memcpy(out, sqlite3_column_blob(q, 0), 8);
        }
        sqlite3_finalize(q);
        if (!ok)
            return 0;
    }
    sqlite3_int64 at = begin < 8 ? 8 : begin;
    while (at < end) {
        if (!row_load(s, at))
            return 0;
        size_t available = s->row_bytes - (size_t)(at - s->row_at), n = (size_t)(end - at);
        if (n > available)
            n = available;
        memcpy(out + (at - begin), s->row_cache + (at - s->row_at), n);
        at += (sqlite3_int64)n;
    }
    return 1;
}
static int row_insert(Store *s, sqlite3_int64 offset, const unsigned char *r, size_t n) {
    if (s->kind == 17)
        return vault_row_insert(s, offset, r, n);
    if (n < 32 || n > ROW_MAX || (s->kind <= 3 && (n < 128 || row_size((unsigned)s->kind, r) != n)))
        return 0;
    if (s->kind >= 4) {
        return insert_event_row(s, offset, r, n);
    }
    unsigned char attr[256], salt[16] = {0}, hash[32] = {0};
    size_t an = 0, tl = 0, bl = 0, nl = 0;
    const unsigned char *title = r, *body = r, *login = r;
    uint32_t id = 0, parent = 0, actor = 0, to = 0, sender = 0;
    uint64_t created = 0;
    int auth = 0;
    if (s->kind == 1) {
        size_t base = n - 44;
        id = rget(r) & 0x7fffffffu;
        parent = rget(r + 4);
        tl = rget(r + 8);
        bl = rget(r + 12);
        title = r + 16;
        body = r + 96;
        login = r + base + 4;
        nl = strnlen((const char *)login, 32);
        created = rget(r + base - 4) | ((uint64_t)rget(r + base) << 32);
        to = rget(r + base + 36);
        memcpy(attr, r, 16);
        memcpy(attr + 16, r + base - 4, 48);
        an = 64;
        memset(attr, 0, 16);
        rput(attr, rget(r) & 0x80000000u);
        memset(attr + 16, 0, 44);
    } else if (s->kind == 2) {
        unsigned count = (r[0] == 'u' || r[0] == 'x') ? r[2] : (r[0] == 't' || r[0] == 'v');
        an = 48 + 4 * count;
        id = rget(r + 8);
        parent = rget(r + 24);
        sender = rget(r + 16);
        actor = rget(r + 12);
        to = rget(r + 20);
        tl = rget(r + 28);
        bl = rget(r + 32);
        title = r + 44;
        body = r + 124;
        created = rget(r + 36) | ((uint64_t)rget(r + 40) << 32);
        memcpy(attr, r, 44);
        memcpy(attr + 44, r + n - (an - 44), an - 44);
        memset(attr + 8, 0, 36);
        if (storage_version >= 4) {
            memcpy(attr + 44, r + n - 4, 4);
            an = 48;
        }
    } else {
        id = rget(r + 4);
        int draft = r[0] == 'D' || r[0] == 'd';
        if (draft) {
            tl = rget(r + 20);
            bl = rget(r + 24);
            title = r + 32;
            body = r + 112;
            memcpy(attr, r, 32);
            memcpy(attr + 32, r + n - 4, 4);
            an = 36;
            memset(attr + 20, 0, 8);
        } else {
            memcpy(attr, r, 128);
            an = 128;
        }
        memset(attr + 4, 0, 4);
        if (r[0] == 'A' || r[0] == 'J') {
            login = r + 8;
            nl = strnlen((const char *)login, 32);
            memset(attr + 8, 0, 32);
        }
        auth = strchr("AJPQ", r[0]) != NULL;
        if (auth) {
            memcpy(salt, r + 40, 16);
            memcpy(hash, r + 56, 32);
            memset(attr + 40, 0, 48);
        }
    }
    if (tl > 80 || bl > 262144 || nl > 32)
        return 0;
    char query[300];
    snprintf(query, sizeof(query), "INSERT INTO %s VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)",
             row_tables[s->kind]);
    sqlite3_stmt *q = NULL;
    int ok = sqlite3_prepare_v2(s->db, query, -1, &q, NULL) == SQLITE_OK;
    if (ok) {
        sqlite3_bind_int64(q, 1, s->id);
        sqlite3_bind_int64(q, 2, offset);
        sqlite3_bind_int64(q, 3, (sqlite3_int64)n);
        sqlite3_bind_int64(q, 4, id);
        sqlite3_bind_int64(q, 5, parent);
        sqlite3_bind_int64(q, 6, actor);
        sqlite3_bind_int64(q, 7, to);
        sqlite3_bind_int64(q, 8, (sqlite3_int64)created);
        sqlite3_bind_text(q, 9, (const char *)title, (int)tl, SQLITE_STATIC);
        sqlite3_bind_text(q, 10, (const char *)body, (int)bl, SQLITE_STATIC);
        sqlite3_bind_text(q, 11, (const char *)login, (int)nl, SQLITE_STATIC);
        sqlite3_bind_blob(q, 12, salt, auth ? 16 : 0, SQLITE_STATIC);
        sqlite3_bind_blob(q, 13, hash, auth ? 32 : 0, SQLITE_STATIC);
        sqlite3_bind_blob(q, 14, attr, storage_version >= 5 ? 0 : (int)an, SQLITE_STATIC);
        sqlite3_bind_int(q, 15, s->kind == 1 ? 0 : r[0]);
        sqlite3_bind_int64(q, 16, sender);
        ok = sqlite3_step(q) == SQLITE_DONE;
    }
    sqlite3_finalize(q);
    if (ok && storage_version >= 5)
        ok = normal_fields(s, offset, s->kind == 1 ? 0 : r[0], attr, &an, 1);
    if (ok && storage_version >= 4 && s->kind == 2) {
        unsigned count = (r[0] == 'u' || r[0] == 'x') ? r[2] : (r[0] == 't' || r[0] == 'v');
        q = NULL;
        ok =
            count <= 16 && sqlite3_prepare_v2(s->db, "INSERT INTO mail_attachments VALUES(?,?,?,?)",
                                              -1, &q, NULL) == SQLITE_OK;
        for (unsigned i = 0; ok && i < count; i++) {
            sqlite3_bind_int64(q, 1, s->id);
            sqlite3_bind_int64(q, 2, offset);
            sqlite3_bind_int(q, 3, (int)i);
            sqlite3_bind_int64(q, 4, rget(r + n - 4 - 4 * count + 4 * i));
            ok = sqlite3_step(q) == SQLITE_DONE;
            sqlite3_reset(q);
            sqlite3_clear_bindings(q);
        }
        sqlite3_finalize(q);
    }
    if (ok && storage_version >= 5) {
        Store check = *s;
        check.row_cache = NULL;
        check.row_bytes = 0;
        ok = row_load(&check, offset) && check.row_bytes == n && !memcmp(check.row_cache, r, n);
        free(check.row_cache);
    }
    return ok;
}
