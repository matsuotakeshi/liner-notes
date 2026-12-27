#define _POSIX_C_SOURCE 200809L
#include "runtime_services.h"
#include "connection_protocol.h"
#include "runtime_door.h"
#include "runtime_report.h"
#include "runtime_userlog.h"

static void runtime_services_notify(const RuntimePeers *peers, MessageId id, uint32_t number,
                                    const char *body) {
    ConnectionCursor cursor = {0};
    while (runtime_peers_next(peers, &cursor)) {
        session_notify(&cursor.current->app, id, number, body);
    }
}

void runtime_services_drain(const RuntimeServices *services, uint64_t now) {
    runtime_services_notify(services->peers, MSG_SHUTDOWN_STOPPING, 0, "");
    ConnectionCursor cursor = {0};
    while (runtime_peers_next(services->peers, &cursor)) {
        Connection *c = cursor.current;
        if (session_transfer_active(&c->app)) {
            services->drop(c);
        } else {
            session_tick(&c->app, now);
            c->app.core.closing = 1;
        }
    }
}

static int disconnect_target(const RuntimeServices *services, uint32_t id) {
    ConnectionCursor cursor = {0};
    while (runtime_peers_next(services->peers, &cursor)) {
        Connection *target = cursor.current;
        if (target->app.core.id == id) {
            services->drop(target);
            return 1;
        }
    }
    return 0;
}

static void control_result(const RuntimeServices *services, BoardResult *result) {
    ConnectionReply reply;
    switch (result->service_action) {
    case 'A':
        runtime_services_notify(services->peers, MSG_ADMIN_NOTICE, 0, result->service_text);
        reply = CONNECTION_ANNOUNCED;
        break;
    case 'K':
        result->feedback.failed = !disconnect_target(services, result->service_number);
        reply = result->feedback.failed ? CONNECTION_MISSING : CONNECTION_DISCONNECTED;
        break;
    case 'C':
        connection_shutdown_cancel(services->shutdown);
        runtime_services_notify(services->peers, MSG_SHUTDOWN_CANCELLED, 0, "");
        reply = CONNECTION_CANCELLED;
        break;
    case 'S':
        connection_shutdown_schedule(services->shutdown, services->now_ms(), result->service_number,
                                     result->service_text);
        runtime_services_notify(services->peers, MSG_SHUTDOWN_NOTICE, result->service_number,
                                services->shutdown->reason);
        reply = CONNECTION_SCHEDULED;
        break;
    default:
        return; /* Other worker actions retain their own response. */
    }
    if (!connection_protocol_reply(reply, result->service_number, result->text,
                                   sizeof(result->text))) {
        result->feedback.failed = 1;
    }
    if (!result->feedback.failed && reply != CONNECTION_ANNOUNCED) {
        result->feedback.connection_control = 1;
    }
}

/* Spare only the initiating connection, not every login of the same member. */
static void revoke_other_sessions(const RuntimePeers *peers, unsigned long initiator) {
    ConnectionCursor cursor = {0};
    while (runtime_peers_next(peers, &cursor)) {
        Session *session = &cursor.current->app;
        if (session->core.id != initiator) {
            session_revoke(session);
        }
    }
}

/* Finish one kind of refresh before starting the next. Callbacks may change
 * the set of live slots, so each pass must start with a fresh cursor. */
static void refresh_sessions(const RuntimePeers *peers, void (*refresh)(Session *)) {
    ConnectionCursor cursor = {0};
    while (runtime_peers_next(peers, &cursor)) {
        refresh(&cursor.current->app);
    }
}

void runtime_services_apply(const RuntimeServices *services, BoardResult *result) {
    const RuntimePeers *peers = services->peers;
    int action = result->service_action;
    if (action == 'J') {
        runtime_door_result(peers, result, services->now_ms);
        return;
    }
    if (result->all_accounts_changed) {
        revoke_other_sessions(peers, result->session);
    }
    if (result->access_refresh) {
        refresh_sessions(peers, session_access_refresh);
    }
    /* History takes precedence over a simultaneous board refresh. */
    if (action == 'u' || action == 'U' || action == 'V') {
        runtime_userlog_result(result, services->now_ms());
    } else if (action == 'b' || result->board_refresh) {
        refresh_sessions(peers, session_board_refresh);
    } else if (action == 'L') {
        runtime_report_connections(peers, result, services->now_ms);
    } else {
        control_result(services, result);
    }
}
