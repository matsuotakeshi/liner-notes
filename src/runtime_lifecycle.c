#define _POSIX_C_SOURCE 200809L
#include "runtime_lifecycle.h"
#include "runtime_channel.h"
#include "runtime_interactive.h"
#include "runtime_records.h"
#include "runtime_door.h"
#include "vault_worker_session.h"

RuntimeStart runtime_connection_start(Connection *c, LnSshServer *ssh,
                                      const RuntimeSessions *sessions, LnSshAuth authenticate,
                                      uint64_t (*now_ms)(void)) {
    const RuntimeSessionDefaults *defaults = &sessions->defaults;
    if (!runtime_channel_open(c, ssh, authenticate, ssh ? now_ms() : 0, defaults->terminal_mode,
                              defaults->default_encoding)) {
        return RUNTIME_START_REJECTED;
    }

    unsigned long id = runtime_peers_take_session_id(c->owner);
    if (!id) {
        return RUNTIME_START_REJECTED;
    }
    int slot = runtime_peers_slot(c);
    SessionIO io = runtime_interactive_io(c);
    (void)session_init_ui(&c->app, io, id, slot, defaults->board_enabled, defaults->member_mode,
                          defaults->menu_mode, defaults->language, sessions->ui);
    if (!c->app.core.active) {
        return RUNTIME_START_REJECTED;
    }
    if (!runtime_records_start(c, now_ms())) {
        return RUNTIME_START_LOG_FAILED;
    }
    c->clock.started = c->clock.last_input = now_ms();
    c->app.connection.zmodem_available = sessions->launcher.helper != NULL;
    c->app.connection.restore_charset = runtime_interactive_restore;
    const ConnectionShutdown *schedule = &sessions->shutdown;
    if (schedule->at) {
        unsigned remaining = connection_shutdown_remaining(schedule, now_ms());
        session_notify(&c->app, MSG_SHUTDOWN_NOTICE, remaining, schedule->reason);
    }
    vault_worker_session(c->app.core.slot, c->app.core.id, 1);
    return RUNTIME_START_READY;
}

RuntimeRecordResult runtime_connection_dispose(Connection *c, uint64_t (*now_ms)(void)) {
    if (c->fd == RUNTIME_SOCKET_INVALID) {
        return RUNTIME_RECORDS_OK;
    }
    RuntimeRecordResult records = runtime_records_finish(c, now_ms);
    runtime_door_stop(c);
    runtime_transfer_stop(&c->transfer);
    vault_worker_session(c->app.core.slot, c->app.core.id, 0);
    /* SSH owns its duplicate. The slot still owns the original socket. */
    ln_ssh_free(c->ssh);
    c->ssh = NULL;
    runtime_socket_close(c->fd);
    session_dispose(&c->app);
    terminal_dispose(&c->terminal);
    runtime_io_dispose(&c->io);
    runtime_peers_release(c);
    return records;
}
