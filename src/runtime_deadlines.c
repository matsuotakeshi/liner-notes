#define _POSIX_C_SOURCE 200809L
#include "runtime_deadlines.h"
#include "runtime_interactive.h"
#include "runtime_report.h"
#include <string.h>

static int queue_time_notice(Connection *c, SessionNotice notice) {
    char message[900];
    return session_notice(&c->app, notice, 0, 0, 0, message, sizeof(message)) &&
           runtime_interactive_write(c, message, strlen(message));
}

/* Sample busy activity once before any worker or transfer can finish. Even a
 * session with a suspended idle timer is subject to the hard time limit. */
int runtime_check_session_time(Connection *c, const ConnectionPolicy *policy, uint64_t now) {
    ConnectionState state = runtime_connection_state(c);
    ConnectionTime check = connection_time_check(policy, &c->clock, &state, now);
    c->app.connection.session_limit_at = check.limit_at;
    ConnectionDecision decision = check.decision;
    if (decision == CONNECTION_DROP) {
        return 0;
    }
    if (decision == CONNECTION_WARNING || decision == CONNECTION_GRACE) {
        SessionNotice notice =
            decision == CONNECTION_GRACE ? SESSION_NOTICE_TIME_GRACE : SESSION_NOTICE_TIME_WARNING;
        if (!queue_time_notice(c, notice)) {
            return 0;
        }
    }
    if (connection_idle_drained(&c->clock, now)) {
        return 0;
    }
    connection_busy_activity(&c->clock, &state, now);
    return 1;
}

/* Input may have changed the session. Never reuse the pre-dispatch snapshot.
 * Mark a timed-out session closing only after its last notice is queued. */
int runtime_check_idle_time(Connection *c, const ConnectionPolicy *policy, uint64_t now) {
    if (!connection_idle_needs_state(policy, &c->clock, now)) {
        return 1;
    }
    ConnectionState state = runtime_connection_state(c);
    ConnectionDecision decision = connection_idle_check(policy, &c->clock, &state, now);
    if (decision == CONNECTION_CLOSE) {
        if (!queue_time_notice(c, SESSION_NOTICE_IDLE_CLOSED)) {
            return 0;
        }
        c->app.core.closing = 1;
    } else if (decision == CONNECTION_WARNING) {
        return queue_time_notice(c, SESSION_NOTICE_IDLE_WARNING);
    }
    return 1;
}
