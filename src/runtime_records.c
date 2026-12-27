#define _POSIX_C_SOURCE 200809L
#include "runtime_records.h"
#include "board.h"
#include "userlog.h"
#include <stdio.h>
#include <stdlib.h>

int runtime_records_start(Connection *c, int slot, uint64_t now) {
    /* SSH retains its historical RAW log label. */
    const char *transport = c->terminal.mode == TERMINAL_TELNET ? "TELNET" : "RAW";
    if (!userlog_connect(slot, transport, now)) {
        fprintf(stderr, "userlog: connection write failed\n");
        return 0;
    }
    c->userlog_registered = 1;
    return 1;
}

int runtime_records_update(const ConnectionCursor *cursor, uint64_t now, RuntimeRecordPhase phase) {
    int updated = userlog_update(cursor->slot, cursor->current->app.core.user, now);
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
static int save_disconnect_preferences(const Session *s) {
    if (!session_disconnect_preferences(s, NULL)) {
        return 1;
    }
    BoardRequest *q = calloc(1, sizeof(*q));
    if (!q) {
        fprintf(stderr, "disconnect preferences: allocation failed\n");
        return 0;
    }
    session_disconnect_preferences(s, q);
    int queued = board_save_disconnect(q);
    if (!queued) {
        fprintf(stderr, "disconnect preferences: queue failed\n");
    }
    free(q);
    return queued;
}

/* Preserve the identity for both recording paths. A journal failure takes
 * precedence even if saving preferences has already failed. */
RuntimeRecordResult runtime_records_finish(const Connection *c, uint64_t (*now_ms)(void)) {
    const SessionCore *core = &c->app.core;
    if (core->id) {
        board_conference_session(core->slot, 0, 0, 0);
    }
    int saved = save_disconnect_preferences(&c->app);
    /* Close only a registered connection. Leave the journal for recovery
     * if the final account update fails. */
    if (c->userlog_registered && (!userlog_update(core->slot, core->user, now_ms()) ||
                                  !userlog_disconnect(core->slot, now_ms()))) {
        fprintf(stderr, "userlog: disconnect write failed\n");
        return RUNTIME_JOURNAL_FAILED;
    }
    return saved ? RUNTIME_RECORDS_OK : RUNTIME_PREFERENCES_FAILED;
}
