#define _POSIX_C_SOURCE 200809L
#include "board_management.h"
#include "board_request.h"
#include "board_policy.h"
#include "board_topology_core.h"
#include "catalog.h"
#include "catalog_group_core.h"
#include "vault_worker.h"
#include "catalog_policy_core.h"
#include "moderation.h"
#include <stdio.h>
#include <string.h>

static void board_policy_result(CatalogOutcome result, BoardResult *r) {
    const char *error = "ERR board policy storage\r\n";
    switch (result) {
    case CATALOG_CORE_OK:
        return;
    case CATALOG_CORE_LOGIN_REQUIRED:
    case CATALOG_CORE_DENIED:
        error = "ERR admin required\r\n";
        break;
    case CATALOG_CORE_REVOKED:
        r->revoked = 1;
        error = "ERR session revoked\r\n";
        break;
    case CATALOG_CORE_INVALID:
    case CATALOG_CORE_CURSOR:
        error = "ERR command\r\n";
        break;
    case CATALOG_CORE_NOT_EMPTY:
        error = "ERR board not empty\r\n";
        break;
    case CATALOG_CORE_INFO_LIMIT:
        error = "ERR board info limit\r\n";
        break;
    case CATALOG_CORE_MEMBER_STORAGE:
        error = "ERR member storage unavailable\r\n";
        break;
    case CATALOG_CORE_MODERATION_STORAGE:
        error = "ERR moderation storage unavailable\r\n";
        break;
    case CATALOG_CORE_STORAGE:
        error = "ERR catalog storage\r\n";
        break;
    case CATALOG_CORE_POLICY_STORAGE:
    case CATALOG_CORE_BUFFER:
        break;
    }
    board_fail(r, error);
}

static void access_page(const CatalogActor *actor, uint32_t b, uint32_t cursor, BoardResult *r) {
    BoardAccessPage page;
    CatalogOutcome result = catalog_access_page(actor, b, cursor, &page);
    if (result != CATALOG_CORE_OK) {
        board_policy_result(result, r);
        return;
    }
    OPERATION_PAGE(r, BOARD_ACCESS, board_access, page);
    size_t used = (size_t)snprintf(r->text, sizeof(r->text), "BOARDACCESS %u\r\n", b);
    for (unsigned i = 0; i < page.count; i++) {
        const BoardAccessRecord *row = &page.rows[i];
        used += (size_t)snprintf(r->text + used, sizeof(r->text) - used,
                                 "ACCESSROW %u %u %u %c %llu\r\n", row->sequence, row->article,
                                 row->user, row->kind, (unsigned long long)row->time);
    }
    board_end_listing(r, used, page.next);
}

static void report_policy_settings(const CatalogActor *actor, uint32_t b, BoardResult *r) {
    BoardPolicySettings settings;
    CatalogOutcome result = catalog_policy_get(actor, b, &settings);
    if (result != CATALOG_CORE_OK) {
        board_policy_result(result, r);
        return;
    }
    if (r->structured) {
        r->page.kind = OPERATION_PAGE_BOARD_OPTIONS;
        r->page.data.board_options.board = b;
        r->page.data.board_options.settings = settings;
    }
    snprintf(r->text, sizeof(r->text),
             "BOARDOPTIONS %u %s ORDER %u ARTICLES %u BYTES %llu LOG %u PASSWORD %s\r\n", b,
             settings.menu ? "MENU" : "BOARD", settings.order, settings.max_articles,
             (unsigned long long)settings.max_bytes, settings.log_keep,
             settings.password_set ? "ON" : "OFF");
}

static void finish_policy_save(CatalogOutcome result, const char *confirmation, BoardResult *r) {
    if (result != CATALOG_CORE_OK) {
        board_policy_result(result, r);
        return;
    }
    r->board_refresh = 1;
    snprintf(r->text, sizeof(r->text), "%s", confirmation);
}

static void prepare_password(const CatalogActor *actor, uint32_t board, BoardResult *r) {
    CatalogOutcome result = catalog_password_prepare(actor, board);
    if (result != CATALOG_CORE_OK) {
        board_policy_result(result, r);
        return;
    }
    r->service_action = '3';
    r->service_number = board;
    r->board_grant = board;
    strcpy(r->text, "NEW PASSWORD\r\n");
}

static void edit_information(const CatalogActor *actor, uint32_t board, BoardResult *r) {
    CatalogOutcome result =
        catalog_information_get(actor, board, r->draft_body, sizeof(r->draft_body));
    if (result != CATALOG_CORE_OK) {
        board_policy_result(result, r);
        return;
    }
    r->service_action = '4';
    r->service_number = board;
    strcpy(r->text, "BOARD INFO EDIT\r\n");
}

static void save_information(const CatalogActor *actor, uint32_t board, const char *body,
                             BoardResult *r) {
    int attempted = 0;
    CatalogOutcome result = catalog_information_set(actor, board, body, &attempted);
    /* After an attempted write, zero keeps the draft open for correction. */
    if (attempted) {
        r->service_action = '5';
        r->service_number = result == CATALOG_CORE_OK ? board : 0;
    }
    if (result != CATALOG_CORE_OK) {
        board_policy_result(result, r);
        return;
    }
    strcpy(r->text, "BOARD INFO SAVED\r\n");
}

static void board_topology_result(BoardTopologyOutcome result, BoardResult *r) {
    const char *error = "ERR command\r\n";
    switch (result) {
    case TOPOLOGY_OK:
        return;
    case TOPOLOGY_DENIED:
        error = "ERR admin required\r\n";
        break;
    case TOPOLOGY_REVOKED:
        r->revoked = 1;
        error = "ERR session revoked\r\n";
        break;
    case TOPOLOGY_MEMBER_STORAGE:
        error = "ERR member storage unavailable\r\n";
        break;
    case TOPOLOGY_MODERATION_STORAGE:
        error = "ERR moderation storage unavailable\r\n";
        break;
    case TOPOLOGY_POLICY_STORAGE:
        error = "ERR board policy storage\r\n";
        break;
    case TOPOLOGY_CATALOG_STORAGE:
        error = "ERR catalog storage\r\n";
        break;
    case TOPOLOGY_EXTRAS_STORAGE:
        error = "ERR extras storage\r\n";
        break;
    case TOPOLOGY_SETTINGS_STORAGE:
        error = "ERR settings storage\r\n";
        break;
    case TOPOLOGY_NOT_EMPTY:
        error = "ERR board not empty\r\n";
        break;
    case TOPOLOGY_MOVE_TARGET:
        error = "ERR move target\r\n";
        break;
    case TOPOLOGY_FULL:
        error = "ERR board full\r\n";
        break;
    case TOPOLOGY_INVALID:
        break;
    }
    board_fail(r, error);
}

static void delete_board(const CatalogActor *actor, uint32_t board, int cascade, BoardResult *r) {
    BoardTopologyOutcome result = board_topology_delete(actor, board, cascade);
    if (result != TOPOLOGY_OK) {
        board_topology_result(result, r);
        return;
    }
    r->board_refresh = 1;
    r->board = 1;
    strcpy(r->text, cascade ? "BOARD TREE DELETED\r\n" : "BOARD DELETED\r\n");
}

static void move_thread(const CatalogActor *actor, uint32_t board, const BoardRequest *q,
                        BoardResult *r) {
    BoardTopologyOutcome result =
        board_topology_move(actor, board, q->cursor, q->audit_article, q->action == 'B');
    if (result != TOPOLOGY_OK) {
        board_topology_result(result, r);
        return;
    }
    r->board_refresh = 1;
    snprintf(r->text, sizeof(r->text), "THREAD MOVED %u %u\r\n", q->cursor, q->audit_article);
}

static void unlock_board(const BoardRequest *q, uint32_t b, BoardResult *r) {
    if (!catalog_visible(b, q->user) || policy_locked(b, q->user) != (int)q->cursor) {
        board_fail(r, "ERR board unavailable\r\n");
        return;
    }
    uint32_t revision = policy_unlock(q->cursor, q->password);
    if (!revision) {
        board_fail(r, "ERR authentication\r\n");
        return;
    }
    r->board_grant = q->cursor;
    r->board_revision = revision;
    r->service_action = '2';
    r->service_number = b;
}

static void import_article(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = {q->user, q->user_epoch, q->board_grants};
    ArticleOutcome result =
        article_import_buffer(&actor, q->board, q->number, r->draft_body, sizeof(r->draft_body));
    if (result == ARTICLE_OK) {
        strcpy(r->text, "ARTICLE IMPORTED TO BUFFER\r\n");
    } else if (result == ARTICLE_NOT_FOUND) {
        board_fail(r, "ERR no article\r\n");
    } else if (result == ARTICLE_LOGIN_REQUIRED) {
        board_fail(r, "ERR login required\r\n");
    } else if (result == ARTICLE_REVOKED) {
        r->revoked = 1;
        board_fail(r, "ERR session revoked\r\n");
    } else {
        board_fail(r, "ERR article storage\r\n");
    }
}

void board_management_execute(const BoardRequest *q, BoardResult *r) {
    CatalogActor actor = {q->user, q->user_epoch};
    uint32_t board = q->number ? q->number : q->board;
    switch (q->action) {
    case 'U':
        unlock_board(q, board, r);
        break;
    case 'G':
        /* Here number identifies the article on the current board. */
        import_article(q, r);
        break;
    case 'A':
        access_page(&actor, board, q->cursor, r);
        break;
    case 'O':
        if (*q->body) {
            finish_policy_save(catalog_policy_set(&actor, board, q->body),
                               "BOARD OPTIONS SAVED\r\n", r);
        } else {
            report_policy_settings(&actor, board, r);
        }
        break;
    case 'P':
        prepare_password(&actor, board, r);
        break;
    case 'S':
    case 'C':
        finish_policy_save(
            catalog_password_set(&actor, board, q->action == 'C' ? "" : q->new_password),
            "BOARD PASSWORD SAVED\r\n", r);
        break;
    case 'I':
        edit_information(&actor, board, r);
        break;
    case 'W':
        save_information(&actor, board, q->body, r);
        break;
    case 'D':
        delete_board(&actor, board, 0, r);
        break;
    case 'M':
    case 'B':
        move_thread(&actor, board, q, r);
        break;
    default:
        if (!catalog_manage(board, q->user) || !moderation_admin(q->user)) {
            board_fail(r, "ERR admin required\r\n");
        } else {
            board_fail(r, "ERR command\r\n");
        }
        break;
    }
}

static void catalog_group_result(CatalogGroupOutcome result, BoardResult *r) {
    const char *error = "ERR command\r\n";
    switch (result) {
    case GROUP_CORE_OK:
        return;
    case GROUP_CORE_ADMIN_REQUIRED:
        error = "ERR admin required\r\n";
        break;
    case GROUP_CORE_REVOKED:
        r->revoked = 1;
        error = "ERR session revoked\r\n";
        break;
    case GROUP_CORE_MEMBER_STORAGE:
        error = "ERR member storage unavailable\r\n";
        break;
    case GROUP_CORE_MODERATION_STORAGE:
        error = "ERR moderation storage unavailable\r\n";
        break;
    case GROUP_CORE_POLICY_STORAGE:
        error = "ERR board policy storage\r\n";
        break;
    case GROUP_CORE_CATALOG_STORAGE:
        error = "ERR catalog storage\r\n";
        break;
    case GROUP_CORE_SETTINGS_STORAGE:
        error = "ERR settings storage\r\n";
        break;
    case GROUP_CORE_INVALID:
        break;
    }
    board_fail(r, error);
}

static void delegate_group(const CatalogActor *actor, const BoardRequest *q, BoardResult *r) {
    CatalogGroupOutcome result = catalog_group_delegate(actor, q->number, q->cursor);
    if (result != GROUP_CORE_OK) {
        catalog_group_result(result, r);
        return;
    }
    r->setting_display = (SettingDisplayResult){SETTING_DISPLAY_SIGOP_GROUP, q->number, q->cursor};
    strcpy(r->text, "SIGOP GROUP SAVED\r\n");
}

static void move_group(const CatalogActor *actor, const BoardRequest *q, BoardResult *r) {
    CatalogGroupChange change;
    CatalogGroupOutcome result =
        catalog_group_move(actor, q->number, q->cursor, q->audit_actor, &change);
    if (result != GROUP_CORE_OK) {
        catalog_group_result(result, r);
        return;
    }
    for (uint32_t u = 1; u <= change.through; u++) {
        vault_worker_account(u, moderation_epoch(u));
    }
    r->all_accounts_changed = 1;
    r->board_refresh = 1;
    r->password_changed = 1;
    r->account_epoch = change.actor_epoch;
    r->setting_display =
        (SettingDisplayResult){SETTING_DISPLAY_BOARD_GROUP, q->number, q->audit_actor};
    strcpy(r->text, "BOARD GROUP MOVED\r\n");
}

static void article_management_result(ArticleOutcome result, BoardResult *r) {
    switch (result) {
    case ARTICLE_REVOKED:
    case ARTICLE_LOGIN_REQUIRED:
    case ARTICLE_ADMIN_REQUIRED:
    case ARTICLE_MEMBER_STORAGE:
    case ARTICLE_MODERATION_STORAGE:
    case ARTICLE_POLICY_STORAGE:
    case ARTICLE_EXTRAS_STORAGE:
    case ARTICLE_SETTINGS_STORAGE:
        board_post_result(result, r);
        break;
    case ARTICLE_MANAGEMENT_INVALID:
        board_fail(r, "ERR command\r\n");
        break;
    default:
        board_fail(r, "ERR article storage\r\n");
        break;
    }
}

void board_management_change(const BoardRequest *q, BoardResult *r) {
    CatalogActor actor = {q->user, q->user_epoch};
    ArticleActor article_actor = {q->user, q->user_epoch, q->board_grants};
    ArticleOutcome result;
    switch (q->action) {
    case 'D':
        delete_board(&actor, q->number, 1, r);
        break;
    case 'G':
        delegate_group(&actor, q, r);
        break;
    case 'g':
        move_group(&actor, q, r);
        break;
    case 'p':
        result = article_guest_set(&article_actor, q->number, q->cursor);
        if (result != ARTICLE_OK) {
            article_management_result(result, r);
            return;
        }
        r->board_refresh = 1;
        strcpy(r->text, "BOARD GUEST SAVED\r\n");
        break;
    case 'o':
        result = article_author_set(&article_actor, q->number, q->cursor);
        if (result != ARTICLE_OK) {
            article_management_result(result, r);
            return;
        }
        snprintf(r->text, sizeof(r->text), "AUTHOR CHANGED %u %u\r\n", q->number, q->cursor);
        break;
    default:
        board_fail(r, "ERR command\r\n");
        break;
    }
}
