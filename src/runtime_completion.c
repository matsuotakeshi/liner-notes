#define _POSIX_C_SOURCE 200809L
#include "runtime_completion.h"
#include "runtime_effects.h"
#include <stdio.h>

static void apply_session_reply(Connection *c, const SessionAccountEpochs *epochs,
                                BoardResult *result, const RuntimeServices *services) {
    SessionLoginCheck login = session_core_check_login(epochs, &c->app.core, result);
    if (login.revoke) {
        runtime_revoke_connection(c);
        return;
    }
    if (login.history_user) {
        result->previous_login = services->last_login(login.history_user);
    }
    session_result(&c->app, result, services->now_ms());
}

static int deliver_reply(Connection *c, const SessionAccountEpochs *epochs,
                         BoardResult *result, const RuntimeServices *services) {
    if (result->zcontrol) {
        /* The helper checks the generation after the live connection matches. */
        return !runtime_peer_transport_matches(c, result->session) ||
               runtime_transfer_reply(&c->transfer, &c->app, result);
    }

    /* Completion clears pending. Capture ownership first, then check the final identity. */
    int ssh_reply = c->ssh && ln_ssh_auth_pending(c->ssh) &&
                    session_core_matches_ssh_auth(&c->app.core, result);
    if (ssh_reply) {
        runtime_io_discard_output(&c->io);
    }
    apply_session_reply(c, epochs, result, services);
    if (!ssh_reply) {
        return 1;
    }
    int accepted = session_core_ssh_auth_accepted(&c->app.core, result);
    fprintf(stderr, "SSH auth %s slot=%d\n", accepted ? "accepted" : "rejected", result->slot);
    return ln_ssh_auth_result(c->ssh, accepted);
}

void runtime_complete_result(const RuntimeServices *services, SessionAccountEpochs *epochs,
                             BoardResult *result) {
    runtime_services_apply(services, result);
    if (!result->zcontrol) {
        runtime_apply_effects(services->peers, epochs, result);
    }
    /* Service actions can drop a connection. Resolve the destination only
     * after delivery of changes that survive the requester's disconnect. */
    Connection *c = runtime_peers_at(services->peers, result->slot);
    if (c && !deliver_reply(c, epochs, result, services)) {
        services->drop(c);
    }
}
