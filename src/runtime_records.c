#define _POSIX_C_SOURCE 200809L
#include "runtime_records.h"
#include "board.h"
#include "userlog.h"
#include <stdio.h>
#include <stdlib.h>

int runtime_records_start(Connection *c, uint64_t now) {
    /* SSH retains its historical RAW log label. */
    const char *transport = c->terminal.mode == TERMINAL_TELNET ? "TELNET" : "RAW";
    if (!userlog_connect(c->app.core.slot, transport, now)) {
        fprintf(stderr, "userlog: connection write failed\n");
        return 0;
    }
    c->userlog_registered = 1;
    return 1;
}

int runtime_records_update(const SessionCore *core, uint64_t now, RuntimeRecordPhase phase) {
    int updated = userlog_update(core->slot, core->user, now);
    if (phase == RUNTIME_RECORDS_AFTER) {
        return updated;
    }
    if (!updated || !userlog_maintain()) {
        fprintf(stderr, "userlog: write failed\n");
        return 0;
    }
    return 1;
}

/* Probe before allocating a full request. The worker copies it on enqueue. */
static RuntimeRecordResult save_disconnect_preferences(const Session *s) {
    if (!session_disconnect_preferences(s, NULL)) {
        return RUNTIME_RECORDS_OK;
    }
    BoardRequest *q = calloc(1, sizeof(*q));
    if (!q) {
        fprintf(stderr, "disconnect preferences: allocation failed\n");
        return RUNTIME_PREFERENCES_FAILED;
    }
    if (!session_disconnect_preferences(s, q)) {
        fprintf(stderr, "disconnect preferences: preparation failed\n");
        free(q);
        return RUNTIME_PREFERENCES_FAILED;
    }
    int queued = board_save_disconnect(q);
    if (!queued) {
        fprintf(stderr, "disconnect preferences: queue failed\n");
    }
    free(q);
    return queued ? RUNTIME_RECORDS_OK : RUNTIME_PREFERENCES_FAILED;
}

/* Preserve the identity for both recording paths. A journal failure takes
 * precedence even if saving preferences has already failed. */
RuntimeRecordResult runtime_records_finish(const Connection *c, uint64_t (*now_ms)(void)) {
    const SessionCore *core = &c->app.core;
    if (core->id) {
        board_conference_session(core->slot, 0, 0, 0);
    }
    RuntimeRecordResult preferences = save_disconnect_preferences(&c->app);
    if (!c->userlog_registered) {
        return preferences;
    }
    /* Leave the journal for recovery if the final account update fails. */
    if (!userlog_update(core->slot, core->user, now_ms()) ||
        !userlog_disconnect(core->slot, now_ms())) {
        fprintf(stderr, "userlog: disconnect write failed\n");
        return RUNTIME_JOURNAL_FAILED;
    }
    return preferences;
}
