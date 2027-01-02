#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "profile_store.h"
#include "app_limits.h"
#include "journal_number.h"
#include "journal_text.h"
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

typedef enum {
    PROFILE_LOOKUP,
    PROFILE_WRITE_TEXT,
    PROFILE_WRITE_MODE,
    PROFILE_STATEMENTS
} ProfileStatement;

static sqlite3_stmt *profile_statements[PROFILE_STATEMENTS];

/* The index reuses the statement, never a visibility decision. Copy the
 * current row before resetting the cursor. */
static sqlite3_stmt *profile_query(ProfileStatement operation, uint32_t owner, unsigned field) {
    static const char *const sql[PROFILE_STATEMENTS] = {
        [PROFILE_LOOKUP] = "SELECT value,mode FROM fields WHERE u=? AND f=?",
        [PROFILE_WRITE_TEXT] = "INSERT INTO fields(u,f,value) VALUES(?,?,?) "
                               "ON CONFLICT(u,f) DO UPDATE SET value=excluded.value",
        [PROFILE_WRITE_MODE] = "INSERT INTO fields(u,f,mode) VALUES(?,?,?) "
                               "ON CONFLICT(u,f) DO UPDATE SET mode=excluded.mode",
    };
    sqlite3_stmt *q =
        db_statement_prepare(&profiles_db, &profile_statements[operation], sql[operation]);
    if (sqlite3_bind_int(q, 1, (int)owner) != SQLITE_OK ||
        sqlite3_bind_int(q, 2, (int)field) != SQLITE_OK) {
        db_die(&profiles_db);
    }
    return q;
}

static void profile_db_set(uint32_t owner, unsigned field, const char *text, int mode) {
    /* NULL changes only the mode. An empty string explicitly clears the old text. */
    ProfileStatement operation = text ? PROFILE_WRITE_TEXT : PROFILE_WRITE_MODE;
    sqlite3_stmt *q = profile_query(operation, owner, field);
    int rc = text ? sqlite3_bind_text(q, 3, text, -1, SQLITE_STATIC) : sqlite3_bind_int(q, 3, mode);
    if (rc != SQLITE_OK || sqlite3_step(q) != SQLITE_DONE) {
        db_die(&profiles_db);
    }
    db_statement_reset(&profiles_db, q);
}

typedef struct {
    const char *text;
    unsigned mode;
} ProfileEntry;

/** Save a non-NULL value before resetting the statement. Only stored values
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
    sqlite3_stmt *query = profile_query(PROFILE_LOOKUP, owner, field);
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
    db_statement_reset(&profiles_db, query);
    if (!entry.text) {
        entry.text = legacy_value(owner, field);
    }
    return entry;
}

static Durable journal = {-1, 0, 0};
/* Keep the largest private buffer off the worker stack. */
static JournalText pending;
static unsigned pending_field;
static char pending_text[CONTENT_BODY + 1];

static int apply_fragment(const DurableRow *row) {
    JournalTextStatus status = journal_text_next(&pending, row);
    if (status != JOURNAL_TEXT_COMPLETE) {
        return status == JOURNAL_TEXT_MORE;
    }
    if (!profile_text_valid(pending_field, pending.text)) {
        return 0;
    }
    profile_db_set(pending.target, pending_field, pending.text, 0);
    pending.target = 0;
    return 1;
}

static int apply(void *unused, const DurableRow *row) {
    (void)unused;
    if (!members_name(row->target) || !members_name(row->actor)) {
        return 0;
    }
    if (pending.target) {
        return apply_fragment(row);
    }
    uint32_t field;
    uint32_t value;
    const char *cursor = row->text;
    if (!journal_number32(&cursor, PROFILE_BUFFER, ' ', &field) ||
        !journal_number32(&cursor, CONTENT_BODY, '\0', &value)) {
        return 0;
    }
    if (row->kind == 'V') {
        if (!profile_visibility_valid(field, value)) {
            return 0;
        }
        profile_db_set(row->target, field, NULL, (int)value);
        return 1;
    }
    if (row->kind != 'I' ||
        !journal_text_begin(&pending, row, value, pending_text, sizeof(pending_text))) {
        return 0;
    }
    pending_field = field;
    return 1;
}

static void finish_profile_store(void (*finish)(DbIndex *)) {
    dj_close(&journal);
    db_statements_finalize(&profiles_db, profile_statements, PROFILE_STATEMENTS);
    finish(&profiles_db);
    for (unsigned i = 0; i < PROFILE_TEXT_SLOTS; i++) {
        sqlite3_free(profile_texts[i]);
        profile_texts[i] = NULL;
    }
    pending.target = 0;
}

void profile_store_close(void) {
    finish_profile_store(db_close);
}

int profile_store_open(const char *base) {
    profile_store_close();
    if (!base) {
        return 1;
    }
    char path[4096];
    int n = snprintf(path, sizeof(path), "%s.profile", base);
    if (n <= 0 || (size_t)n >= sizeof(path)) {
        return 0;
    }
    if (members_profile_marker(0)) {
        struct stat st;
        if (storage_stat(path, &st)) {
            return 0;
        }
    }
    db_open(&profiles_db, base, "profile-index", 1);
    db_exec(
        &profiles_db,
        "DROP TABLE IF EXISTS fields;CREATE TABLE fields(u INTEGER,f INTEGER,value TEXT,mode INTEGER,PRIMARY KEY(u,f)) WITHOUT ROWID;");
    if (!dj_open(&journal, path, "LNPROF01", apply, NULL) || pending.target ||
        (members_profile_marker(0) && !journal.sequence)) {
        finish_profile_store(db_discard);
        return 0;
    }
    return 1;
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
static int append_profile(DurableRow *row) {
    if (!members_profile_marker(row->target)) {
        return 0;
    }
    return dj_append_apply(&journal, row, apply, NULL);
}

/** Write one authorized text change. An empty value still requires both
 * the initial length record and the final commit, but no text fragments. */
static int write_profile_text(uint32_t actor, uint32_t owner, unsigned field, const char *text) {
    if (!members_name(owner) || !profile_text_valid(field, text)) {
        return -1;
    }
    DurableRow row = {.actor = actor, .target = owner};
    size_t bytes = strlen(text);
    snprintf(row.text, sizeof(row.text), "%u %zu", field, bytes);
    return journal_text_write(&row, text, bytes, append_profile);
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
    DurableRow row = {.kind = 'V', .actor = owner, .target = owner};
    snprintf(row.text, sizeof(row.text), "%u %u", field, mode);
    return append_profile(&row);
}

int profile_match(uint32_t u, uint32_t viewer, int field, const char *query) {
    if (!strcmp(query, "*")) {
        return 1;
    }
    for (unsigned f = 0; f < PROFILE_FIELDS; f++) {
        if (field < 0 || (unsigned)field == f) {
            char scratch[16];
            const char *v = profile_visible(u, viewer, f, scratch);
            if (*v && strstr(v, query)) {
                return 1;
            }
        }
    }
    return 0;
}
