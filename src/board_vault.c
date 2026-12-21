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

static void submit_request(const BoardRequest *q, const Principal *actor, const char *target_body,
                           BoardResult *r) {
    if (!vault_worker_submit(q, actor, target_body)) {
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

    /* The queue owns the only request copy. Both terminators provide room
     * for one separator and the final NUL, even at maximum field lengths. */
    if (q->action == VAULT_CMD_OWNER) {
        submit_request(q, actor, target.subject, r);
        return;
    }
    char body[sizeof(q->title) + sizeof(target.subject)];
    snprintf(body, sizeof(body), "%s|%s", q->title, target.subject);
    submit_request(q, actor, body, r);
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
    if (vault_worker_needs_target(q)) {
        submit_target_change(q, identity, &actor, r);
        return;
    }
    submit_request(q, &actor, NULL, r);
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
