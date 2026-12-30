/* VS uses the member settings database and the private MEMBER_CHECK_VS kind. */
#define _POSIX_C_SOURCE 200809L
#include "board_traversal.h"
#include "board_request.h"
#include "board_feature_store.h"
#include "member_settings_repository.h"
#include "catalog.h"
#include "vs_core.h"
#include <stdio.h>

/* Stored scopes are shared by both directions. Only the timestamp and
 * presence marker match the reset in reset_positions. */
enum { VS_KEY_BYTES = 24 };
static const char stamp_format[] = "%u:0";
static const char present_format[] = "position:%u";
static const char mask_format[] = "mask:%u";
static const char mode_key[] = "mode";

static sqlite3_stmt *vs_statement(const char *sql, uint32_t user) {
    sqlite3_stmt *s = feature_key_stmt(sql, user);
    if (s && sqlite3_bind_int(s, 2, MEMBER_CHECK_VS) != SQLITE_OK) {
        sqlite3_finalize(s);
        return NULL;
    }
    return s;
}

static sqlite3_stmt *prepare_vs_write(uint32_t user) {
    const char *sql = "INSERT INTO news_scoped(user,kind,stamp,scope) VALUES(?1,?2,?3,?4)"
                      " ON CONFLICT(user,kind,scope) DO UPDATE SET stamp=excluded.stamp";
    return vs_statement(sql, user);
}

/* Reset retains the member and kind. Copy the key because a subtree write
 * reuses the caller's buffer for each timestamp and presence marker. */
static int write_vs_value(sqlite3_stmt *s, const char *key, uint64_t stamp) {
    return sqlite3_bind_int64(s, 3, (sqlite3_int64)stamp) == SQLITE_OK &&
           sqlite3_bind_text(s, 4, key, -1, SQLITE_TRANSIENT) == SQLITE_OK &&
           sqlite3_step(s) == SQLITE_DONE && sqlite3_reset(s) == SQLITE_OK;
}

static int vs_put(uint32_t user, const char *key, uint64_t stamp) {
    sqlite3_stmt *s = prepare_vs_write(user);
    int ok = s && write_vs_value(s, key, stamp);
    return sqlite3_finalize(s) == SQLITE_OK && ok;
}

/* Root selection takes precedence over the time filter for related reading. */
static void read_page(const BoardRequest *q, BoardResult *r, const ArticleActor *actor) {
    ArticleOutcome result;
    ArticlePage page;
    if (q->scope == 1) {
        result = article_browse_notes(actor, q->board, 0, q->cursor, q->descending, 0, NULL, &page);
    } else if (q->number) {
        result = article_vs_thread(actor, q->board, q->number, q->cursor, q->descending, q->since,
                                   q->until, &page);
    } else if (q->until) {
        result = article_news_filtered(actor, q->board, ARTICLE_HERE, q->cursor, q->since, q->until,
                                       0, &page);
    } else {
        result = article_browse_board(actor, q->board, q->cursor, q->descending, &page);
    }
    if (result == ARTICLE_OK) {
        OPERATION_PAGE(r, ARTICLES, articles, page);
    } else {
        board_post_result(result, r);
    }
}

/* Open only after the first access check. The scan owns the statement. */
static int read_mask(sqlite3_stmt **reader, uint32_t user, uint32_t board, uint64_t *masked) {
    char key[VS_KEY_BYTES];
    snprintf(key, sizeof(key), mask_format, board);
    if (!*reader) {
        *reader = feature_scoped_reader(user, MEMBER_CHECK_VS);
    }
    return feature_read_scope(*reader, key, masked);
}

/* Keep the statement, not a snapshot of board access or of the mask rows.
 * The first eligible board beyond a full page is the continuation cursor. */
static void scan_targets(const BoardRequest *q, BoardResult *r, const ArticleActor *actor) {
    sqlite3_stmt *reader = NULL;
    ArticleOutcome failure = ARTICLE_OK;
    int mask_ok = 1;
    uint32_t next = 0;
    MmmScanList list = {0};
    for (uint32_t b = q->cursor ? q->cursor : 1; b <= CATALOG_MAX; b++) {
        if (!catalog_exists(b) || (q->number && !catalog_under(b, q->number))) {
            continue;
        }
        ArticleBoardEntry entry;
        ArticleOutcome result = board_scan_target(actor, b, &entry);
        if (result == ARTICLE_BOARD_DENIED) {
            continue;
        }
        if (result != ARTICLE_OK) {
            failure = result;
            break;
        }
        uint64_t masked = 0;
        mask_ok = read_mask(&reader, q->user, b, &masked);
        if (!mask_ok) {
            break;
        }
        if (masked && !q->scope) {
            continue;
        }
        if (!board_scan_append(&list, b, &entry)) {
            next = b;
            break;
        }
    }
    int closed = sqlite3_finalize(reader) == SQLITE_OK;
    if (failure != ARTICLE_OK) {
        board_post_result(failure, r);
        return;
    }
    if (!mask_ok || !closed) {
        r->feedback.failed = 1;
        return;
    }
    if (next) {
        r->service_next = next;
    }
    OPERATION_PAGE(r, MMM_SCANLIST, mmm_scanlist, list);
}

/* The presence flag distinguishes a rewind to zero from an inherited timestamp. */
static int read_position(uint32_t user, uint32_t board, uint64_t fallback, uint64_t *out) {
    if (!board) {
        *out = fallback;
        return 1;
    }
    char key[VS_KEY_BYTES];
    uint64_t since = 0;
    uint64_t present = 0;
    sqlite3_stmt *reader = feature_scoped_reader(user, MEMBER_CHECK_VS);
    snprintf(key, sizeof(key), stamp_format, board);
    int ok = feature_read_scope(reader, key, &since);
    if (ok) {
        snprintf(key, sizeof(key), present_format, board);
        ok = feature_read_scope(reader, key, &present);
    }
    if (sqlite3_finalize(reader) != SQLITE_OK || !ok) {
        return 0;
    }
    *out = present ? since : fallback;
    return 1;
}

static int write_position(sqlite3_stmt *s, uint32_t board, uint64_t stamp) {
    char key[VS_KEY_BYTES];
    snprintf(key, sizeof(key), stamp_format, board);
    if (!write_vs_value(s, key, stamp)) {
        return 0;
    }
    snprintf(key, sizeof(key), present_format, board);
    return write_vs_value(s, key, 1);
}

/* Only explicit board positions are reset. Keep the mask and reading mode. */
static int reset_positions(const MemberActor *own, uint64_t stamp) {
    const char *sql = "DELETE FROM news_scoped WHERE user=?1 AND kind=?2"
                      " AND (scope GLOB '*:0' OR scope GLOB 'position:*')";
    sqlite3_stmt *s = vs_statement(sql, own->user);
    int cleared = s && sqlite3_step(s) == SQLITE_DONE;
    return sqlite3_finalize(s) == SQLITE_OK && cleared &&
           member_core_sequencer_set(own, MEMBER_CHECK_VS, stamp) == MEMBER_CORE_OK;
}

/** A VS position can target a menu, unlike the automatic scan list.
 * Check live access both at selection and for every write in the savepoint. */
static ArticleOutcome position_access(const ArticleActor *actor, uint32_t board) {
    ArticleBoardEntry entry;
    ArticleOutcome result = article_enter_board(actor, board, &entry);
    return result == ARTICLE_OK && entry.password_board ? ARTICLE_BOARD_DENIED : result;
}

/* Automatic completion cannot undo a newer commit. An explicit pointer
 * change, including zero, must use the requested time without that floor. */
static int position_stamp(const BoardRequest *q, uint32_t board, uint64_t fallback,
                          uint64_t *stamp) {
    *stamp = q->until;
    if (q->action != VS_COMMIT) {
        return 1;
    }
    uint64_t previous;
    if (!read_position(q->user, board, fallback, &previous)) {
        return 0;
    }
    if (*stamp < previous) {
        *stamp = previous;
    }
    return 1;
}

/* Recheck every target before touching its stamp. A denied board is skipped,
 * but any other failure aborts the enclosing savepoint. */
static int update_board_position(const BoardRequest *q, const ArticleActor *actor, uint32_t board,
                                 uint64_t fallback, sqlite3_stmt **writer) {
    ArticleOutcome access = position_access(actor, board);
    if (access == ARTICLE_BOARD_DENIED) {
        return 1;
    }
    uint64_t stamp;
    if (access != ARTICLE_OK || !position_stamp(q, board, fallback, &stamp)) {
        return 0;
    }
    if (!*writer) {
        *writer = prepare_vs_write(q->user);
    }
    return *writer && write_position(*writer, board, stamp);
}

static int update_positions(const BoardRequest *q, const ArticleActor *actor, uint64_t fallback) {
    int subtree = q->action == VS_POINTER && q->scope;
    uint32_t start = subtree ? 1 : q->number;
    uint32_t last = subtree || q->number > CATALOG_MAX ? CATALOG_MAX : q->number;
    sqlite3_stmt *writer = NULL;
    int ok = 1;
    for (uint32_t board = start; ok && board <= last; board++) {
        if (board != q->number && (!catalog_exists(board) || !catalog_under(board, q->number))) {
            continue;
        }
        ok = update_board_position(q, actor, board, fallback, &writer);
    }
    return sqlite3_finalize(writer) == SQLITE_OK && ok;
}

static int save_positions(const BoardRequest *q, const ArticleActor *actor, const MemberActor *own,
                          const MemberCheckWindow *window) {
    if (q->until > window->until || !feature_exec("SAVEPOINT vs_pointer")) {
        return 0;
    }
    int ok = q->number ? update_positions(q, actor, window->since) : reset_positions(own, q->until);
    if (ok && feature_exec("RELEASE vs_pointer")) {
        return 1;
    }
    feature_exec("ROLLBACK TO vs_pointer; RELEASE vs_pointer");
    return 0;
}

/** The mode is a member preference, not a board number. Publish only a
 * valid stored value or a value whose write has succeeded. */
static void configure_mode(const BoardRequest *q, BoardResult *r) {
    uint64_t mode = 0;
    if (q->action == VS_MODE_SET) {
        mode = q->number;
        if (mode > 1 || !vs_put(q->user, mode_key, mode)) {
            r->feedback.failed = 1;
            return;
        }
    } else if (!member_settings_repository_check_get(q->user, MEMBER_CHECK_VS, mode_key, &mode) ||
               mode > 1) {
        r->feedback.failed = 1;
        return;
    }
    r->service_number = (uint32_t)mode;
}

/* The number on this path identifies a board. Check its current grant
 * before interpreting the operation, even for an invalid mask value. */
static void position_command(const BoardRequest *q, BoardResult *r, const ArticleActor *actor,
                             const MemberActor *own, const MemberCheckWindow *window) {
    uint32_t board = q->number;
    if (board) {
        ArticleOutcome result = position_access(actor, board);
        if (result != ARTICLE_OK) {
            board_post_result(result, r);
            return;
        }
    }
    switch (q->action) {
    case VS_MASK_SET: {
        if (!board || (q->scope != 0 && q->scope != 1)) {
            r->feedback.failed = 1;
            return;
        }
        char key[VS_KEY_BYTES];
        snprintf(key, sizeof(key), mask_format, board);
        if (!vs_put(q->user, key, (uint64_t)q->scope)) {
            r->feedback.failed = 1;
        }
        return;
    }
    case VS_WINDOW:
        if (!read_position(q->user, board, window->since, &r->since)) {
            r->feedback.failed = 1;
            return;
        }
        r->until = window->until;
        return;
    case VS_COMMIT:
    case VS_POINTER:
        if ((q->action == VS_COMMIT && !board) || !save_positions(q, actor, own, window)) {
            r->feedback.failed = 1;
        }
        return;
    default:
        r->feedback.failed = 1;
    }
}

void board_vs_execute(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = {q->user, q->user_epoch, q->board_grants};
    r->service_action = q->action;
    if (q->action == VS_PAGE) {
        read_page(q, r, &actor);
        return;
    }
    MemberActor own = {q->user, q->user_epoch};
    MemberCheckWindow window;
    MemberOutcome valid = member_core_check_begin(&own, MEMBER_CHECK_VS, "", &window);
    if (board_member_failed(valid, r)) {
        return;
    }
    if (q->action == VS_MODE_GET || q->action == VS_MODE_SET) {
        configure_mode(q, r);
        return;
    }
    if (q->action == VS_TARGETS) {
        scan_targets(q, r, &actor);
        return;
    }

    position_command(q, r, &actor, &own, &window);
}
