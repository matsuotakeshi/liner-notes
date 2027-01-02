/* Exercise runtime helper ownership without spawning a child or opening a socket.
 * Use the real drain clock. Observe the sequence at each external interface. */
#include "runtime_transfer.h"
#include <assert.h>
#include <limits.h>
#include <string.h>

struct ZHost {
    int live;
};
static ZHost helper;
static Session session;
static Terminal terminal;
static BoardResult reply;
static RuntimeTransfer transfer;
static int launch_ok, source_ok, write_ok, pump_result, report, answer_ok;
static int finished;
static char trace[80];
static size_t count;

static void event(char token) {
    assert(count + 1 < sizeof(trace));
    trace[count++] = token;
    trace[count] = 0;
}

static void expect(const char *sequence) {
    assert(!strcmp(trace, sequence));
    count = 0;
    trace[0] = 0;
}

SessionTransferOwner session_transfer_owner(const Session *s) {
    assert(s == &session);
    return (SessionTransferOwner){91, 3, s->core.user_epoch};
}

ZHost *zhost_start(const char *path, int mode, unsigned id, const char *user, const char *text,
                   unsigned port, uint64_t now, unsigned protocol) {
    assert(!helper.live && !strcmp(path, "helper") && !strcmp(user, "owner"));
    assert(mode == session.connection.zmodem_receive);
    assert(port == 23 && now == 1000 && protocol == 2);
    if (zhost_personal_transfer(mode)) {
        assert(id == 73 && !strcmp(text, "91:abcde"));
    } else {
        assert(id == 42 && !strcmp(text, "abcdefg"));
    }
    event('L');
    helper.live = launch_ok;
    return helper.live ? &helper : NULL;
}

void zhost_stop(ZHost *host) {
    if (host) {
        assert(host == &helper && helper.live);
        helper.live = 0;
        event('X');
    }
}

ZHostReceipt zhost_receipt(const ZHost *host) {
    assert(host == (helper.live ? &helper : NULL));
    event('R');
    return host ? (ZHostReceipt){17, 42, 1} : (ZHostReceipt){0};
}

const char *session_personal_source(const Session *s, SessionTransferOwner owner, size_t *size) {
    assert(s == &session && owner.epoch == 7);
    *size = 3;
    event('S');
    return "a\0b";
}

int zhost_personal_source(ZHost *host, const char *data, size_t size) {
    assert(host == &helper && helper.live && size == 3 && !memcmp(data, "a\0b", 3));
    event('C');
    return source_ok;
}

const char *zhost_personal_payload(ZHost *host, size_t *size) {
    assert(host == &helper && helper.live);
    event('P');
    *size = 3;
    return "a\0b";
}

int session_personal_received(Session *s, SessionTransferOwner owner, const char *data,
                              size_t size) {
    assert(s == &session && owner.session == 91 && owner.user == 3 && owner.epoch == 7);
    assert(helper.live && size == 3 && !memcmp(data, "a\0b", 3));
    event('A');
    return owner.epoch == s->core.user_epoch;
}

static int sink(void *context, const unsigned char *data, size_t size) {
    assert(context == &session && size == 2 && !memcmp(data, "ok", 2));
    event('W');
    return write_ok;
}

int zhost_pump(ZHost *host, ByteSink write, void *context, uint64_t now) {
    assert(host == &helper && helper.live && now == 1200);
    assert(write == sink && context == &session);
    event('M');
    return pump_result;
}

int zhost_progress(ZHost *host, uint64_t *bytes, uint64_t *total) {
    assert(host == &helper && helper.live);
    *bytes = 3;
    *total = 4;
    return report;
}

int session_notice(const Session *s, SessionNotice notice, unsigned percent, uint64_t bytes,
                   uint64_t total, char *text, size_t size) {
    assert(s == &session && notice == SESSION_NOTICE_PROGRESS);
    assert(bytes == 3 && total == 4 && percent == 75 && size >= 3);
    event('N');
    memcpy(text, "ok", 3);
    return 1;
}

void terminal_set_binary(Terminal *t, int binary) {
    assert(t == &terminal && !binary);
    event('T');
}

void session_zmodem_finish(Session *s, int success, unsigned id, uint64_t size, int recovery) {
    assert(!helper.live && s == &session);
    assert(id == (launch_ok && source_ok ? 42u : 0u));
    assert(size == (id ? 17u : 0u) && recovery == (id != 0));
    finished = success;
    event('F');
}

void session_transfer_receipt(Session *s, uint32_t id) {
    assert(s == &session && id == 9);
    event('D');
}

int zhost_answer(ZHost *host, const char *text) {
    assert(host == &helper && helper.live && text == reply.text);
    event('B');
    return answer_ok;
}

static RuntimeTransferLauncher make_launcher(int next) {
    return (RuntimeTransferLauncher){.helper = "helper", .port = 23, .next_generation = next};
}

static RuntimeTransferStep ensure(RuntimeTransferLauncher *launcher) {
    return runtime_transfer_ensure(&transfer, &session, launcher, 1000);
}

static int start(int mode) {
    assert(!transfer.host && !transfer.drain.finished);
    finished = -1;
    session.core.user_epoch = 7;
    session.connection.zmodem_receive = mode;
    RuntimeTransferLauncher launcher = make_launcher(73);
    RuntimeTransferStep step = ensure(&launcher);
    assert(launcher.next_generation == 74 && transfer.generation == 73);
    assert(step == RUNTIME_TRANSFER_READY || step == RUNTIME_TRANSFER_DRAINING);
    return step == RUNTIME_TRANSFER_READY;
}

static RuntimeTransferStep pump(int result) {
    pump_result = result;
    return runtime_transfer_pump(&transfer, &session, sink, &session, 1200);
}

static int drain(uint64_t now, int discarded) {
    return runtime_transfer_drain(&transfer, &session, &terminal, now, discarded);
}

/* The last progress write precedes the receipt snapshot and helper release.
 * Reuse the same state to catch stale delivery after a failed launch. */
static void normal_and_failed_launch(void) {
    assert(start(VAULT_DOWNLOAD));
    assert(pump(0) == RUNTIME_TRANSFER_READY);
    report = 1;
    assert(pump(1) == RUNTIME_TRANSFER_DRAINING);
    expect("LMMNWRX");
    assert(drain(1699, 0) && finished == -1);
    assert(drain(1700, 0) && finished == 1);
    expect("TF");
    report = 0;

    launch_ok = 0;
    assert(!start(VAULT_DOWNLOAD));
    assert(drain(1500, 0) && finished == 0);
    expect("LRTF");
    launch_ok = 1;
    source_ok = 0;
    assert(!start(ZHOST_SEND_BINARY));
    assert(drain(1500, 0) && finished == 0);
    expect("LSCXRTF");
    source_ok = 1;
}

static void personal_receive(int mode, int change_owner) {
    assert(start(mode));
    assert(pump(1) == RUNTIME_TRANSFER_DRAINING);
    assert(drain(1700, 1) && drain(2199, 0));
    assert(finished == -1 && helper.live);
    expect("LMR");
    if (change_owner) {
        session.core.user_epoch++;
    }
    assert(drain(2200, 0) && finished == !change_owner);
    expect("TPAXF");
}

static void failed_transfer(void) {
    assert(start(ZHOST_RECEIVE_PERSONAL));
    assert(pump(-1) == RUNTIME_TRANSFER_DRAINING);
    assert(drain(1700, 0) && finished == 0);
    expect("LMRXTF");

    assert(start(VAULT_UPLOAD));
    report = 1;
    write_ok = 0;
    assert(pump(1) == RUNTIME_TRANSFER_DISCONNECT);
    assert(!transfer.drain.finished && finished == -1);
    runtime_transfer_stop(&transfer);
    expect("LMNWX");
    report = 0;
    write_ok = 1;
}

/* Reuse a slot after a failed launch at the end of the generation range.
 * A delayed reply must not reach the new helper or publish a receipt. */
static void last_generation(void) {
    session.connection.zmodem_receive = VAULT_DOWNLOAD;
    RuntimeTransferLauncher launcher = make_launcher(INT_MAX - 2);
    launch_ok = 0;
    assert(ensure(&launcher) == RUNTIME_TRANSFER_DRAINING &&
           launcher.next_generation == INT_MAX - 1);
    assert(transfer.generation == INT_MAX - 2);
    assert(drain(1500, 0) && finished == 0);
    expect("LRTF");

    launch_ok = 1;
    assert(ensure(&launcher) == RUNTIME_TRANSFER_READY && launcher.next_generation == INT_MAX);
    /* Later passes must keep this helper usable despite exhaustion. */
    assert(pump(0) == RUNTIME_TRANSFER_READY);
    assert(ensure(&launcher) == RUNTIME_TRANSFER_READY && launcher.next_generation == INT_MAX);
    assert(transfer.generation == INT_MAX - 1);
    reply.feedback.downloaded_file = 9;
    reply.zcontrol = INT_MAX - 2;
    assert(runtime_transfer_reply(&transfer, &session, &reply));
    expect("LM");
    reply.zcontrol = INT_MAX - 1;
    assert(runtime_transfer_reply(&transfer, &session, &reply));
    runtime_transfer_stop(&transfer);
    expect("DBX");

    assert(ensure(&launcher) == RUNTIME_TRANSFER_DISCONNECT && launcher.next_generation == INT_MAX);
    assert(!transfer.host && !transfer.drain.finished && transfer.generation == INT_MAX - 1);
    expect("");
}

/* Different slots use the same series. A failed attempt in the first slot
 * cannot make its delayed reply eligible for delivery to the second. */
static void shared_generation(void) {
    RuntimeTransfer first = {0};
    RuntimeTransferLauncher launcher = make_launcher(1);
    session.connection.zmodem_receive = VAULT_DOWNLOAD;
    launch_ok = 0;
    assert(runtime_transfer_ensure(&first, &session, &launcher, 1000) == RUNTIME_TRANSFER_DRAINING);
    assert(!first.host && first.generation == 1 && launcher.next_generation == 2);
    expect("LR");

    launch_ok = 1;
    assert(ensure(&launcher) == RUNTIME_TRANSFER_READY);
    assert(transfer.generation == 2 && launcher.next_generation == 3);
    reply.zcontrol = first.generation;
    reply.feedback.downloaded_file = 9;
    assert(runtime_transfer_reply(&transfer, &session, &reply));
    assert(ensure(&launcher) == RUNTIME_TRANSFER_READY && launcher.next_generation == 3);
    runtime_transfer_stop(&transfer);
    expect("LX");
}

static void control_reply(void) {
    assert(start(VAULT_DOWNLOAD));
    reply.feedback.downloaded_file = 9;
    reply.zcontrol = 72;
    reply.revoked = 1;
    assert(runtime_transfer_reply(&transfer, &session, &reply));
    expect("L");
    reply.zcontrol = 73;
    reply.revoked = 0;
    assert(runtime_transfer_reply(&transfer, &session, &reply));
    expect("DB");
    reply.feedback.failed = 1;
    assert(runtime_transfer_reply(&transfer, &session, &reply));
    expect("B");
    reply.feedback.failed = 0;
    answer_ok = 0;
    assert(!runtime_transfer_reply(&transfer, &session, &reply));
    expect("DB");
    runtime_transfer_stop(&transfer);
    assert(runtime_transfer_reply(&transfer, &session, &reply));
    expect("X");

    assert(start(VAULT_DOWNLOAD));
    reply.revoked = 1;
    assert(!runtime_transfer_reply(&transfer, &session, &reply));
    runtime_transfer_stop(&transfer);
    expect("LX");
}

static void disconnect_during_drain(void) {
    assert(start(ZHOST_RECEIVE_BINARY));
    assert(pump(1) == RUNTIME_TRANSFER_DRAINING);
    assert(!drain(3201, 1) && finished == -1);
    runtime_transfer_stop(&transfer);
    runtime_transfer_stop(&transfer);
    expect("LMRX");
}

/* Keep personal receive and send distinct, including unsupported mode numbers. */
static void personal_modes(void) {
    for (int mode = -1; mode <= ZHOST_SEND_BINARY + 1; mode++) {
        int receive = mode == ZHOST_RECEIVE_PERSONAL || mode == ZHOST_RECEIVE_BINARY;
        assert(zhost_personal_receive(mode) == receive);
        assert(zhost_personal_transfer(mode) == (receive || mode == ZHOST_SEND_BINARY));
    }
    assert(!zhost_personal_receive(INT_MIN) && !zhost_personal_transfer(INT_MAX));
}

int main(void) {
    personal_modes();
    memcpy(session.core.username, "owner", sizeof("owner"));
    memcpy(session.connection.zmodem_text, "abcdefg", sizeof("abcdefg"));
    session.connection.zmodem_id = 42;
    session.connection.zmodem_protocol = 2;
    launch_ok = source_ok = write_ok = answer_ok = 1;
    normal_and_failed_launch();
    personal_receive(ZHOST_RECEIVE_PERSONAL, 0);
    personal_receive(ZHOST_RECEIVE_BINARY, 1);
    failed_transfer();
    last_generation();
    shared_generation();
    control_reply();
    disconnect_during_drain();
    return 0;
}
