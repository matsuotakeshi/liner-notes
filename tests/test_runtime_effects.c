/* Use real slot traversal and Session Core epochs, recording the session callbacks. */
#define _POSIX_C_SOURCE 200809L
#include "runtime_effects.h"
#include "chat.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static RuntimePeers peers;
static SessionAccountEpochs epochs;
static BoardResult result;
static char events[128];
static size_t used;

static void record(char kind, int slot) {
    assert(used + 2 < sizeof(events));
    events[used++] = kind;
    events[used++] = (char)('0' + slot);
    events[used] = '\0';
}

static void expect_events(const char *expected) {
    assert(!strcmp(events, expected));
    used = 0;
    events[0] = '\0';
}

void runtime_io_discard(RuntimeIo *io) {
    io->used = io->pending.queued = 0;
}

void terminal_clear(Terminal *terminal) {
    terminal->size = 0;
}

static void expect_discarded(Session *session) {
    Connection *c = runtime_peers_at(&peers, session->core.slot);
    assert(c && &c->app == session);
    assert(!c->terminal.size && !c->io.used && !c->io.pending.queued);
}

void session_revoke(Session *session) {
    expect_discarded(session);
    record('R', session->core.slot);
    session_core_revoke(&session->core);
}

void session_mail_notify_result(Session *session, const OperationResult *r) {
    assert(r == &result);
    record('N', session->core.slot);
}

void session_mail_arrived(Session *session, uint32_t recipient) {
    assert(recipient == result.mail_delivery);
    record('M', session->core.slot);
}

int session_chat_kick_target(const Session *session, uint32_t user) {
    return session->core.user == user && session_core_live(&session->core);
}

void session_chat_kick(Session *session) {
    expect_discarded(session);
    record('K', session->core.slot);
    session_core_close(&session->core);
}

void chat_apply_preferences(uint32_t user, const ChatPreferences *preferences) {
    assert(preferences == &result.chat_preferences && user == result.chat_user);
    record('P', (int)user);
}

static Connection *attach(int slot, uint32_t user, unsigned long id) {
    Connection *c = runtime_peers_attach(&peers, slot, (RuntimeSocket)slot);
    assert(c);
    session_core_init(&c->app.core, id, slot, 1, 1);
    c->app.core.user = user;
    c->app.core.user_epoch = 10;
    c->terminal.size = c->io.used = c->io.pending.queued = 1;
    return c;
}

static void committed_changes(void) {
    Connection *peer = attach(0, 1, 7);
    Connection *owner = attach(2, 1, 8);
    Connection *other = attach(3, 2, 9);
    Connection *chat = attach(4, 3, 10);
    result.slot = 2;
    result.session = 8;
    result.mail_notify_user = 1;
    result.mail_delivery = 2;
    result.chat_kick_user = 3;
    result.chat_user = 3;
    result.account_user = 1;
    result.account_epoch = 11;
    result.account_user2 = 2;
    result.account_epoch2 = 12;
    result.password_changed = 1;

    runtime_apply_effects(&peers, &epochs, &result);
    expect_events("N0N2N3N4M0M2M3M4K4P3R3R0");
    assert(result.chat_kick_count == 1 && chat->app.core.closing);
    assert(!other->app.core.user && !peer->app.core.user);
    assert(epochs.latest[1] == 11 && epochs.latest[2] == 12);
    assert(owner->app.core.user_epoch == 11 && session_core_live(&owner->app.core));
    assert(owner->terminal.size && owner->io.used && owner->io.pending.queued);

    runtime_peers_release(&peers, peer);
    runtime_peers_release(&peers, owner);
    runtime_peers_release(&peers, other);
    runtime_peers_release(&peers, chat);
}

/* An old completion cannot retain the session now occupying its slot.
 * The committed epoch still applies to peers if the requester is gone. */
static void late_changes(void) {
    Connection *replacement = attach(2, 1, 81);
    memset(&result, 0, sizeof(result));
    result.slot = 2;
    result.session = 8;
    result.account_user = 1;
    result.account_epoch = 13;
    result.password_changed = 1;
    runtime_apply_effects(&peers, &epochs, &result);
    expect_events("R2");
    assert(!replacement->app.core.user && epochs.latest[1] == 13);
    runtime_peers_release(&peers, replacement);

    Connection *late = attach(3, 1, 82);
    result.slot = -1;
    result.account_epoch = 12;
    late->app.core.user_epoch = 12;
    runtime_apply_effects(&peers, &epochs, &result);
    expect_events("R3");
    assert(!late->app.core.user && epochs.latest[1] == 13);
    runtime_peers_release(&peers, late);
}

/* A committed account update can overtake a pending login. A missing requester
 * must not prevent the epoch from invalidating that delayed reply. */
static void pending_login(void) {
    Connection *guest = attach(1, 0, 91);
    SessionCore *core = &guest->app.core;
    core->pending = 1;
    memset(&result, 0, sizeof(result));
    result.slot = -1;
    result.account_user = 7;
    result.account_epoch = 15;
    runtime_apply_effects(&peers, &epochs, &result);
    expect_events("");
    assert(core->pending && session_core_live(core));

    memset(&result, 0, sizeof(result));
    result.slot = core->slot;
    result.session = core->id;
    result.auth = 7;
    result.user_epoch = 14;
    result.ssh_auth_request = 1;
    assert(session_core_matches_ssh_auth(core, &result));
    SessionLoginCheck login = session_core_check_login(&epochs, core, &result);
    assert(login.revoke && !login.history_user);
    runtime_revoke_connection(guest);
    expect_events("R1");
    assert(!session_core_ssh_auth_accepted(core, &result));
    assert(core->closing && !core->pending);
    runtime_peers_release(&peers, guest);
}

int main(void) {
    assert(runtime_peers_init(&peers, 5));
    committed_changes();
    late_changes();
    pending_login();
    runtime_peers_dispose(&peers);
    puts("PASS runtime effects: mail order, chat removal, password owner and late epochs");
    return 0;
}
