/* Missing rows use member defaults. Failed reads must stay distinguishable. */
#include "board_feature_store.h"
#include <string.h>
#include "member_settings_repository.h"
#include "member_core.h"
#include <time.h>
#include "ui_profile.h"

int member_settings_repository_ready(void) {
    return feature_ready();
}

int member_settings_repository_now(uint64_t *stamp) {
    if (!stamp) {
        return 0;
    }
    *stamp = 0;
    time_t now = time(NULL);
    if (now < 0) {
        return 0;
    }
    *stamp = (uint64_t)now;
    return 1;
}

static sqlite3_stmt *setting_statement(uint32_t user, const char *sql) {
    return user ? feature_ready_key_stmt(sql, user) : NULL;
}

/** The caller publishes the value only after successful finalization. A missing
 * row retains the setting-specific default (menu 1, theme 0, charset -1). */
static int read_choice(uint32_t user, const char *sql, int first, int limit, int *value) {
    sqlite3_stmt *s = setting_statement(user, sql);
    if (!s) {
        return 0;
    }
    int status = sqlite3_step(s);
    int ok = status == SQLITE_DONE;
    if (status == SQLITE_ROW) {
        sqlite3_int64 n = sqlite3_column_int64(s, 0);
        ok = sqlite3_column_type(s, 0) == SQLITE_INTEGER && n >= first && n < limit;
        if (ok) {
            *value = (int)n;
        }
    }
    return sqlite3_finalize(s) == SQLITE_OK && ok;
}

int member_settings_repository_menu_get(uint32_t user, unsigned *mode) {
    if (!mode) {
        return 0;
    }
    *mode = 0;
    int choice = 1;
    if (!read_choice(user, "SELECT value FROM menu_preferences WHERE id=?", 0, 3, &choice)) {
        return 0;
    }
    *mode = (unsigned)choice;
    return 1;
}

/* Always release the statement, even if binding or stepping failed. */
static int finish_settings_write(sqlite3_stmt *s, int bound) {
    int done = bound && sqlite3_step(s) == SQLITE_DONE;
    return sqlite3_finalize(s) == SQLITE_OK && done;
}

static int remove_setting(uint32_t user, const char *sql) {
    sqlite3_stmt *s = setting_statement(user, sql);
    return s && finish_settings_write(s, 1);
}

static int write_choice(uint32_t user, const char *sql, int value) {
    sqlite3_stmt *s = setting_statement(user, sql);
    if (!s) {
        return 0;
    }
    int bound = sqlite3_bind_int(s, 2, value) == SQLITE_OK;
    return finish_settings_write(s, bound);
}

int member_settings_repository_menu_save(uint32_t user, unsigned mode) {
    if (mode > 2) {
        return 0;
    }
    return write_choice(
        user,
        "INSERT INTO menu_preferences VALUES(?,?) ON CONFLICT(id) DO UPDATE SET value=excluded.value",
        (int)mode);
}

/* Missing rows have an empty value. Reject malformed text, including embedded NUL. */
static int read_text_setting(uint32_t user, const char *sql, int (*valid)(const char *), char *out,
                             size_t capacity) {
    if (!out) {
        return 0;
    }
    *out = 0;
    sqlite3_stmt *s = setting_statement(user, sql);
    if (!s) {
        return 0;
    }
    int status = sqlite3_step(s);
    int ok = status == SQLITE_DONE;
    if (status == SQLITE_ROW) {
        const char *text = (const char *)sqlite3_column_text(s, 0);
        ok = sqlite3_column_type(s, 0) == SQLITE_TEXT && text && valid(text);
        size_t length = ok ? strlen(text) : 0;
        ok = ok && length < capacity && length == (size_t)sqlite3_column_bytes(s, 0);
        if (ok) {
            memcpy(out, text, length + 1);
        }
    }
    if (sqlite3_finalize(s) != SQLITE_OK) {
        ok = 0;
    }
    if (!ok) {
        *out = 0;
    }
    return ok;
}

static int write_text_setting(uint32_t user, const char *sql, const char *value) {
    sqlite3_stmt *s = setting_statement(user, sql);
    if (!s) {
        return 0;
    }
    int bound = sqlite3_bind_text(s, 2, value, -1, SQLITE_TRANSIENT) == SQLITE_OK;
    return finish_settings_write(s, bound);
}

int member_settings_repository_ui_get(uint32_t user, char out[32]) {
    return read_text_setting(user, "SELECT profile FROM ui_preferences WHERE user=?",
                             ui_profile_valid, out, 32);
}

int member_settings_repository_ui_save(uint32_t user, const char *name) {
    if (!user || !name || (*name && !ui_profile_valid(name))) {
        return 0;
    }
    if (!*name) {
        return remove_setting(user, "DELETE FROM ui_preferences WHERE user=?");
    }
    return write_text_setting(
        user,
        "INSERT INTO ui_preferences VALUES(?,?) ON CONFLICT(user) DO UPDATE SET profile=excluded.profile",
        name);
}

int member_settings_repository_language_get(uint32_t user, char out[LOCALE_TAG_SIZE]) {
    return read_text_setting(user, "SELECT tag FROM display_languages WHERE user=?",
                             locale_tag_valid, out, LOCALE_TAG_SIZE);
}

int member_settings_repository_language_save(uint32_t user, const char *tag) {
    if (!user || !locale_tag_valid(tag)) {
        return 0;
    }
    return write_text_setting(
        user,
        "INSERT INTO display_languages(user,tag) VALUES(?,?) ON CONFLICT(user) DO UPDATE SET tag=excluded.tag",
        tag);
}

int member_settings_repository_theme_get(uint32_t user, DisplayTheme *out) {
    if (!out) {
        return 0;
    }
    int choice = DISPLAY_THEME_UNSET;
    int ok = read_choice(user, "SELECT theme FROM display_themes WHERE user=?",
                         DISPLAY_THEME_DEFAULT, DISPLAY_THEME_COUNT, &choice);
    *out = ok ? (DisplayTheme)choice : DISPLAY_THEME_UNSET;
    return ok;
}

int member_settings_repository_theme_save(uint32_t user, DisplayTheme theme) {
    if (theme != DISPLAY_THEME_UNSET && !display_theme_valid(theme)) {
        return 0;
    }
    if (theme == DISPLAY_THEME_UNSET) {
        return remove_setting(user, "DELETE FROM display_themes WHERE user=?");
    }
    return write_choice(
        user,
        "INSERT INTO display_themes(user,theme) VALUES(?,?) ON CONFLICT(user) DO UPDATE SET theme=excluded.theme",
        theme);
}

int member_settings_repository_charset_get(uint32_t user, TerminalEncoding *out) {
    if (!out) {
        return 0;
    }
    int choice = CHARSET_UNSET;
    int ok = read_choice(user, "SELECT encoding FROM terminal_charsets WHERE user=?", CHARSET_UTF8,
                         CHARSET_COUNT, &choice);
    *out = ok ? (TerminalEncoding)choice : CHARSET_UNSET;
    return ok;
}

int member_settings_repository_charset_save(uint32_t user, TerminalEncoding encoding) {
    if (encoding != CHARSET_UNSET && !terminal_encoding_valid(encoding)) {
        return 0;
    }
    if (encoding == CHARSET_UNSET) {
        return remove_setting(user, "DELETE FROM terminal_charsets WHERE user=?");
    }
    return write_choice(
        user,
        "INSERT INTO terminal_charsets(user,encoding) VALUES(?,?) ON CONFLICT(user) DO UPDATE SET encoding=excluded.encoding",
        encoding);
}

/* Keep the repository's legacy key range. Member Core separately checks
 * which scopes a caller can supply and validates their syntax. */
static int valid_check_kind(unsigned kind, int scoped) {
    return kind < MEMBER_CHECK_KIND_COUNT &&
           (!scoped || kind < MEMBER_CHECK_MMM || kind == MEMBER_CHECK_VS);
}

static sqlite3_stmt *prepare_stamp_reader(uint32_t user, unsigned kind, int scoped) {
    if (!valid_check_kind(kind, scoped)) {
        return NULL;
    }
    const char *sql = scoped ? "SELECT stamp FROM news_scoped WHERE user=? AND kind=? AND scope=?"
                             : "SELECT stamp FROM news WHERE user=? AND kind=?";
    sqlite3_stmt *s = setting_statement(user, sql);
    if (s && sqlite3_bind_int(s, 2, (int)kind) != SQLITE_OK) {
        sqlite3_finalize(s);
        return NULL;
    }
    return s;
}

static int read_stamp(sqlite3_stmt *s, const char *scope, uint64_t *stamp) {
    if (*scope && sqlite3_bind_text(s, 3, scope, -1, SQLITE_TRANSIENT) != SQLITE_OK) {
        return 0;
    }
    int rc = sqlite3_step(s);
    if (rc == SQLITE_DONE) {
        *stamp = 0;
        return 1;
    }
    if (rc != SQLITE_ROW || sqlite3_column_type(s, 0) != SQLITE_INTEGER) {
        return 0;
    }
    sqlite3_int64 n = sqlite3_column_int64(s, 0);
    if (n < 0) {
        return 0;
    }
    *stamp = (uint64_t)n;
    return 1;
}

sqlite3_stmt *feature_scoped_reader(uint32_t user, unsigned kind) {
    return prepare_stamp_reader(user, kind, 1);
}

int feature_read_scope(sqlite3_stmt *reader, const char *scope, uint64_t *stamp) {
    if (!reader || !scope || !*scope || !stamp || !feature_ready()) {
        return 0;
    }
    int ok = read_stamp(reader, scope, stamp);
    return sqlite3_reset(reader) == SQLITE_OK && ok;
}

int member_settings_repository_check_get(uint32_t user, unsigned kind, const char *scope,
                                         uint64_t *stamp) {
    if (!stamp) {
        return 0;
    }
    *stamp = 0;
    if (!scope) {
        return 0;
    }
    sqlite3_stmt *s = prepare_stamp_reader(user, kind, *scope != 0);
    if (!s) {
        return 0;
    }
    uint64_t value;
    int ok = read_stamp(s, scope, &value);
    if (sqlite3_finalize(s) != SQLITE_OK || !ok) {
        return 0;
    }
    *stamp = value;
    return 1;
}

/* The caller chooses whether the stored stamp can move backward. */
static int write_stamp(uint32_t user, unsigned kind, const char *scope, uint64_t stamp,
                       const char *sql) {
    if (stamp > INT64_MAX) {
        return 0;
    }
    sqlite3_stmt *s = setting_statement(user, sql);
    if (!s) {
        return 0;
    }
    int ok = sqlite3_bind_int(s, 2, (int)kind) == SQLITE_OK &&
             sqlite3_bind_int64(s, 3, (sqlite3_int64)stamp) == SQLITE_OK;
    if (ok && *scope) {
        ok = sqlite3_bind_text(s, 4, scope, -1, SQLITE_TRANSIENT) == SQLITE_OK;
    }
    return finish_settings_write(s, ok);
}

int member_settings_repository_check_save(uint32_t user, unsigned kind, const char *scope,
                                          uint64_t stamp) {
    if (!user || !scope || !valid_check_kind(kind, *scope != 0)) {
        return 0;
    }
    const char *sql =
        *scope ? "INSERT INTO news_scoped(user,kind,stamp,scope) VALUES(?,?,?,?) "
                 "ON CONFLICT(user,kind,scope) DO UPDATE SET stamp=max(stamp,excluded.stamp)"
               : "INSERT INTO news VALUES(?,?,?) "
                 "ON CONFLICT(user,kind) DO UPDATE SET stamp=max(stamp,excluded.stamp)";
    return write_stamp(user, kind, scope, stamp, sql);
}

int member_settings_repository_sequencer_set(uint32_t user, unsigned kind, uint64_t stamp) {
    if (kind < MEMBER_CHECK_MMM || kind >= MEMBER_CHECK_KIND_COUNT) {
        return 0;
    }
    return write_stamp(user, kind, "", stamp,
                       "INSERT INTO news(user,kind,stamp) VALUES(?,?,?) "
                       "ON CONFLICT(user,kind) DO UPDATE SET stamp=excluded.stamp");
}
