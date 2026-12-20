#include "application_repository.h"
#include "app_limits.h"
#include "board_feature_store.h"
#include <string.h>

static const char *const note_keys[] = {
    [APPLICATION_FROM_BBS] = "FROMBBS",
    [APPLICATION_SYSOP_NOTE] = "SYSOPNOTE",
};

/** Match the entire stored key, including bytes after an embedded NUL.
 * Reject duplicate rows even when reading a legacy table without a key. */
static int read_note(sqlite3_stmt *s, ApplicationNotes *out) {
    if (sqlite3_column_type(s, 0) != SQLITE_TEXT || sqlite3_column_type(s, 1) != SQLITE_TEXT) {
        return 0;
    }
    const char *key = (const char *)sqlite3_column_text(s, 0);
    const char *value = (const char *)sqlite3_column_text(s, 1);
    int key_bytes = sqlite3_column_bytes(s, 0);
    int bytes = sqlite3_column_bytes(s, 1);
    if (!key || !value || bytes < 0 || (size_t)bytes >= sizeof(out->values[0]) ||
        strlen(value) != (size_t)bytes) {
        return 0;
    }
    for (size_t field = 0; field < sizeof(note_keys) / sizeof(*note_keys); field++) {
        if ((size_t)key_bytes != strlen(note_keys[field]) ||
            memcmp(key, note_keys[field], (size_t)key_bytes)) {
            continue;
        }
        if (out->present[field]) {
            return 0;
        }
        memcpy(out->values[field], value, (size_t)bytes + 1);
        out->present[field] = 1;
        return 1;
    }
    return 0;
}

int application_repository_load(uint32_t user, ApplicationNotes *out) {
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!feature_ready() || !user || user > MEMBER_MAX) {
        return 0;
    }
    sqlite3_stmt *s =
        feature_stmt("SELECT field,value FROM applications WHERE user=? ORDER BY field");
    if (!s) {
        return 0;
    }
    int ok = sqlite3_bind_int(s, 1, (int)user) == SQLITE_OK;
    int rc = SQLITE_DONE;
    while (ok && (rc = sqlite3_step(s)) == SQLITE_ROW) {
        ok = read_note(s, out);
    }
    sqlite3_finalize(s);
    if (!ok || rc != SQLITE_DONE) {
        memset(out, 0, sizeof(*out));
        return 0;
    }
    return 1;
}

int application_repository_save(uint32_t user, ApplicationNoteField field, const char *value) {
    if (!feature_ready() || !user || user > MEMBER_MAX || field < APPLICATION_FROM_BBS ||
        field > APPLICATION_SYSOP_NOTE || !value || strlen(value) > 320) {
        return 0;
    }
    sqlite3_stmt *s =
        feature_stmt("INSERT INTO applications VALUES(?,?,?) ON CONFLICT(user,field) DO UPDATE SET "
                     "value=excluded.value");
    if (!s) {
        return 0;
    }
    int ok = sqlite3_bind_int(s, 1, (int)user) == SQLITE_OK &&
             sqlite3_bind_text(s, 2, note_keys[field], -1, SQLITE_STATIC) == SQLITE_OK &&
             sqlite3_bind_text(s, 3, value, -1, SQLITE_STATIC) == SQLITE_OK &&
             sqlite3_step(s) == SQLITE_DONE;
    sqlite3_finalize(s);
    return ok;
}
