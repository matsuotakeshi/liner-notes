#define _POSIX_C_SOURCE 200809L
#include "board_vault.h"
#include "board_request.h"
#include "identity_legacy.h"
#include "members.h"
#include "moderation.h"
#include "vault_commands.h"
#include "vault_worker.h"
#include <stdio.h>
#include <string.h>

static void submit_request(const BoardRequest *q, const Principal *actor, BoardResult *r) {
    if (!vault_worker_submit(q, actor)) {
        board_fail(r, "ERR vault busy\r\n");
        return;
    }
    r->deferred = 1;
}

static void submit_target_change(const BoardRequest *q, IdentityProvider identity,
                                 const Principal *actor, BoardResult *r) {
    Principal target = {0};
    /* A zero member number clears a SIGOP assignment, never ownership. */
    if (q->cursor) {
        if (!identity.resolve(identity.context, q->cursor, moderation_epoch(q->cursor), &target)) {
            board_fail(r, "ERR no member\r\n");
            return;
        }
    } else if (q->action == VAULT_CMD_OWNER) {
        board_fail(r, "ERR no member\r\n");
        return;
    }

    /* Only these two operations replace the supplied body with a resolved subject. */
    BoardRequest copy = *q;
    if (q->action == VAULT_CMD_OWNER) {
        strcpy(copy.body, target.subject);
    } else {
        snprintf(copy.body, sizeof(copy.body), "%s|%s", q->title, target.subject);
    }
    submit_request(&copy, actor, r);
}

void board_vault_execute(const BoardRequest *q, BoardResult *r) {
    Principal actor = {0};
    IdentityProvider identity = identity_legacy_provider();
    if (!identity.resolve(identity.context, q->user, q->user_epoch, &actor)) {
        board_fail(r, "ERR login required\r\n");
        return;
    }
    if (q->op == '@') {
        r->binary_enter = 1;
        return;
    }
    memcpy(actor.vault_grants, q->vault_grants, sizeof(actor.vault_grants));
    if (q->op == 'Y' && (q->action == VAULT_CMD_OWNER || q->action == VAULT_CMD_BOARDSIGOP)) {
        submit_target_change(q, identity, &actor, r);
        return;
    }
    submit_request(q, &actor, r);
}

void board_vault_publish_group_move(BoardResult *r, BoardGroupScope scope, uint32_t through,
                                    uint32_t actor_epoch) {
    /* GROUPMOVE skips holes. BOARDGROUP also advances vacant slot epochs.
     * Publish before the dispatcher returns, in the same order as Core. */
    for (uint32_t user = 1; user <= through; user++) {
        if (scope == BOARD_GROUP_ALL_SLOTS || members_name(user)) {
            vault_worker_account(user, moderation_epoch(user));
        }
    }
    r->all_accounts_changed = 1;
    r->password_changed = 1;
    r->account_epoch = actor_epoch;
}
