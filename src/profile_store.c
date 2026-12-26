#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "utf8_scalar.h"
#include "profile_store.h"
#include "app_limits.h"
#include "durable.h"
#include "members.h"
#include "extras.h"
#include "moderation.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "db_index.h"
static DbIndex profiles_db;
enum { PROFILE_TEXT_SLOTS = 32 };
static char *profile_texts[PROFILE_TEXT_SLOTS];
static unsigned text_slot;
static sqlite3_stmt *profile_query(const char *sql, uint32_t u, unsigned f) {
    sqlite3_stmt *q = NULL;
    if (sqlite3_prepare_v2(profiles_db.sql, sql, -1, &q, NULL) != SQLITE_OK)
        db_die(&profiles_db);
    sqlite3_bind_int(q, 1, (int)u);
    sqlite3_bind_int(q, 2, (int)f);
    return q;
}
static void profile_db_set(uint32_t u, unsigned f, const char *s, int mode) {
    sqlite3_stmt *q = profile_query(
        s ? "INSERT INTO fields(u,f,value) VALUES(?,?,?) ON CONFLICT(u,f) DO UPDATE SET value=excluded.value"
          : "INSERT INTO fields(u,f,mode) VALUES(?,?,?) ON CONFLICT(u,f) DO UPDATE SET mode=excluded.mode",
        u, f);
    if (s)
        sqlite3_bind_text(q, 3, s, -1, SQLITE_STATIC);
    else
        sqlite3_bind_int(q, 3, mode);
    if (sqlite3_step(q) != SQLITE_DONE)
        db_die(&profiles_db);
    sqlite3_finalize(q);
}
typedef struct {
    const char *text;
    unsigned mode;
} ProfileEntry;

/** Save a non-NULL value before finalizing the statement. Only stored values
 * consume slots, including an explicit clear of an older profile field. */
static const char *retain_profile_text(sqlite3_stmt *query) {
    unsigned slot = text_slot++ % PROFILE_TEXT_SLOTS;
    sqlite3_free(profile_texts[slot]);
    profile_texts[slot] = sqlite3_mprintf("%s", sqlite3_column_text(query, 0));
    if (!profile_texts[slot]) {
        db_die(&profiles_db);
    }
    return profile_texts[slot];
}

static const char *legacy_value(uint32_t owner, unsigned field) {
    if (field == PROFILE_FIELD_HANDLE) {
        return extras_handle(owner);
    }
    if (field == PROFILE_FIELD_BIO) {
        return extras_bio(owner);
    }
    return field <= PROFILE_FIELD_CONTACT ? extras_field(owner, field - 2) : "";
}

/** Read both columns from one index row. Visibility-only writes leave value
 * NULL, and text-only writes retain the original seven public field defaults.
 * The caller validates the owner and field and applies viewer restrictions. */
static ProfileEntry read_profile_entry(uint32_t owner, unsigned field) {
    ProfileEntry entry = {NULL, field <= PROFILE_FIELD_CONTACT};
    sqlite3_stmt *query =
        profile_query("SELECT value,mode FROM fields WHERE u=? AND f=?", owner, field);
    int result = sqlite3_step(query);
    if (result == SQLITE_ROW) {
        if (sqlite3_column_type(query, 0) != SQLITE_NULL) {
            entry.text = retain_profile_text(query);
        }
        if (sqlite3_column_type(query, 1) != SQLITE_NULL) {
            entry.mode = (unsigned)sqlite3_column_int(query, 1);
        }
    } else if (result != SQLITE_DONE) {
        db_die(&profiles_db);
    }
    sqlite3_finalize(query);
    if (!entry.text) {
        entry.text = legacy_value(owner, field);
    }
    return entry;
}

static Durable journal = {-1, 0, 0};
/* I declares the complete field size, J carries bytes and E commits it.
 * A zero user marks an idle journal. Keep large drafts off the worker stack. */
static struct {
    uint32_t user;
    uint32_t actor;
    unsigned field;
    size_t expected;
    size_t used;
    char text[CONTENT_BODY + 1];
} pending;

static int apply_fragment(const DurableRow *row) {
    if (row->target != pending.user || row->actor != pending.actor) {
        return 0;
    }
    size_t add = strlen(row->text);
    if (row->kind == 'J') {
        if (!add || add > pending.expected - pending.used) {
            return 0;
        }
        memcpy(pending.text + pending.used, row->text, add + 1);
        pending.used += add;
        return 1;
    }
    if (row->kind != 'E' || add || pending.used != pending.expected ||
        !profile_text_valid(pending.field, pending.text)) {
        return 0;
    }
    profile_db_set(pending.user, pending.field, pending.text, 0);
    pending.user = 0;
    return 1;
}

static int apply(void *unused, const DurableRow *r) {
    (void)unused;
    if (!members_name(r->target) || !members_name(r->actor)) {
        return 0;
    }
    if (pending.user) {
        return apply_fragment(r);
    }
    unsigned f, x;
    int n = 0;
    char canonical[40];
    if (sscanf(r->text, "%u %u%n", &f, &x, &n) != 2 || r->text[n])
        return 0;
    snprintf(canonical, sizeof(canonical), "%u %u", f, x);
    if (strcmp(canonical, r->text))
        return 0;
    if (r->kind == 'V') {
        if (!profile_visibility_valid(f, x)) {
            return 0;
        }
        profile_db_set(r->target, f, NULL, (int)x);
        return 1;
    }
    if (r->kind != 'I' || f > PROFILE_BUFFER || x > CONTENT_BODY) {
        return 0;
    }
    pending.user = r->target;
    pending.actor = r->actor;
    pending.field = f;
    pending.expected = x;
    pending.used = 0;
    pending.text[0] = 0;
    return 1;
}
void profile_store_close(void) {
    dj_close(&journal);
    db_close(&profiles_db);
    for (unsigned i = 0; i < PROFILE_TEXT_SLOTS; i++) {
        sqlite3_free(profile_texts[i]);
        profile_texts[i] = NULL;
    }
    pending.user = 0;
}

int profile_store_open(const char *base) {
    profile_store_close();
    if (!base)
        return 1;
    char path[4096];
    int n = snprintf(path, sizeof(path), "%s.profile", base);
    if (n <= 0 || (size_t)n >= sizeof(path))
        return 0;
    if (members_profile_marker(0)) {
        struct stat st;
        if (storage_stat(path, &st))
            return 0;
    }
    db_open(&profiles_db, base, "profile-index", 1);
    db_exec(
        &profiles_db,
        "DROP TABLE IF EXISTS fields;CREATE TABLE fields(u INTEGER,f INTEGER,value TEXT,mode INTEGER,PRIMARY KEY(u,f)) WITHOUT ROWID;");
    return dj_open(&journal, path, "LNPROF01", apply, NULL) && !pending.user &&
           (!members_profile_marker(0) || journal.sequence);
}
int profile_store_broken(void) {
    return journal.broken;
}

const char *profile_value(uint32_t owner, unsigned field) {
    if (!members_active(owner) || field > PROFILE_BUFFER) {
        return "";
    }
    return read_profile_entry(owner, field).text;
}

const char *profile_visible(uint32_t owner, uint32_t viewer, unsigned field, char scratch[16]) {
    if (!members_active(owner) || !members_active(viewer) || field >= PROFILE_FIELDS) {
        return "";
    }
    ProfileEntry entry = read_profile_entry(owner, field);
    if (owner == viewer || moderation_admin(viewer)) {
        return entry.text;
    }
    if (!entry.mode) {
        return "";
    }
    if (field == PROFILE_FIELD_BIRTHDAY && entry.mode == 2 && strlen(entry.text) == 10) {
        memcpy(scratch, entry.text + 5, 6);
        return scratch;
    }
    return entry.text;
}

/** Mark the owner's profile before writing. The recorded actor is the editor
 * of this change, including on every fragment of an administrative edit. */
static int append_profile(uint32_t actor, uint32_t owner, char kind, const char *text) {
    if (!members_profile_marker(owner)) {
        return 0;
    }
    DurableRow row = {0};
    row.actor = actor;
    row.target = owner;
    row.kind = kind;
    snprintf(row.text, sizeof(row.text), "%s", text);
    if (!dj_append(&journal, &row) || !apply(NULL, &row)) {
        journal.broken = 1;
        return 0;
    }
    return 1;
}

/** Write one authorized text change. An empty value still requires both
 * the initial length record and the final commit, but no text fragments. */
static int write_profile_text(uint32_t actor, uint32_t owner, unsigned field, const char *text) {
    if (!members_name(owner) || !profile_text_valid(field, text)) {
        return -1;
    }
    char head[40];
    size_t n = strlen(text);
    snprintf(head, sizeof(head), "%u %zu", field, n);
    if (!append_profile(actor, owner, 'I', head)) {
        return 0;
    }
    for (size_t pos = 0; pos < n;) {
        char chunk[DJ_TEXT + 1];
        size_t len = utf8_copy_chunk(chunk, sizeof(chunk), text + pos, n - pos);
        if (!append_profile(actor, owner, 'J', chunk)) {
            return 0;
        }
        pos += len;
    }
    return append_profile(actor, owner, 'E', "");
}

int profile_set(uint32_t owner, unsigned field, const char *text) {
    return write_profile_text(owner, owner, field, text);
}

int profile_admin_set(uint32_t actor, uint32_t target, unsigned field, const char *text) {
    if (!moderation_admin(actor) || !members_active(target) || field >= PROFILE_FIELDS) {
        return -1;
    }
    return write_profile_text(actor, target, field, text);
}

int profile_visibility(uint32_t owner, unsigned field, unsigned mode) {
    if (!members_name(owner) || !profile_visibility_valid(field, mode)) {
        return -1;
    }
    char value[40];
    snprintf(value, sizeof(value), "%u %u", field, mode);
    return append_profile(owner, owner, 'V', value);
}

int profile_match(uint32_t u, uint32_t viewer, int field, const char *query) {
    if (!strcmp(query, "*"))
        return 1;
    for (unsigned f = 0; f < PROFILE_FIELDS; f++)
        if (field < 0 || (unsigned)field == f) {
            char scratch[16];
            const char *v = profile_visible(u, viewer, f, scratch);
            if (*v && strstr(v, query))
                return 1;
        }
    return 0;
}
