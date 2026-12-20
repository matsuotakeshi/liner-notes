/* Ordered board lists share the same row format. MMM also saves rules. */
#include "board_feature_store.h"
#include <string.h>
#include "mmm_notes_repository.h"
#include "catalog.h"

int mmm_signature_load(uint32_t user, MmmSignature *out) {
    memset(out, 0, sizeof(*out));
    sqlite3_stmt *s = feature_ready_stmt("SELECT body,automatic FROM mmm_signatures WHERE user=?");
    if (!s) {
        return 0;
    }
    int rc = sqlite3_bind_int64(s, 1, user) == SQLITE_OK ? sqlite3_step(s) : SQLITE_ERROR;
    int ok = rc == SQLITE_DONE;
    if (rc == SQLITE_ROW) {
        const char *body = (const char *)sqlite3_column_text(s, 0);
        int bytes = sqlite3_column_bytes(s, 0);
        int mode = sqlite3_column_int(s, 1);
        ok = body && bytes >= 0 && bytes <= MMM_SIGNATURE_MAX && strlen(body) == (size_t)bytes &&
             (mode == 0 || (mode == 1 && bytes));
        if (ok) {
            memcpy(out->body, body, (size_t)bytes + 1);
            out->automatic = mode;
        }
    }
    if (sqlite3_finalize(s) != SQLITE_OK) {
        ok = 0;
    }
    if (!ok) {
        memset(out, 0, sizeof(*out));
    }
    return ok;
}

int mmm_signature_store(uint32_t user, const MmmSignature *signature) {
    sqlite3_stmt *s = feature_ready_stmt(
        *signature->body
            ? "INSERT INTO mmm_signatures(user,body,automatic) VALUES(?,?,?) ON CONFLICT(user) DO UPDATE SET body=excluded.body,automatic=excluded.automatic"
            : "DELETE FROM mmm_signatures WHERE user=?");
    if (!s) {
        return 0;
    }
    int ok = sqlite3_bind_int64(s, 1, user) == SQLITE_OK;
    if (ok && *signature->body) {
        ok = sqlite3_bind_text(s, 2, signature->body, -1, SQLITE_STATIC) == SQLITE_OK &&
             sqlite3_bind_int(s, 3, signature->automatic) == SQLITE_OK;
    }
    if (ok) {
        ok = sqlite3_step(s) == SQLITE_DONE;
    }
    return sqlite3_finalize(s) == SQLITE_OK && ok;
}

int mmm_notes_label_get(uint32_t board, char out[MMM_LABEL_MAX + 1]) {
    *out = 0;
    sqlite3_stmt *s = feature_ready_stmt("SELECT label FROM mmm_board_labels WHERE board=?");
    if (!s) {
        return 0;
    }
    int rc = sqlite3_bind_int64(s, 1, board) == SQLITE_OK ? sqlite3_step(s) : SQLITE_ERROR;
    int ok = rc == SQLITE_DONE;
    if (rc == SQLITE_ROW && sqlite3_column_type(s, 0) == SQLITE_TEXT) {
        const char *label = (const char *)sqlite3_column_text(s, 0);
        int bytes = sqlite3_column_bytes(s, 0);
        ok = label && bytes > 0 && bytes <= MMM_LABEL_MAX && strlen(label) == (size_t)bytes;
        if (ok) {
            memcpy(out, label, (size_t)bytes + 1);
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

int mmm_notes_label_lookup(const char *label, uint32_t *board) {
    *board = 0;
    sqlite3_stmt *s = feature_ready_stmt("SELECT board FROM mmm_board_labels WHERE label=?");
    if (!s) {
        return 0;
    }
    int rc = sqlite3_bind_text(s, 1, label, -1, SQLITE_STATIC) == SQLITE_OK ? sqlite3_step(s)
                                                                            : SQLITE_ERROR;
    int ok = rc == SQLITE_DONE;
    if (rc == SQLITE_ROW && sqlite3_column_type(s, 0) == SQLITE_INTEGER) {
        sqlite3_int64 id = sqlite3_column_int64(s, 0);
        ok = id > 0 && id <= CATALOG_MAX;
        if (ok) {
            *board = (uint32_t)id;
        }
    }
    if (sqlite3_finalize(s) != SQLITE_OK) {
        ok = 0;
    }
    if (!ok) {
        *board = 0;
    }
    return ok;
}

int mmm_notes_label_save(uint32_t board, const char *label) {
    sqlite3_stmt *s = feature_ready_stmt(
        *label
            ? "INSERT INTO mmm_board_labels(board,label) VALUES(?,?) ON CONFLICT(board) DO UPDATE SET label=excluded.label"
            : "DELETE FROM mmm_board_labels WHERE board=?");
    if (!s) {
        return 0;
    }
    int ok = sqlite3_bind_int64(s, 1, board) == SQLITE_OK;
    if (ok && *label) {
        ok = sqlite3_bind_text(s, 2, label, -1, SQLITE_STATIC) == SQLITE_OK;
    }
    int rc = ok ? sqlite3_step(s) : SQLITE_ERROR;
    int duplicate = (rc & 0xff) == SQLITE_CONSTRAINT &&
                    sqlite3_extended_errcode(sqlite3_db_handle(s)) == SQLITE_CONSTRAINT_UNIQUE;
    int finalized = sqlite3_finalize(s);
    return rc == SQLITE_DONE && finalized == SQLITE_OK ? 1 : duplicate ? -1 : 0;
}

static int scanlist_load(uint32_t user, uint32_t out[MMM_SCAN_MAX], unsigned *count,
                         const char *sql) {
    *count = 0;
    sqlite3_stmt *s = feature_ready_stmt(sql);
    if (!s) {
        return 0;
    }
    unsigned used = 0;
    int ok = sqlite3_bind_int64(s, 1, user) == SQLITE_OK;
    int rc = SQLITE_ERROR;
    while (ok && (rc = sqlite3_step(s)) == SQLITE_ROW) {
        sqlite3_int64 pos = sqlite3_column_int64(s, 0);
        sqlite3_int64 board = sqlite3_column_int64(s, 1);
        ok = used < MMM_SCAN_MAX && pos == used + 1 && board > 0 && board <= CATALOG_MAX &&
             sqlite3_column_type(s, 0) == SQLITE_INTEGER &&
             sqlite3_column_type(s, 1) == SQLITE_INTEGER;
        if (ok) {
            out[used++] = (uint32_t)board;
        }
    }
    if (sqlite3_finalize(s) != SQLITE_OK) {
        ok = 0;
    }
    if (ok && rc == SQLITE_DONE) {
        *count = used;
        return 1;
    }
    memset(out, 0, MMM_SCAN_MAX * sizeof(*out));
    return 0;
}

int mmm_notes_scanlist_load(uint32_t user, uint32_t out[MMM_SCAN_MAX], unsigned *count) {
    return scanlist_load(user, out, count,
                         "SELECT position,board FROM mmm_scanlist WHERE user=? ORDER BY position");
}
#define FLAT_SCAN_SQL(table)                                                                       \
    {"SELECT position,board FROM " table " WHERE user=? ORDER BY position",                        \
     "DELETE FROM " table " WHERE user=?",                                                         \
     "INSERT INTO " table "(user,position,board) VALUES(?,?,?)"}
static const struct {
    const char *select;
    const char *remove;
    const char *insert;
} flat_scan_sql[] = {[FLAT_SCAN_BIG_MODEL] = FLAT_SCAN_SQL("big_model_scanlist"),
                     [FLAT_SCAN_WWIV] = FLAT_SCAN_SQL("wwiv_scanlist"),
                     [FLAT_SCAN_ERIKA] = FLAT_SCAN_SQL("erika_scanlist")};
#undef FLAT_SCAN_SQL

int flat_scanlist_load(FlatScanProfile profile, uint32_t user, uint32_t out[MMM_SCAN_MAX],
                       unsigned *count) {
    if ((unsigned)profile >= sizeof(flat_scan_sql) / sizeof(flat_scan_sql[0])) {
        return 0;
    }
    return scanlist_load(user, out, count, flat_scan_sql[profile].select);
}

/** Called inside the profile's savepoint. Preserve the one-based order. */
static int replace_boards(uint32_t user, const uint32_t *boards, unsigned count,
                          const char *remove_sql, const char *insert_sql) {
    sqlite3_stmt *s = feature_ready_stmt(remove_sql);
    int ok = s && sqlite3_bind_int64(s, 1, user) == SQLITE_OK && sqlite3_step(s) == SQLITE_DONE;
    if (sqlite3_finalize(s) != SQLITE_OK) {
        ok = 0;
    }
    if (ok && count) {
        s = feature_ready_stmt(insert_sql);
        ok = s != NULL;
        for (unsigned i = 0; ok && i < count; i++) {
            ok = sqlite3_bind_int64(s, 1, user) == SQLITE_OK &&
                 sqlite3_bind_int(s, 2, (int)i + 1) == SQLITE_OK &&
                 sqlite3_bind_int64(s, 3, boards[i]) == SQLITE_OK &&
                 sqlite3_step(s) == SQLITE_DONE && sqlite3_reset(s) == SQLITE_OK;
        }
        if (sqlite3_finalize(s) != SQLITE_OK) {
            ok = 0;
        }
    }
    return ok;
}

int flat_scanlist_replace(FlatScanProfile profile, uint32_t user, const uint32_t *boards,
                          unsigned count) {
    if ((unsigned)profile >= sizeof(flat_scan_sql) / sizeof(flat_scan_sql[0]) || !user ||
        count > MMM_SCAN_MAX || (!boards && count) || !feature_ready() ||
        !feature_exec("SAVEPOINT flat_scanlist_replace")) {
        return 0;
    }
    int ok = replace_boards(user, boards, count, flat_scan_sql[profile].remove,
                            flat_scan_sql[profile].insert);
    if (ok && feature_exec("RELEASE flat_scanlist_replace")) {
        return 1;
    }
    feature_exec("ROLLBACK TO flat_scanlist_replace;RELEASE flat_scanlist_replace");
    return 0;
}

int mmm_notes_scan_rules_load(uint32_t user, MmmScanTargets *rules) {
    memset(rules, 0, sizeof(*rules));
    sqlite3_stmt *s = feature_ready_stmt(
        "SELECT position,board,pattern,excluded,mode FROM mmm_scan_rules WHERE user=? ORDER BY position");
    if (!s) {
        return 0;
    }
    int ok = sqlite3_bind_int64(s, 1, user) == SQLITE_OK;
    int rc = SQLITE_ERROR;
    while (ok && (rc = sqlite3_step(s)) == SQLITE_ROW) {
        sqlite3_int64 position = sqlite3_column_int64(s, 0);
        sqlite3_int64 board = sqlite3_column_int64(s, 1);
        const char *label = (const char *)sqlite3_column_text(s, 2);
        int bytes = sqlite3_column_bytes(s, 2);
        int exclude = sqlite3_column_int(s, 3);
        int mode = sqlite3_column_int(s, 4);
        ok = rules->count < MMM_SCAN_MAX && position == rules->count + 1 && board >= 0 &&
             board <= CATALOG_MAX && label && bytes >= 0 && bytes <= MMM_LABEL_MAX &&
             strlen(label) == (size_t)bytes && ((board && !bytes) || (!board && bytes)) &&
             (exclude == 0 || exclude == 1) && mode >= 0 && mode <= 2 &&
             (!exclude || mode == MMM_SCAN_NEW);
        if (ok) {
            MmmBoardTarget *row = &rules->targets[rules->count++];
            row->board = (uint32_t)board;
            row->exclude = exclude;
            row->mode = (MmmScanMode)mode;
            memcpy(row->label, label, (size_t)bytes + 1);
        }
    }
    if (sqlite3_finalize(s) != SQLITE_OK) {
        ok = 0;
    }
    if (!ok || rc != SQLITE_DONE) {
        rules->count = 0;
        return 0;
    }
    return 1;
}

static int replace_rules(uint32_t user, const MmmScanTargets *rules) {
    sqlite3_stmt *s = feature_ready_stmt("DELETE FROM mmm_scan_rules WHERE user=?");
    int ok = s && sqlite3_bind_int64(s, 1, user) == SQLITE_OK && sqlite3_step(s) == SQLITE_DONE;
    if (sqlite3_finalize(s) != SQLITE_OK) {
        return 0;
    }
    if (ok && rules && rules->count) {
        s = feature_ready_stmt(
            "INSERT INTO mmm_scan_rules(user,position,board,pattern,excluded,mode) VALUES(?,?,?,?,?,?)");
        ok = s != NULL;
        for (unsigned i = 0; ok && i < rules->count; i++) {
            const MmmBoardTarget *row = &rules->targets[i];
            ok = sqlite3_bind_int64(s, 1, user) == SQLITE_OK &&
                 sqlite3_bind_int(s, 2, (int)i + 1) == SQLITE_OK &&
                 sqlite3_bind_int64(s, 3, row->board) == SQLITE_OK &&
                 sqlite3_bind_text(s, 4, row->label, -1, SQLITE_STATIC) == SQLITE_OK &&
                 sqlite3_bind_int(s, 5, row->exclude) == SQLITE_OK &&
                 sqlite3_bind_int(s, 6, row->mode) == SQLITE_OK && sqlite3_step(s) == SQLITE_DONE &&
                 sqlite3_reset(s) == SQLITE_OK;
        }
        if (sqlite3_finalize(s) != SQLITE_OK) {
            ok = 0;
        }
    }
    return ok;
}

int mmm_notes_scanlist_replace(uint32_t user, const uint32_t *boards, unsigned count,
                               const MmmScanTargets *rules) {
    if (count > MMM_SCAN_MAX || (!boards && count) || !feature_ready() ||
        !feature_exec("SAVEPOINT mmm_scanlist_replace")) {
        return 0;
    }
    int ok = replace_boards(user, boards, count, "DELETE FROM mmm_scanlist WHERE user=?",
                            "INSERT INTO mmm_scanlist(user,position,board) VALUES(?,?,?)") &&
             replace_rules(user, rules);
    if (ok && feature_exec("RELEASE mmm_scanlist_replace")) {
        return 1;
    }
    feature_exec("ROLLBACK TO mmm_scanlist_replace;RELEASE mmm_scanlist_replace");
    return 0;
}
