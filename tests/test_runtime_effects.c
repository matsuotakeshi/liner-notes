/* Use real slot traversal and Session Core epochs, recording the session callbacks. */
#define _POSIX_C_SOURCE 200809L
#include "runtime_effects.h"
#include "runtime_completion.h"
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

/* Account targets are independent. A zero epoch still rechecks older logins
 * against changes that arrived before this completion. */
static void single_account_changes(void) {
    Connection *requester = attach(1, 4, 40);
    Connection *other = attach(3, 5, 41);
    epochs.latest[5] = 12;
    memset(&result, 0, sizeof(result));
    result.slot = 1;
    result.session = 40;
    result.mail_delivery = 4;
    runtime_apply_effects(&peers, &epochs, &result);
    expect_events("M1M3");
    assert(requester->app.core.user == 4 && other->app.core.user == 5);

    result.mail_delivery = 0;
    result.account_user2 = 5;
    runtime_apply_effects(&peers, &epochs, &result);
    expect_events("R3");
    assert(!other->app.core.user && epochs.latest[5] == 12);

    /* A matching slot alone does not preserve the initiating login. */
    result.account_user2 = 0;
    result.account_user = 4;
    result.account_epoch = 11;
    runtime_apply_effects(&peers, &epochs, &result);
    expect_events("R1");
    assert(!requester->app.core.user && epochs.latest[4] == 11);
    runtime_peers_release(requester);
    runtime_peers_release(other);
    epochs.latest[4] = epochs.latest[5] = 0;
    memset(&result, 0, sizeof(result));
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

    runtime_peers_release(peer);
    runtime_peers_release(owner);
    runtime_peers_release(other);
    runtime_peers_release(chat);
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
    runtime_peers_release(replacement);

    Connection *late = attach(3, 1, 82);
    result.slot = -1;
    result.account_epoch = 12;
    late->app.core.user_epoch = 12;
    runtime_apply_effects(&peers, &epochs, &result);
    expect_events("R3");
    assert(!late->app.core.user && epochs.latest[1] == 13);
    runtime_peers_release(late);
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
    runtime_peers_release(guest);
}

/* Exercise the complete delivery order. Use the real session and epoch
 * checks, with deterministic transport, service and presentation callbacks. */
static int ssh_waiting;
static int transport_ok;

static uint64_t now_ms(void) {
    return 1000;
}

static void drop(Connection *c) {
    assert(c->fd != RUNTIME_SOCKET_INVALID);
    record('D', c->app.core.slot);
    c->ssh = NULL;
    session_core_abort(&c->app.core);
    runtime_peers_release(c);
}

static uint64_t login_history(uint32_t user) {
    assert(user == 5);
    record('H', 0);
    return 900;
}

static const RuntimeServices services = {
    .peers = &peers, .now_ms = now_ms, .drop = drop, .last_login = login_history};

void runtime_services_apply(const RuntimeServices *runtime, BoardResult *reply) {
    assert(runtime->peers == &peers && reply == &result);
    record('S', 0);
    if (reply->service_action == 'K') {
        runtime->drop(runtime_peers_at(runtime->peers, reply->slot));
    }
}

int ln_ssh_auth_pending(const LnSsh *ssh) {
    assert(ssh);
    return ssh_waiting;
}

int ln_ssh_auth_result(LnSsh *ssh, int accepted) {
    assert(ssh && ssh_waiting);
    record(accepted ? 'A' : 'F', 0);
    return transport_ok;
}

void runtime_io_discard_output(RuntimeIo *io) {
    assert(io->pending.queued);
    io->pending.queued = 0;
    record('O', 0);
}

void session_result(Session *s, const BoardResult *reply, uint64_t now) {
    assert(reply == &result && now == now_ms());
    if (session_core_complete(&s->core, reply, now)) {
        record('L', s->core.slot);
    }
}

int runtime_transfer_reply(RuntimeTransfer *transfer, Session *s, const BoardResult *reply) {
    assert(transfer == &runtime_peers_at(&peers, reply->slot)->transfer);
    assert(s->core.id == reply->session && reply == &result);
    record('T', s->core.slot);
    return transport_ok;
}

static void detached_requester(void) {
    Connection *recipient = attach(3, 2, 92);
    attach(2, 6, 93);
    memset(&result, 0, sizeof(result));
    result.service_action = 'K';
    result.session = 93;
    result.slot = 2;
    result.mail_delivery = 2;
    runtime_complete_result(&services, &epochs, &result);
    expect_events("S0D2M3");
    assert(peers.occupied == 1);

    result.service_action = 0;
    result.slot = -1;
    runtime_complete_result(&services, &epochs, &result);
    expect_events("S0M3");
    runtime_peers_release(recipient);
}

static void ssh_completions(void) {
    Connection *guest = attach(1, 0, 101);
    guest->ssh = (LnSsh *)(void *)guest;
    guest->app.core.pending = 1;
    ssh_waiting = transport_ok = 1;
    memset(&result, 0, sizeof(result));
    result.slot = 1;
    result.session = 100;
    result.auth = 5;
    result.user_epoch = 3;
    result.ssh_auth_request = 1;
    runtime_complete_result(&services, &epochs, &result);
    expect_events("S0");
    assert(guest->io.pending.queued && guest->app.core.pending && !guest->app.core.user);

    result.session = 101;
    result.mail_delivery = 2;
    runtime_complete_result(&services, &epochs, &result);
    expect_events("S0M1O0H0L1A0");
    assert(guest->app.core.user == 5 && guest->app.core.previous_login == 900);
    assert(!guest->app.core.pending && !guest->io.pending.queued && guest->io.used);
    guest->ssh = NULL;
    runtime_peers_release(guest);

    guest = attach(1, 0, 102);
    guest->ssh = (LnSsh *)(void *)guest;
    guest->app.core.pending = 1;
    result.mail_delivery = 0;
    result.session = 102;
    result.previous_login = 0;
    result.account_user = 5;
    result.account_epoch = 4;
    transport_ok = 0;
    runtime_complete_result(&services, &epochs, &result);
    expect_events("S0O0R1F0D1");
    assert(!result.previous_login && !peers.occupied);
}

static void transfer_completions(void) {
    Connection *owner = attach(2, 5, 103);
    memset(&result, 0, sizeof(result));
    result.slot = 2;
    result.session = 102;
    result.zcontrol = 1;
    result.mail_delivery = 2;
    transport_ok = 0;
    runtime_complete_result(&services, &epochs, &result);
    expect_events("S0");
    assert(owner->app.core.id == 103 && peers.occupied == 1);

    result.session = 103;
    runtime_complete_result(&services, &epochs, &result);
    expect_events("S0T2D2");
    assert(!peers.occupied);

    attach(2, 5, 104);
    result.session = 104;
    result.service_action = 'K';
    runtime_complete_result(&services, &epochs, &result);
    expect_events("S0D2");
    assert(!peers.occupied);
}

/* Successful control delivery leaves the transfer attached. Ordinary mail
 * and account effects must not run, even with a matching requester. */
static void accepted_control_reply(void) {
    Connection *owner = attach(2, 5, 105);
    const uint32_t before = epochs.latest[5];
    memset(&result, 0, sizeof(result));
    result.slot = 2;
    result.session = 105;
    result.zcontrol = 1;
    result.mail_delivery = 5;
    result.account_user = 5;
    result.account_epoch = 11;
    transport_ok = 1;

    runtime_complete_result(&services, &epochs, &result);
    expect_events("S0T2");
    assert(peers.occupied == 1 && runtime_peer_transport_matches(owner, 105));
    assert(owner->app.core.user == 5 && owner->app.core.user_epoch == 10);
    assert(epochs.latest[5] == before);
    runtime_peers_release(owner);
}

int main(void) {
    assert(runtime_peers_init(&peers, 5));
    single_account_changes();
    committed_changes();
    late_changes();
    pending_login();
    detached_requester();
    ssh_completions();
    transfer_completions();
    accepted_control_reply();
    puts("PASS runtime completion: service order, stale login, SSH and transfer ownership");
    runtime_peers_dispose(&peers);
    puts("PASS runtime effects: mail order, chat removal, password owner and late epochs");
    return 0;
}
