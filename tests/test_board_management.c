/* Drive the real management dispatcher and reply helpers with typed Core results.
 * No persistent storage or live sessions are needed to simulate failed writes. */
#define _POSIX_C_SOURCE 200809L
#include "board_management.h"
#include "board_request.h"
#include "board_topology_core.h"
#include "board_vault.h"
#include "catalog_group_core.h"
#include "catalog_policy_core.h"
#include "mmm_notes.h"
#include "moderation.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static BoardRequest request;
static BoardResult result;
static CatalogOutcome policy;
static BoardTopologyOutcome topology;
static CatalogGroupOutcome group;
static ArticleOutcome article;
static int attempted, calls, publications;

static void check_actor(const CatalogActor *actor, uint32_t board) {
    assert(actor->user == 3 && actor->epoch == 17 && board == 5);
    calls++;
}

CatalogOutcome catalog_information_set(const CatalogActor *actor, uint32_t board, const char *body,
                                       int *write_attempted) {
    check_actor(actor, board);
    assert(body == request.body && request.action == 'W');
    *write_attempted = attempted;
    return policy;
}

CatalogOutcome catalog_policy_set(const CatalogActor *actor, uint32_t board, const char *body) {
    check_actor(actor, board);
    assert(body == request.body && request.action == 'O');
    return policy;
}

CatalogOutcome catalog_password_prepare(const CatalogActor *actor, uint32_t board) {
    check_actor(actor, board);
    assert(request.action == 'P');
    return policy;
}

CatalogOutcome catalog_password_set(const CatalogActor *actor, uint32_t board,
                                    const char *password) {
    check_actor(actor, board);
    assert(request.action == 'S' || request.action == 'C');
    assert(request.action == 'S' ? password == request.new_password : !*password);
    return policy;
}

CatalogOutcome catalog_policy_get(const CatalogActor *actor, uint32_t board,
                                  BoardPolicySettings *out) {
    check_actor(actor, board);
    assert(request.action == 'O' && !*request.body);
    *out = (BoardPolicySettings){0};
    return policy;
}

CatalogOutcome catalog_information_get(const CatalogActor *actor, uint32_t board, char *out,
                                       size_t capacity) {
    check_actor(actor, board);
    assert(request.action == 'I' && capacity == sizeof(result.draft_body));
    assert(out == result.draft_body);
    return policy;
}

CatalogOutcome catalog_access_page(const CatalogActor *actor, uint32_t board, uint32_t cursor,
                                   BoardAccessPage *out) {
    check_actor(actor, board);
    assert(request.action == 'A' && cursor == 8);
    *out = (BoardAccessPage){0};
    return policy;
}

BoardTopologyOutcome board_topology_delete(const CatalogActor *actor, uint32_t board, int cascade) {
    check_actor(actor, board);
    assert(request.action == 'D' && cascade == (request.op == '}'));
    return topology;
}

BoardTopologyOutcome board_topology_move(const CatalogActor *actor, uint32_t board, uint32_t root,
                                         uint32_t to, int branch) {
    check_actor(actor, board);
    assert(root == 8 && to == 12 && branch == (request.action == 'B'));
    return topology;
}

CatalogGroupOutcome catalog_group_delegate(const CatalogActor *actor, uint32_t board, unsigned id) {
    check_actor(actor, board);
    assert(request.action == 'G' && id == 8);
    return group;
}

CatalogGroupOutcome catalog_group_move(const CatalogActor *actor, uint32_t board, unsigned from,
                                       unsigned to, CatalogGroupChange *change) {
    check_actor(actor, board);
    assert(request.action == 'g' && from == 8 && to == 11);
    *change = (CatalogGroupChange){.through = 31, .actor_epoch = 18, .scope = GROUP_EPOCH_ALL};
    return group;
}

void board_vault_publish_group_move(BoardResult *out, GroupEpochChange change) {
    assert(group == GROUP_CORE_OK && request.action == 'g' && out == &result);
    assert(change.scope == GROUP_EPOCH_ALL && change.through == 31 && change.actor_epoch == 18);
    assert(!out->board_refresh && out->setting_display.kind == SETTING_DISPLAY_NONE);
    publications++;
}

static ArticleOutcome article_change(const ArticleActor *actor, uint32_t id, unsigned value) {
    assert(actor->user == 3 && actor->epoch == 17 && actor->board_grants == request.board_grants);
    assert(id == 5 && value == request.cursor);
    calls++;
    return article;
}

ArticleOutcome article_guest_set(const ArticleActor *actor, uint32_t board, unsigned enabled) {
    assert(request.action == 'p' && enabled == 1);
    return article_change(actor, board, enabled);
}

ArticleOutcome article_author_set(const ArticleActor *actor, uint32_t id, uint32_t target) {
    assert(request.action == 'o' && target == 8);
    return article_change(actor, id, target);
}

/* Unexpected paths must fail even if the linker retains uncalled sections. */
ArticleOutcome article_import_buffer(const ArticleActor *actor, uint32_t board, uint32_t id,
                                     char *scratch, size_t capacity) {
    (void)actor;
    (void)board;
    (void)id;
    (void)scratch;
    (void)capacity;
    abort();
}

ArticleOutcome mmm_signature_get(const ArticleActor *actor, MmmSignature *out) {
    (void)actor;
    (void)out;
    abort();
}

int catalog_manage(uint32_t board, uint32_t user) {
    (void)board;
    (void)user;
    abort();
}

int catalog_visible(uint32_t board, uint32_t user) {
    (void)board;
    (void)user;
    abort();
}

int moderation_admin(uint32_t user) {
    (void)user;
    abort();
}

int policy_locked(uint32_t board, uint32_t user) {
    (void)board;
    (void)user;
    abort();
}

uint32_t policy_unlock(uint32_t board, const char *password) {
    (void)board;
    (void)password;
    abort();
}

static void execute(char op, char action) {
    memset(&result, 0, sizeof(result));
    result.structured = 1;
    calls = publications = 0;
    request.cursor = action == 'p' ? 1 : 8;
    request.op = op;
    request.action = action;
    if (op == '(') {
        board_management_execute(&request, &result);
    } else {
        board_management_change(&request, &result);
    }
    assert(calls == 1);
}

static void rejected(char op, char action, const char *error, int revoked) {
    execute(op, action);
    assert(result.feedback.failed && result.revoked == revoked);
    assert(!strcmp(result.text, error));
    assert(!publications && !result.board_refresh && !result.board && !result.board_grant);
    assert(result.setting_display.kind == SETTING_DISPLAY_NONE);
    assert(!result.feedback.page_found && result.page.kind == OPERATION_PAGE_NONE);
    assert(!result.service_number &&
           result.service_action == (action == 'W' && attempted ? '5' : 0));
}

static void policy_outcomes(void) {
    static const struct {
        CatalogOutcome status;
        const char *error;
    } cases[] = {
        {CATALOG_CORE_DENIED, "ERR admin required\r\n"},
        {CATALOG_CORE_LOGIN_REQUIRED, "ERR admin required\r\n"},
        {CATALOG_CORE_REVOKED, "ERR session revoked\r\n"},
        {CATALOG_CORE_INVALID, "ERR command\r\n"},
        {CATALOG_CORE_CURSOR, "ERR command\r\n"},
        {CATALOG_CORE_NOT_EMPTY, "ERR board not empty\r\n"},
        {CATALOG_CORE_MEMBER_STORAGE, "ERR member storage unavailable\r\n"},
        {CATALOG_CORE_MODERATION_STORAGE, "ERR moderation storage unavailable\r\n"},
        {CATALOG_CORE_STORAGE, "ERR catalog storage\r\n"},
        {CATALOG_CORE_POLICY_STORAGE, "ERR board policy storage\r\n"},
        {CATALOG_CORE_BUFFER, "ERR board policy storage\r\n"},
        {CATALOG_CORE_INFO_LIMIT, "ERR board info limit\r\n"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        policy = cases[i].status;
        int revoked = policy == CATALOG_CORE_REVOKED;
        request.body[0] = 0;
        rejected('(', 'O', cases[i].error, revoked);
        strcpy(request.body, "content");
        for (const char *action = "AOPSCIW"; *action; action++) {
            rejected('(', *action, cases[i].error, revoked);
        }
    }
    attempted = 1;
    policy = CATALOG_CORE_POLICY_STORAGE;
    rejected('(', 'W', "ERR board policy storage\r\n", 0);
    policy = CATALOG_CORE_INFO_LIMIT;
    rejected('(', 'W', "ERR board info limit\r\n", 0);
    policy = CATALOG_CORE_OK;
    execute('(', 'W');
    assert(!result.feedback.failed && result.service_action == '5' && result.service_number == 5);
    assert(!strcmp(result.text, "BOARD INFO SAVED\r\n"));
    execute('(', 'P');
    assert(!result.feedback.failed && result.service_action == '3' && result.board_grant == 5);
    for (const char *action = "OSC"; *action; action++) {
        execute('(', *action);
        assert(!result.feedback.failed && result.board_refresh && !result.board_grant);
    }
    execute('(', 'I');
    assert(!result.feedback.failed && result.service_action == '4' && result.service_number == 5);
    execute('(', 'A');
    assert(!result.feedback.failed && result.feedback.page_found);
    assert(result.page.kind == OPERATION_PAGE_BOARD_ACCESS);
    request.body[0] = 0;
    execute('(', 'O');
    assert(!result.feedback.failed && result.page.kind == OPERATION_PAGE_BOARD_OPTIONS);
    assert(result.page.data.board_options.board == 5 && !result.board_refresh);
}

static void topology_outcomes(void) {
    static const struct {
        BoardTopologyOutcome status;
        const char *error;
    } cases[] = {
        {TOPOLOGY_DENIED, "ERR admin required\r\n"},
        {TOPOLOGY_REVOKED, "ERR session revoked\r\n"},
        {TOPOLOGY_MEMBER_STORAGE, "ERR member storage unavailable\r\n"},
        {TOPOLOGY_MODERATION_STORAGE, "ERR moderation storage unavailable\r\n"},
        {TOPOLOGY_POLICY_STORAGE, "ERR board policy storage\r\n"},
        {TOPOLOGY_CATALOG_STORAGE, "ERR catalog storage\r\n"},
        {TOPOLOGY_EXTRAS_STORAGE, "ERR extras storage\r\n"},
        {TOPOLOGY_SETTINGS_STORAGE, "ERR settings storage\r\n"},
        {TOPOLOGY_INVALID, "ERR command\r\n"},
        {TOPOLOGY_NOT_EMPTY, "ERR board not empty\r\n"},
        {TOPOLOGY_MOVE_TARGET, "ERR move target\r\n"},
        {TOPOLOGY_FULL, "ERR board full\r\n"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        topology = cases[i].status;
        int revoked = topology == TOPOLOGY_REVOKED;
        rejected('(', 'D', cases[i].error, revoked);
        rejected('}', 'D', cases[i].error, revoked);
        rejected('(', 'M', cases[i].error, revoked);
        rejected('(', 'B', cases[i].error, revoked);
    }
    topology = TOPOLOGY_OK;
    execute('(', 'D');
    assert(!result.feedback.failed && result.board_refresh && result.board == 1);
    assert(!strcmp(result.text, "BOARD DELETED\r\n"));
    execute('}', 'D');
    assert(!result.feedback.failed && result.board_refresh && result.board == 1);
    assert(!strcmp(result.text, "BOARD TREE DELETED\r\n"));
    execute('(', 'B');
    assert(!result.feedback.failed && result.board_refresh && !result.board);
    assert(!strcmp(result.text, "THREAD MOVED 8 12\r\n"));
}

static void group_outcomes(void) {
    static const struct {
        CatalogGroupOutcome status;
        const char *error;
    } cases[] = {
        {GROUP_CORE_ADMIN_REQUIRED, "ERR admin required\r\n"},
        {GROUP_CORE_REVOKED, "ERR session revoked\r\n"},
        {GROUP_CORE_MEMBER_STORAGE, "ERR member storage unavailable\r\n"},
        {GROUP_CORE_MODERATION_STORAGE, "ERR moderation storage unavailable\r\n"},
        {GROUP_CORE_POLICY_STORAGE, "ERR board policy storage\r\n"},
        {GROUP_CORE_CATALOG_STORAGE, "ERR catalog storage\r\n"},
        {GROUP_CORE_SETTINGS_STORAGE, "ERR settings storage\r\n"},
        {GROUP_CORE_INVALID, "ERR command\r\n"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        group = cases[i].status;
        int revoked = group == GROUP_CORE_REVOKED;
        rejected('}', 'G', cases[i].error, revoked);
        rejected('}', 'g', cases[i].error, revoked);
    }
    group = GROUP_CORE_OK;
    execute('}', 'G');
    assert(!result.feedback.failed && !publications && !result.board_refresh);
    assert(result.setting_display.kind == SETTING_DISPLAY_SIGOP_GROUP);
    assert(result.setting_display.target == 5 && result.setting_display.related == 8);
    execute('}', 'g');
    assert(!result.feedback.failed && publications == 1 && result.board_refresh);
    assert(result.setting_display.kind == SETTING_DISPLAY_BOARD_GROUP);
    assert(result.setting_display.target == 5 && result.setting_display.related == 11);
}

static void article_outcomes(void) {
    static const struct {
        ArticleOutcome status;
        const char *error;
    } cases[] = {
        {ARTICLE_LOGIN_REQUIRED, "ERR login required\r\n"},
        {ARTICLE_REVOKED, "ERR session revoked\r\n"},
        {ARTICLE_ADMIN_REQUIRED, "ERR admin required\r\n"},
        {ARTICLE_SETTINGS_STORAGE, "ERR settings storage\r\n"},
        {ARTICLE_MEMBER_STORAGE, "ERR member storage unavailable\r\n"},
        {ARTICLE_MODERATION_STORAGE, "ERR moderation storage unavailable\r\n"},
        {ARTICLE_POLICY_STORAGE, "ERR board policy storage\r\n"},
        {ARTICLE_EXTRAS_STORAGE, "ERR extras storage\r\n"},
        {ARTICLE_MANAGEMENT_INVALID, "ERR command\r\n"},
        {ARTICLE_NOT_FOUND, "ERR article storage\r\n"},
        {ARTICLE_BOARD_DENIED, "ERR article storage\r\n"},
        {ARTICLE_READ_STATE_STORAGE, "ERR article storage\r\n"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        article = cases[i].status;
        int revoked = article == ARTICLE_REVOKED;
        rejected('}', 'p', cases[i].error, revoked);
        rejected('}', 'o', cases[i].error, revoked);
    }
    article = ARTICLE_OK;
    execute('}', 'p');
    assert(!result.feedback.failed && result.board_refresh);
    execute('}', 'o');
    assert(!result.feedback.failed && !result.board_refresh);
    assert(!strcmp(result.text, "AUTHOR CHANGED 5 8\r\n"));
}

int main(void) {
    request.user = 3;
    request.user_epoch = 17;
    request.board = 2;
    request.number = 5;
    request.audit_actor = 11;
    request.audit_article = 12;
    policy_outcomes();
    topology_outcomes();
    group_outcomes();
    article_outcomes();
    puts("PASS: board management replies, editor retention, grants and group notifications");
    return 0;
}
