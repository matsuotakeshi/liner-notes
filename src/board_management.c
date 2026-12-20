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

static void board_policy_execute(const BoardRequest *q, uint32_t b, BoardResult *r) {
    CatalogActor actor = {q->user, q->user_epoch};
    CatalogOutcome result;
    if (q->action == 'A') {
        access_page(&actor, b, q->cursor, r);
        return;
    }
    if (q->action == 'O') {
        if (!*q->body) {
            report_policy_settings(&actor, b, r);
            return;
        }
        result = catalog_policy_set(&actor, b, q->body);
        if (result == CATALOG_CORE_OK) {
            r->board_refresh = 1;
            strcpy(r->text, "BOARD OPTIONS SAVED\r\n");
        } else {
            board_policy_result(result, r);
        }
        return;
    }
    if (q->action == 'P') {
        result = catalog_password_prepare(&actor, b);
        if (result != CATALOG_CORE_OK) {
            board_policy_result(result, r);
            return;
        }
        r->service_action = '3';
        r->service_number = b;
        r->board_grant = b;
        strcpy(r->text, "NEW PASSWORD\r\n");
        return;
    }
    if (q->action == 'S' || q->action == 'C') {
        result = catalog_password_set(&actor, b, q->action == 'C' ? "" : q->new_password);
        if (result == CATALOG_CORE_OK) {
            r->board_refresh = 1;
            strcpy(r->text, "BOARD PASSWORD SAVED\r\n");
        } else {
            board_policy_result(result, r);
        }
        return;
    }
    if (q->action == 'I') {
        result = catalog_information_get(&actor, b, r->draft_body, sizeof(r->draft_body));
        if (result != CATALOG_CORE_OK) {
            board_policy_result(result, r);
            return;
        }
        r->service_action = '4';
        r->service_number = b;
        strcpy(r->text, "BOARD INFO EDIT\r\n");
        return;
    }
    int attempted = 0;
    result = catalog_information_set(&actor, b, q->body, &attempted);
    if (attempted) {
        r->service_action = '5';
        r->service_number = result == CATALOG_CORE_OK ? b : 0;
    }
    if (result == CATALOG_CORE_OK) {
        strcpy(r->text, "BOARD INFO SAVED\r\n");
    } else {
        board_policy_result(result, r);
    }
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

static void board_management_topology(const BoardRequest *q, uint32_t board, int cascade,
                                      BoardResult *r) {
    CatalogActor actor = {q->user, q->user_epoch};
    BoardTopologyOutcome result =
        q->action == 'D'
            ? board_topology_delete(&actor, board, cascade)
            : board_topology_move(&actor, board, q->cursor, q->audit_article, q->action == 'B');
    if (result != TOPOLOGY_OK) {
        board_topology_result(result, r);
        return;
    }
    r->board_refresh = 1;
    if (q->action == 'D') {
        r->board = 1;
        strcpy(r->text, cascade ? "BOARD TREE DELETED\r\n" : "BOARD DELETED\r\n");
    } else {
        snprintf(r->text, sizeof(r->text), "THREAD MOVED %u %u\r\n", q->cursor, q->audit_article);
    }
}

void board_management_execute(const BoardRequest *q, BoardResult *r) {
    uint32_t b = q->number ? q->number : q->board;
    if (q->action == 'U') {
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
        return;
    }
    if (q->action == 'G') {
        ArticleActor actor = {q->user, q->user_epoch, q->board_grants};
        ArticleOutcome result = article_import_buffer(&actor, q->board, q->number, r->draft_body,
                                                      sizeof(r->draft_body));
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
        return;
    }
    if (q->action && strchr("AOPSCIW", q->action)) {
        board_policy_execute(q, b, r);
        return;
    }
    if (q->action && strchr("DMB", q->action)) {
        board_management_topology(q, b, 0, r);
        return;
    }
    if (!catalog_manage(b, q->user) || !moderation_admin(q->user)) {
        board_fail(r, "ERR admin required\r\n");
        return;
    }
    board_fail(r, "ERR command\r\n");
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

static void catalog_group_execute(const BoardRequest *q, BoardResult *r) {
    CatalogActor actor = {q->user, q->user_epoch};
    CatalogGroupChange change;
    CatalogGroupOutcome result =
        q->action == 'G'
            ? catalog_group_delegate(&actor, q->number, q->cursor)
            : catalog_group_move(&actor, q->number, q->cursor, q->audit_actor, &change);
    if (result != GROUP_CORE_OK) {
        catalog_group_result(result, r);
        return;
    }
    if (q->action == 'G') {
        r->setting_display =
            (SettingDisplayResult){SETTING_DISPLAY_SIGOP_GROUP, q->number, q->cursor};
        strcpy(r->text, "SIGOP GROUP SAVED\r\n");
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
    if (q->action == 'D') {
        board_management_topology(q, q->number, 1, r);
        return;
    }
    if (q->action == 'G' || q->action == 'g') {
        catalog_group_execute(q, r);
        return;
    }
    if (q->action != 'p' && q->action != 'o') {
        board_fail(r, "ERR command\r\n");
        return;
    }
    ArticleActor actor = {q->user, q->user_epoch, q->board_grants};
    ArticleOutcome result = q->action == 'p' ? article_guest_set(&actor, q->number, q->cursor)
                                             : article_author_set(&actor, q->number, q->cursor);
    if (result != ARTICLE_OK) {
        article_management_result(result, r);
    } else if (q->action == 'p') {
        r->board_refresh = 1;
        strcpy(r->text, "BOARD GUEST SAVED\r\n");
    } else {
        snprintf(r->text, sizeof(r->text), "AUTHOR CHANGED %u %u\r\n", q->number, q->cursor);
    }
}
