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

int member_settings_repository_menu_get(uint32_t user, unsigned *mode) {
    if (!mode) {
        return 0;
    }
    *mode = 0;
    if (!user) {
        return 0;
    }
    sqlite3_stmt *s = feature_ready_stmt("SELECT value FROM menu_preferences WHERE id=?");
    if (!s) {
        return 0;
    }
    int ok = sqlite3_bind_int64(s, 1, user) == SQLITE_OK;
    unsigned value = 1;
    int rc = ok ? sqlite3_step(s) : SQLITE_ERROR;
    if (rc == SQLITE_ROW) {
        sqlite3_int64 n = sqlite3_column_int64(s, 0);
        ok = sqlite3_column_type(s, 0) == SQLITE_INTEGER && n >= 0 && n <= 2;
        if (ok) {
            value = (unsigned)n;
        }
    } else {
        ok = rc == SQLITE_DONE;
    }
    if (sqlite3_finalize(s) != SQLITE_OK) {
        ok = 0;
    }
    if (ok) {
        *mode = value;
    }
    return ok;
}

int member_settings_repository_menu_save(uint32_t user, unsigned mode) {
    if (!user || mode > 2) {
        return 0;
    }
    sqlite3_stmt *s = feature_ready_stmt(
        "INSERT INTO menu_preferences VALUES(?,?) ON CONFLICT(id) DO UPDATE SET value=excluded.value");
    if (!s) {
        return 0;
    }
    int ok = sqlite3_bind_int64(s, 1, user) == SQLITE_OK &&
             sqlite3_bind_int(s, 2, (int)mode) == SQLITE_OK && sqlite3_step(s) == SQLITE_DONE;
    if (sqlite3_finalize(s) != SQLITE_OK) {
        ok = 0;
    }
    return ok;
}

int member_settings_repository_ui_get(uint32_t user, char out[32]) {
    if (!out) {
        return 0;
    }
    *out = 0;
    if (!user) {
        return 0;
    }
    sqlite3_stmt *s = feature_ready_stmt("SELECT profile FROM ui_preferences WHERE user=?");
    if (!s) {
        return 0;
    }
    int ok = sqlite3_bind_int64(s, 1, user) == SQLITE_OK;
    int rc = ok ? sqlite3_step(s) : SQLITE_ERROR;
    if (rc == SQLITE_ROW) {
        const char *name = (const char *)sqlite3_column_text(s, 0);
        ok = sqlite3_column_type(s, 0) == SQLITE_TEXT && ui_profile_valid(name) &&
             (int)strlen(name) == sqlite3_column_bytes(s, 0);
        if (ok) {
            strcpy(out, name);
        }
    } else {
        ok = rc == SQLITE_DONE;
    }
    if (sqlite3_finalize(s) != SQLITE_OK) {
        ok = 0;
    }
    if (!ok) {
        *out = 0;
    }
    return ok;
}

int member_settings_repository_ui_save(uint32_t user, const char *name) {
    if (!user || !name || (*name && !ui_profile_valid(name))) {
        return 0;
    }
    sqlite3_stmt *s = feature_ready_stmt(
        *name
            ? "INSERT INTO ui_preferences VALUES(?,?) ON CONFLICT(user) DO UPDATE SET profile=excluded.profile"
            : "DELETE FROM ui_preferences WHERE user=?");
    if (!s) {
        return 0;
    }
    int ok = sqlite3_bind_int64(s, 1, user) == SQLITE_OK;
    if (ok && *name) {
        ok = sqlite3_bind_text(s, 2, name, -1, SQLITE_TRANSIENT) == SQLITE_OK;
    }
    if (ok) {
        ok = sqlite3_step(s) == SQLITE_DONE;
    }
    if (sqlite3_finalize(s) != SQLITE_OK) {
        ok = 0;
    }
    return ok;
}

int member_settings_repository_language_get(uint32_t user, char out[LOCALE_TAG_SIZE]) {
    if (!out) {
        return 0;
    }
    *out = 0;
    if (!user) {
        return 0;
    }
    sqlite3_stmt *s = feature_ready_stmt("SELECT tag FROM display_languages WHERE user=?");
    if (!s) {
        return 0;
    }
    int ok = sqlite3_bind_int64(s, 1, user) == SQLITE_OK;
    int status = ok ? sqlite3_step(s) : SQLITE_ERROR;
    if (status == SQLITE_ROW) {
        const char *tag = (const char *)sqlite3_column_text(s, 0);
        ok = sqlite3_column_type(s, 0) == SQLITE_TEXT && locale_tag_valid(tag) &&
             (int)strlen(tag) == sqlite3_column_bytes(s, 0);
        if (ok) {
            strcpy(out, tag);
        }
    } else {
        ok = status == SQLITE_DONE;
    }
    if (sqlite3_finalize(s) != SQLITE_OK) {
        ok = 0;
    }
    if (!ok) {
        *out = 0;
    }
    return ok;
}

int member_settings_repository_language_save(uint32_t user, const char *tag) {
    if (!user || !locale_tag_valid(tag)) {
        return 0;
    }
    sqlite3_stmt *s = feature_ready_stmt(
        "INSERT INTO display_languages(user,tag) VALUES(?,?) ON CONFLICT(user) DO UPDATE SET tag=excluded.tag");
    if (!s) {
        return 0;
    }
    int ok = sqlite3_bind_int64(s, 1, user) == SQLITE_OK &&
             sqlite3_bind_text(s, 2, tag, -1, SQLITE_TRANSIENT) == SQLITE_OK &&
             sqlite3_step(s) == SQLITE_DONE;
    if (sqlite3_finalize(s) != SQLITE_OK) {
        ok = 0;
    }
    return ok;
}

/** The caller publishes the value only after successful finalization. A missing
 * row retains the setting-specific sentinel (zero for theme, -1 for charset). */
static int read_choice(uint32_t user, const char *sql, int first, int limit, int *value) {
    if (!user) {
        return 0;
    }
    sqlite3_stmt *s = feature_ready_stmt(sql);
    if (!s) {
        return 0;
    }
    int status = sqlite3_bind_int64(s, 1, user) == SQLITE_OK ? sqlite3_step(s) : SQLITE_ERROR;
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

static int write_choice(uint32_t user, int value, int unset, const char *remove_sql,
                        const char *save_sql) {
    sqlite3_stmt *s = feature_ready_stmt(value == unset ? remove_sql : save_sql);
    if (!s) {
        return 0;
    }
    int ok = sqlite3_bind_int64(s, 1, user) == SQLITE_OK;
    if (ok && value != unset) {
        ok = sqlite3_bind_int(s, 2, value) == SQLITE_OK;
    }
    if (ok) {
        ok = sqlite3_step(s) == SQLITE_DONE;
    }
    return sqlite3_finalize(s) == SQLITE_OK && ok;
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
    if (!user || (theme != DISPLAY_THEME_UNSET && !display_theme_valid(theme))) {
        return 0;
    }
    return write_choice(
        user, theme, DISPLAY_THEME_UNSET, "DELETE FROM display_themes WHERE user=?",
        "INSERT INTO display_themes(user,theme) VALUES(?,?) ON CONFLICT(user) DO UPDATE SET theme=excluded.theme");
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
    if (!user || (encoding != CHARSET_UNSET && !terminal_encoding_valid(encoding))) {
        return 0;
    }
    return write_choice(
        user, encoding, CHARSET_UNSET, "DELETE FROM terminal_charsets WHERE user=?",
        "INSERT INTO terminal_charsets(user,encoding) VALUES(?,?) ON CONFLICT(user) DO UPDATE SET encoding=excluded.encoding");
}

int member_settings_repository_check_get(uint32_t user, unsigned kind, const char *scope,
                                         uint64_t *stamp) {
    if (!stamp) {
        return 0;
    }
    *stamp = 0;
    if (!user || kind >= MEMBER_CHECK_KIND_COUNT || !scope ||
        ((kind >= 3 && kind != MEMBER_CHECK_VS) && *scope)) {
        return 0;
    }
    sqlite3_stmt *s = feature_ready_stmt(
        *scope ? "SELECT stamp FROM news_scoped WHERE user=? AND kind=? AND scope=?"
               : "SELECT stamp FROM news WHERE user=? AND kind=?");
    if (!s) {
        return 0;
    }
    int ok = sqlite3_bind_int64(s, 1, user) == SQLITE_OK &&
             sqlite3_bind_int(s, 2, (int)kind) == SQLITE_OK;
    if (ok && *scope) {
        ok = sqlite3_bind_text(s, 3, scope, -1, SQLITE_TRANSIENT) == SQLITE_OK;
    }
    uint64_t value = 0;
    int rc = ok ? sqlite3_step(s) : SQLITE_ERROR;
    if (rc == SQLITE_ROW) {
        sqlite3_int64 n = sqlite3_column_int64(s, 0);
        ok = sqlite3_column_type(s, 0) == SQLITE_INTEGER && n >= 0;
        if (ok) {
            value = (uint64_t)n;
        }
    } else {
        ok = rc == SQLITE_DONE;
    }
    if (sqlite3_finalize(s) != SQLITE_OK) {
        ok = 0;
    }
    if (ok) {
        *stamp = value;
    }
    return ok;
}

int member_settings_repository_check_save(uint32_t user, unsigned kind, const char *scope,
                                          uint64_t stamp) {
    if (!user || kind >= MEMBER_CHECK_KIND_COUNT || !scope ||
        ((kind >= 3 && kind != MEMBER_CHECK_VS) && *scope) || stamp > INT64_MAX) {
        return 0;
    }
    sqlite3_stmt *s = feature_ready_stmt(
        *scope
            ? "INSERT INTO news_scoped(user,kind,stamp,scope) VALUES(?,?,?,?) ON CONFLICT(user,kind,scope) DO UPDATE SET stamp=max(stamp,excluded.stamp)"
            : "INSERT INTO news VALUES(?,?,?) ON CONFLICT(user,kind) DO UPDATE SET stamp=max(stamp,excluded.stamp)");
    if (!s) {
        return 0;
    }
    int ok = sqlite3_bind_int64(s, 1, user) == SQLITE_OK &&
             sqlite3_bind_int(s, 2, (int)kind) == SQLITE_OK &&
             sqlite3_bind_int64(s, 3, (sqlite3_int64)stamp) == SQLITE_OK;
    if (ok && *scope) {
        ok = sqlite3_bind_text(s, 4, scope, -1, SQLITE_TRANSIENT) == SQLITE_OK;
    }
    if (ok) {
        ok = sqlite3_step(s) == SQLITE_DONE;
    }
    if (sqlite3_finalize(s) != SQLITE_OK) {
        ok = 0;
    }
    return ok;
}

int member_settings_repository_sequencer_set(uint32_t user, unsigned kind, uint64_t stamp) {
    if (!user || (kind < MEMBER_CHECK_MMM || kind >= MEMBER_CHECK_KIND_COUNT) ||
        stamp > INT64_MAX) {
        return 0;
    }
    sqlite3_stmt *s = feature_ready_stmt(
        "INSERT INTO news(user,kind,stamp) VALUES(?,?,?) ON CONFLICT(user,kind) DO UPDATE SET stamp=excluded.stamp");
    if (!s) {
        return 0;
    }
    int ok = sqlite3_bind_int64(s, 1, user) == SQLITE_OK &&
             sqlite3_bind_int(s, 2, (int)kind) == SQLITE_OK &&
             sqlite3_bind_int64(s, 3, (sqlite3_int64)stamp) == SQLITE_OK &&
             sqlite3_step(s) == SQLITE_DONE;
    if (sqlite3_finalize(s) != SQLITE_OK) {
        ok = 0;
    }
    return ok;
}
