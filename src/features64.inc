/* Stage64 persistent settings, checkpoint cursors and recoverable group moves.
 * Called only by the board owner; statements always bind user supplied values. */
static sqlite3 *features_db;
static int features_broken;

int feature_ready(void) {
    return features_db && !features_broken;
}

void feature_fail(void) {
    features_broken = 1;
}

int feature_exec(const char *sql) {
    return sqlite3_exec(features_db, sql, NULL, NULL, NULL) == SQLITE_OK;
}
sqlite3_stmt *feature_stmt(const char *sql) {
    sqlite3_stmt *s = NULL;
    if (sqlite3_prepare_v2(features_db, sql, -1, &s, NULL) != SQLITE_OK)
        return NULL;
    return s;
}
#include "member_settings_store.inc"
#include "mmm_notes_store.inc"
#include "wani_settings_store.inc"
#include "net_cock_store.inc"
#include "vs_store.inc"

int board_topology_repository_ready(void) {
    return feature_ready();
}

static int features_import(const char *base) {
    if (!storage_database())
        return 1;
    if (!feature_exec("CREATE TABLE IF NOT EXISTS storage_imports(name TEXT PRIMARY KEY)"))
        return 0;
    sqlite3_stmt *done = feature_stmt("SELECT 1 FROM storage_imports WHERE name='features'");
    if (!done)
        return 0;
    int exists = sqlite3_step(done) == SQLITE_ROW;
    sqlite3_finalize(done);
    if (exists)
        return 1;
    char path[4096];
    if (snprintf(path, sizeof(path), "%s.features.sqlite", base) >= (int)sizeof(path))
        return 0;
    struct stat st;
    int legacy = !lstat(path, &st);
    if (legacy && (!S_ISREG(st.st_mode) || st.st_nlink != 1))
        return 0;
    if (legacy) {
        sqlite3_stmt *attach = feature_stmt("ATTACH DATABASE ? AS legacy");
        if (!attach)
            return 0;
        sqlite3_bind_text(attach, 1, path, -1, SQLITE_STATIC);
        int ok = sqlite3_step(attach) == SQLITE_DONE;
        sqlite3_finalize(attach);
        if (!ok)
            return 0;
    }
    if (!feature_exec("BEGIN IMMEDIATE"))
        return 0;
    const char *tables[] = {
        "board_deletions",  "ui_preferences",     "display_languages", "terminal_charsets",
        "menu_preferences", "guest_boards",       "news_scoped",       "news",
        "delegated",        "group_moves",        "applications",      "link_articles",
        "mmm_board_labels", "mmm_scanlist",       "mmm_scan_rules",    "big_model_scanlist",
        "wwiv_scanlist",    "erika_scanlist",     "mmm_signatures",    "conference_rooms",
        "conference_lines", "conference_read",    "topic_lines",       "topic_read",
        "wani_board_views", "wani_subscriptions", "net_cock_mode",     "net_cock_subscriptions"};
    int ok = 1;
    for (unsigned i = 0; legacy && ok && i < sizeof(tables) / sizeof(*tables); i++) {
        sqlite3_stmt *q =
            feature_stmt("SELECT 1 FROM legacy.sqlite_master WHERE type='table' AND name=?");
        if (!q) {
            ok = 0;
            break;
        }
        sqlite3_bind_text(q, 1, tables[i], -1, SQLITE_STATIC);
        int present = sqlite3_step(q) == SQLITE_ROW;
        sqlite3_finalize(q);
        if (present) {
            char command[256];
            snprintf(command, sizeof(command), "INSERT OR IGNORE INTO %s SELECT * FROM legacy.%s",
                     tables[i], tables[i]);
            ok = feature_exec(command);
        }
    }
    if (ok)
        ok = feature_exec("INSERT INTO storage_imports VALUES('features');COMMIT");
    else
        feature_exec("ROLLBACK");
    if (legacy && !feature_exec("DETACH DATABASE legacy"))
        ok = 0;
    return ok;
}
static int features_open(const char *base) {
    char path[4096];
    if (snprintf(path, sizeof(path), "%s.features.sqlite", base) >= (int)sizeof(path))
        return 0;
#ifndef _WIN32
    struct stat st;
    if (!lstat(path, &st) && !S_ISREG(st.st_mode))
        return 0;
#endif
    if (sqlite3_open_v2(storage_database() ? storage_database() : path, &features_db,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) != SQLITE_OK)
        return 0;
#ifndef _WIN32
    if (!storage_database() && chmod(path, 0600))
        return 0;
#endif
    sqlite3_busy_timeout(features_db, 5000);
    return feature_exec(storage_database() ? "PRAGMA journal_mode=WAL"
                                           : "PRAGMA journal_mode=DELETE") &&
           feature_exec(
               "PRAGMA synchronous=FULL;CREATE TABLE IF NOT EXISTS board_deletions(board INTEGER PRIMARY KEY,actor INTEGER,depth INTEGER,done INTEGER);CREATE TABLE IF NOT EXISTS menu_preferences(id INTEGER PRIMARY KEY,value INTEGER);CREATE TABLE IF NOT EXISTS guest_boards(id INTEGER PRIMARY KEY,value INTEGER);CREATE TABLE IF NOT EXISTS news_scoped(user INTEGER,kind INTEGER,scope TEXT,stamp INTEGER NOT NULL,PRIMARY KEY(user,kind,scope));CREATE TABLE IF NOT EXISTS news(user INTEGER,kind INTEGER,stamp INTEGER NOT NULL,PRIMARY KEY(user,kind));CREATE TABLE IF NOT EXISTS delegated(board INTEGER,gid INTEGER,PRIMARY KEY(board,gid));CREATE TABLE IF NOT EXISTS group_moves(board INTEGER PRIMARY KEY,actor INTEGER,source INTEGER,destination INTEGER,done INTEGER);CREATE TABLE IF NOT EXISTS applications(user INTEGER,field TEXT,value TEXT,PRIMARY KEY(user,field));") &&
           feature_exec(UI_PREFERENCE_SCHEMA) && feature_exec(MEMBER_LOCALE_SCHEMA) &&
           feature_exec(MEMBER_THEME_SCHEMA) && feature_exec(MEMBER_CHARSET_SCHEMA) &&
           feature_exec(MMM_NOTES_SCHEMA) && feature_exec(WANI_SETTINGS_SCHEMA) &&
           feature_exec(NET_COCK_SCHEMA) && feature_exec(LINK_ARTICLES_SCHEMA) &&
           conference_schema(features_db) && features_import(base) &&
           catalog_group_repository_recover() && board_topology_repository_recover();
}
int application_repository_load(uint32_t user, ApplicationNotes *out) {
    if (!out)
        return 0;
    memset(out, 0, sizeof(*out));
    if (!features_db || features_broken || !user || user > MEMBER_MAX)
        return 0;
    sqlite3_stmt *s =
        feature_stmt("SELECT field,value FROM applications WHERE user=? ORDER BY field");
    if (!s)
        return 0;
    int ok = sqlite3_bind_int(s, 1, (int)user) == SQLITE_OK, rc = SQLITE_DONE;
    while (ok && (rc = sqlite3_step(s)) == SQLITE_ROW) {
        if (sqlite3_column_type(s, 0) != SQLITE_TEXT || sqlite3_column_type(s, 1) != SQLITE_TEXT) {
            ok = 0;
            break;
        }
        const char *key = (const char *)sqlite3_column_text(s, 0),
                   *value = (const char *)sqlite3_column_text(s, 1);
        int keys = sqlite3_column_bytes(s, 0), bytes = sqlite3_column_bytes(s, 1), field = -1;
        if (key && keys == 7 && !memcmp(key, "FROMBBS", 7))
            field = APPLICATION_FROM_BBS;
        if (key && keys == 9 && !memcmp(key, "SYSOPNOTE", 9))
            field = APPLICATION_SYSOP_NOTE;
        if (field < 0 || !value || bytes < 0 || bytes > 320 || strlen(value) != (size_t)bytes ||
            out->present[field]) {
            ok = 0;
            break;
        }
        memcpy(out->values[field], value, (size_t)bytes + 1);
        out->present[field] = 1;
    }
    ok = ok && rc == SQLITE_DONE;
    sqlite3_finalize(s);
    if (!ok)
        memset(out, 0, sizeof(*out));
    return ok;
}
int application_repository_save(uint32_t user, ApplicationNoteField field, const char *value) {
    if (!features_db || features_broken || !user || user > MEMBER_MAX ||
        field < APPLICATION_FROM_BBS || field > APPLICATION_SYSOP_NOTE || !value ||
        strlen(value) > 320)
        return 0;
    const char *key = field == APPLICATION_FROM_BBS ? "FROMBBS" : "SYSOPNOTE";
    sqlite3_stmt *s = feature_stmt(
        "INSERT INTO applications VALUES(?,?,?) ON CONFLICT(user,field) DO UPDATE SET value=excluded.value");
    if (!s)
        return 0;
    int ok = sqlite3_bind_int(s, 1, (int)user) == SQLITE_OK &&
             sqlite3_bind_text(s, 2, key, -1, SQLITE_STATIC) == SQLITE_OK &&
             sqlite3_bind_text(s, 3, value, -1, SQLITE_STATIC) == SQLITE_OK &&
             sqlite3_step(s) == SQLITE_DONE;
    sqlite3_finalize(s);
    return ok;
}
static unsigned feature_setting(const char *table, uint32_t id) {
    char sql[128];
    snprintf(sql, sizeof(sql), "SELECT value FROM %s WHERE id=?", table);
    sqlite3_stmt *s = feature_stmt(sql);
    if (!s) {
        feature_fail();
        return 0;
    }
    sqlite3_bind_int(s, 1, (int)id);
    int rc = sqlite3_step(s);
    unsigned n = rc == SQLITE_ROW ? (unsigned)sqlite3_column_int(s, 0)
                                  : (!strcmp(table, "menu_preferences") ? 1u : 0u);
    if (rc != SQLITE_ROW && rc != SQLITE_DONE)
        feature_fail();
    sqlite3_finalize(s);
    return n;
}
static int feature_setting_save(const char *table, uint32_t id, unsigned value) {
    char sql[160];
    snprintf(sql, sizeof(sql),
             "INSERT INTO %s VALUES(?,?) ON CONFLICT(id) DO UPDATE SET value=excluded.value",
             table);
    sqlite3_stmt *s = feature_stmt(sql);
    if (!s)
        return 0;
    sqlite3_bind_int(s, 1, (int)id);
    sqlite3_bind_int(s, 2, (int)value);
    int ok = sqlite3_step(s) == SQLITE_DONE;
    sqlite3_finalize(s);
    return ok;
}
int article_repository_guest_save(uint32_t board, unsigned enabled) {
    return features_db && !features_broken && feature_setting_save("guest_boards", board, enabled);
}
