/* Exercise the real identity adapter with a sparse member store and a recording queue. */
#include "board_vault.h"
#include "board_request.h"
#include "group_epoch_internal.h"
#include "members.h"
#include "moderation.h"
#include "vault_commands.h"
#include "vault_worker.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static BoardRequest request, submitted;
static BoardResult result;
static Principal principal;
static int busy, submissions;
static unsigned target_epochs;
static uint32_t published[4];
static unsigned publications, name_reads;
static uint32_t advanced[4];
static unsigned advances;

void moderation_credentials_changed(uint32_t user) {
    assert(!publications && advances < sizeof(advanced) / sizeof(advanced[0]));
    advanced[advances++] = user;
}

static unsigned named_slots = 13; /* IDs 1, 3 and 4. */

int members_broken(void) {
    return 0;
}

int moderation_broken(void) {
    return 0;
}

const char *members_name(uint32_t user) {
    name_reads++;
    return user && user <= 4 && (named_slots & (1u << (user - 1))) ? "member" : NULL;
}

int moderation_suspended(uint32_t user) {
    return user == 4;
}

uint32_t moderation_epoch(uint32_t user) {
    if (user != 1) {
        target_epochs++;
    }
    return 100 + user;
}

static unsigned access_reads;

MemberAccess members_access(uint32_t user) {
    access_reads++;
    return (MemberAccess){.level = (int)user, .groups = {user + 1, user + 1, user + 2, user + 3}};
}

int moderation_admin(uint32_t user) {
    return user == 1;
}

void board_fail(BoardResult *r, const char *message) {
    r->feedback.failed = 1;
    snprintf(r->text, sizeof(r->text), "%s", message);
}

int vault_worker_submit(const BoardRequest *q, const Principal *actor, const char *target_body) {
    assert(q == &request && vault_worker_needs_target(q) == (target_body != NULL));
    submissions++;
    submitted = *q;
    if (target_body) {
        snprintf(submitted.body, sizeof(submitted.body), "%s", target_body);
    }
    principal = *actor;
    return !busy;
}

static void prepare(int action, uint32_t target) {
    memset(&request, 0, sizeof(request));
    memset(&result, 0, sizeof(result));
    request.op = 'Y';
    request.action = action;
    request.user = 1;
    request.user_epoch = 101;
    request.cursor = target;
    request.board_grants[1] = 14;
    request.vault_grants[1024] = 37;
    strcpy(request.title, "archive");
    strcpy(request.body, "supplied");
    busy = submissions = 0;
    access_reads = target_epochs = 0;
    publications = name_reads = advances = 0;
}

static void expect_submission(const char *body) {
    board_vault_execute(&request, &result);
    assert(submissions == 1 && result.deferred && !result.feedback.failed && !result.binary_enter);
    assert(!strcmp(request.body, "supplied") && !strcmp(submitted.body, body));
    assert(submitted.cursor == request.cursor && submitted.action == request.action);
    assert(!strcmp(principal.subject, "legacy-member:1") && principal.level == 1);
    /* The target epoch is read both to select it and to validate the session.
     * Each resolved identity still needs just one access snapshot. */
    assert(access_reads == (target_epochs ? 2u : 1u));
    assert(principal.groups == 2 && principal.group_high[0] == 2);
    assert(principal.group_high[1] == 3 && principal.group_high[2] == 4);
    assert(principal.capabilities & CAP_VAULT_MANAGE);
    assert(!memcmp(principal.vault_grants, request.vault_grants, sizeof(request.vault_grants)));
}

static void target_selection(void) {
    prepare(VAULT_CMD_OWNER, 3);
    expect_submission("legacy-member:3");
    prepare(VAULT_CMD_BOARDSIGOP, 3);
    expect_submission("archive|legacy-member:3");
    prepare(VAULT_CMD_BOARDSIGOP, 3);
    memset(request.title, 'x', BOARD_TITLE);
    request.title[BOARD_TITLE] = 0;
    char expected[BOARD_TITLE + sizeof("|legacy-member:3")];
    memset(expected, 'x', BOARD_TITLE);
    strcpy(expected + BOARD_TITLE, "|legacy-member:3");
    expect_submission(expected);
    prepare(VAULT_CMD_BOARDSIGOP, 0);
    expect_submission("archive|");
    assert(!target_epochs);
    prepare(VAULT_CMD_INFO, 3);
    expect_submission("supplied");
    assert(!target_epochs);
    prepare(VAULT_CMD_OWNER, 3);
    request.op = '$';
    expect_submission("supplied");
    assert(!target_epochs);
}

static void rejection_and_entry(void) {
    prepare(VAULT_CMD_OWNER, 2);
    request.user_epoch--;
    board_vault_execute(&request, &result);
    assert(result.feedback.failed && !strcmp(result.text, "ERR login required\r\n"));
    assert(!access_reads && !target_epochs && !submissions && !result.deferred);
    for (uint32_t user = 0; user <= 4; user += 2) {
        prepare(VAULT_CMD_OWNER, user);
        board_vault_execute(&request, &result);
        assert(result.feedback.failed && !strcmp(result.text, "ERR no member\r\n"));
        assert(access_reads == 1 && !submissions && !result.deferred);
    }
    prepare(VAULT_CMD_BOARDSIGOP, 3);
    busy = 1;
    board_vault_execute(&request, &result);
    assert(submissions == 1 && !result.deferred && result.feedback.failed);
    assert(!strcmp(result.text, "ERR vault busy\r\n") && !strcmp(request.body, "supplied"));
    prepare(0, 0);
    request.op = '@';
    board_vault_execute(&request, &result);
    assert(result.binary_enter && !result.feedback.failed && !result.deferred && !submissions);
}

void vault_worker_account(uint32_t user, uint32_t epoch) {
    assert(publications < sizeof(published) / sizeof(published[0]));
    assert(epoch == 100 + user);
    assert(!result.all_accounts_changed && !result.password_changed);
    published[publications++] = user;
}

static void group_publication(void) {
    prepare(0, 0);
    board_vault_publish_group_move(
        &result, (GroupEpochChange){.scope = GROUP_EPOCH_NAMED, .through = 4, .actor_epoch = 103});
    assert(name_reads == 4 && publications == 3 && target_epochs == 2);
    assert(published[0] == 1 && published[1] == 3 && published[2] == 4);
    assert(result.all_accounts_changed && result.password_changed && result.account_epoch == 103);
    assert(!result.account_user && !result.board_refresh && !result.deferred);

    prepare(0, 0);
    board_vault_publish_group_move(
        &result, (GroupEpochChange){.scope = GROUP_EPOCH_ALL, .through = 4, .actor_epoch = 101});
    assert(!name_reads && publications == 4 && target_epochs == 3);
    for (unsigned i = 0; i < publications; i++) {
        assert(published[i] == i + 1);
    }
    assert(result.all_accounts_changed && result.password_changed && result.account_epoch == 101);
    assert(!result.account_user && !result.board_refresh && !result.deferred);

    prepare(0, 0);
    board_vault_publish_group_move(
        &result, (GroupEpochChange){.scope = GROUP_EPOCH_NAMED, .through = 0, .actor_epoch = 17});
    assert(!name_reads && !publications && !target_epochs);
    assert(result.all_accounts_changed && result.password_changed && result.account_epoch == 17);
    puts("PASS: vault notification order for named accounts, all slots and empty ranges");
}

static void sparse_group_ranges(void) {
    for (unsigned mask = 0; mask < 16; mask++) {
        named_slots = mask;
        for (uint32_t last = 0; last <= 4; last++) {
            for (int all = 0; all <= 1; all++) {
                prepare(0, 0);
                GroupEpochScope scope = all ? GROUP_EPOCH_ALL : GROUP_EPOCH_NAMED;
                GroupEpochChange change = group_epoch_advance(scope, last, 3);
                assert(change.scope == scope && change.through == last &&
                       change.actor_epoch == 103);
                assert(!publications && name_reads == (all ? 0 : last));
                board_vault_publish_group_move(&result, change);
                unsigned expected = 0;
                for (uint32_t user = 1; user <= last; user++) {
                    if (all || (mask & (1u << (user - 1)))) {
                        assert(expected < advances && advanced[expected] == user);
                        assert(expected < publications && published[expected] == user);
                        expected++;
                    }
                }
                assert(advances == expected && publications == expected);
                assert(name_reads == (all ? 0 : last * 2));
                assert(result.all_accounts_changed && result.password_changed);
                assert(result.account_epoch == 103 && !result.board_refresh);
            }
        }
    }
    named_slots = 13;
    puts("PASS: group publication over all sparse four-slot layouts and inclusive bounds");
}

int main(void) {
    group_publication();
    sparse_group_ranges();
    target_selection();
    rejection_and_entry();
    puts(
        "PASS: vault actor and target resolution, grant isolation, queue refusal and binary entry");
    return 0;
}
