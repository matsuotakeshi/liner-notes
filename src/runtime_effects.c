#define _POSIX_C_SOURCE 200809L
#include "runtime_effects.h"
#include "chat.h"

static void discard_queued_traffic(Connection *c) {
    runtime_io_discard(&c->io);
    terminal_clear(&c->terminal);
}

void runtime_revoke_connection(Connection *c) {
    discard_queued_traffic(c);
    session_revoke(&c->app);
}

/* A delayed completion cannot lower the epoch or revive an earlier login.
 * Also check the live connections when the watermark is already current. */
static void apply_account_epoch(const RuntimePeers *peers, SessionAccountEpochs *epochs,
                                uint32_t user, uint32_t epoch) {
    if (!session_core_observe_epoch(epochs, user, epoch)) {
        return;
    }
    ConnectionCursor cursor = {0};
    while (runtime_peers_next(peers, &cursor)) {
        Connection *c = cursor.current;
        if (session_core_account_stale(epochs, &c->app.core, user)) {
            runtime_revoke_connection(c);
        }
    }
}

/* Apply the secondary account first. A password change can retain only the
 * initiating session, validated by Session Core before we revoke its peers. */
static void apply_account_changes(const RuntimePeers *peers, SessionAccountEpochs *epochs,
                                  const BoardResult *r) {
    if (r->account_user2) {
        apply_account_epoch(peers, epochs, r->account_user2, r->account_epoch2);
    }
    if (!r->account_user) {
        return;
    }
    if (r->password_changed) {
        Connection *owner = runtime_peers_at(peers, r->slot);
        if (owner) {
            session_core_retain_password_owner(&owner->app.core, r);
        }
    }
    apply_account_epoch(peers, epochs, r->account_user, r->account_epoch);
}

/* Update notification settings on all connections before announcing delivery. */
static void apply_mail_changes(const RuntimePeers *peers, const BoardResult *r) {
    if (r->mail_notify_user) {
        ConnectionCursor cursor = {0};
        while (runtime_peers_next(peers, &cursor)) {
            session_mail_notify_result(&cursor.current->app, r);
        }
    }
    if (r->mail_delivery) {
        ConnectionCursor cursor = {0};
        while (runtime_peers_next(peers, &cursor)) {
            session_mail_arrived(&cursor.current->app, r->mail_delivery);
        }
    }
}

static void kick_chat_sessions(const RuntimePeers *peers, BoardResult *r) {
    ConnectionCursor cursor = {0};
    while (runtime_peers_next(peers, &cursor)) {
        Connection *c = cursor.current;
        Session *s = &c->app;
        if (session_chat_kick_target(s, r->chat_kick_user)) {
            discard_queued_traffic(c);
            session_chat_kick(s);
            r->chat_kick_count++;
        }
    }
}

void runtime_apply_effects(const RuntimePeers *peers, SessionAccountEpochs *epochs,
                           BoardResult *result) {
    apply_mail_changes(peers, result);
    if (result->chat_kick_user) {
        kick_chat_sessions(peers, result);
    }
    if (result->chat_user) {
        chat_apply_preferences(result->chat_user, &result->chat_preferences);
    }
    apply_account_changes(peers, epochs, result);
}
