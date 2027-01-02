#define _POSIX_C_SOURCE 200809L
#include "zmodem_host.h"
#include "app_limits.h"
#include <assert.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>

/* Fail the second channel after opening a real pair. Check both ends before
 * any other descriptor can be assigned their numbers. */
static int fail_control;
static int first_pair[2];
static int fixture_socketpair(int domain, int type, int protocol, int pair[2]) {
    if (fail_control && --fail_control == 0) {
        errno = EMFILE;
        return -1;
    }
    int result = socketpair(domain, type, protocol, pair);
    if (fail_control && !result) {
        memcpy(first_pair, pair, sizeof(first_pair));
    }
    return result;
}

/* Exercise the real child startup with one failed descriptor operation. */
static int reject_stderr;
static int fixture_dup2(int oldfd, int newfd) {
    if (reject_stderr && newfd == STDERR_FILENO) {
        errno = EBADF;
        return -1;
    }
    return dup2(oldfd, newfd);
}
/* FreeBSD headers normalize this macro after choosing their API namespace. */
#undef _POSIX_C_SOURCE
#define socketpair fixture_socketpair
#define dup2 fixture_dup2
#include "../src/zmodem_host.c"
#undef dup2
#undef socketpair

/* A private transfer may span several requests. Do not advance while a
 * response is pending, and terminate once, even for an empty snapshot. */
static void personal_frames(void) {
    char payload[501];
    char bytes[501] = {0};
    bytes[499] = (char)0xff;
    bytes[500] = (char)0x8a;
    ZHost h = {.payload = payload, .personal = ZHOST_SEND_BINARY};
    assert(zhost_personal_source(&h, bytes, sizeof(bytes)));
    assert(personal_next(&h) && h.sent == 500 && h.answer_size == 1006);
    assert(!memcmp(h.answer, "DATA 00", 7) && !memcmp(h.answer + 1003, "ff\n", 3));
    assert(!personal_next(&h) && h.sent == 500);
    h.answer_size = 0;
    assert(personal_next(&h) && h.sent == 501 && h.answer_size == 8);
    assert(!memcmp(h.answer, "DATA 8a\n", 8));
    h.answer_size = 0;
    assert(personal_next(&h) && h.answer_size == 4 && !memcmp(h.answer, "END\n", 4));
    h.answer_size = 0;
    assert(!personal_next(&h));

    h = (ZHost){.payload = payload, .personal = ZHOST_SEND_BINARY};
    assert(zhost_personal_source(&h, bytes, 0));
    assert(personal_next(&h) && h.answer_size == 4 && !memcmp(h.answer, "END\n", 4));
    h.answer_size = 0;
    assert(!personal_next(&h));
}

/* Reject malformed digits without losing an already decoded prefix. Only
 * binary receipts may contain an embedded zero. */
static void personal_digits(void) {
    char payload[4];
    ZHost h = {.payload = payload, .personal = ZHOST_RECEIVE_PERSONAL};
    memcpy(h.command, "PFILE ff00", 10);
    h.command_size = 10;
    assert(!personal_chunk(&h) && h.personal_size == 1 && (unsigned char)payload[0] == 255);
    h.personal_size = 0;
    h.personal = ZHOST_RECEIVE_BINARY;
    assert(personal_chunk(&h) && h.personal_size == 2 && !payload[1]);
    h.command[9] = 'A';
    assert(!personal_chunk(&h) && h.personal_size == 3 && (unsigned char)payload[2] == 255);
    h.command_size--;
    assert(!personal_chunk(&h) && h.personal_size == 3);
}

static uint64_t now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
static int sink(void *c, const unsigned char *data, size_t size) {
    (void)c;
    (void)data;
    (void)size;
    return 1;
}
static void personal(const char *path, const char *body, int expected) {
    FILE *file = fopen(path, "w");
    assert(file);
    assert(fputs("#!/bin/sh\n", file) >= 0 && fputs(body, file) >= 0 && !fclose(file));
    ZHost *host = zhost_start(path, ZHOST_RECEIVE_PERSONAL, 111, "alice", "", 1, now(), 0);
    assert(host);
    int done = 0;
    uint64_t limit = now() + 5000;
    while (!done && now() < limit) {
        done = zhost_pump(host, sink, NULL, now());
        struct timespec pause = {0, 10000000};
        nanosleep(&pause, NULL);
    }
    assert(done == expected);
    if (done == 1) {
        size_t size;
        const char *payload = zhost_personal_payload(host, &size);
        assert(payload && size == 3 && !memcmp(payload, "a\r\n", size));
    } else {
        size_t size;
        assert(!zhost_personal_payload(host, &size));
    }
    zhost_stop(host);
    while (zhost_pending() && now() < limit) {
        zhost_reap(now());
    }
    assert(!zhost_pending());
}
static void wait_for_helper(ZHost *host) {
    pid_t child;
    do {
        child = waitpid(host->pid, &host->status, 0);
    } while (child < 0 && errno == EINTR);
    assert(child == host->pid);
    host->exited = 1;
}
/* A helper can exit with multiple unread records in its control socket.
 * Reap it before pumping to exercise that ordering without a scheduling race. */
static void queued_receipt(const char *path, const char *last, int exit_code, int expected,
                           int recovery) {
    FILE *script = fopen(path, "w");
    assert(script);
    assert(fprintf(script, "#!/bin/sh\nprintf 'PROGRESS 2147483648 4294967296\\n%s' >&3\nexit %d\n",
                   last, exit_code) > 0);
    assert(!fclose(script));
    ZHost *host = zhost_start(path, 1, 0, "alice", "", 1, now(), 0);
    assert(host);
    wait_for_helper(host);
    assert(zhost_pump(host, sink, NULL, now()) == 0);
    uint64_t bytes, total;
    assert(zhost_progress(host, &bytes, &total));
    assert(bytes == UINT64_C(2147483648) && total == UINT64_C(4294967296));
    assert(zhost_pump(host, sink, NULL, now()) == expected);
    ZHostReceipt receipt = zhost_receipt(host);
    assert(receipt.recovery == recovery);
    if (expected == 1) {
        assert(receipt.id == 41 && receipt.size == UINT64_C(4294967296));
    }
    zhost_stop(host);
    assert(!zhost_pending());
}
static void control_chunks(void) {
    int ctl[2], wire[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, ctl));
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, wire));
    assert(!nonblock(ctl[0]) && !nonblock(wire[0]));
    ZHost h = {0};
    h.control = ctl[0];
    h.wire = wire[0];
    h.exited = 1;
    h.started = now();
    assert(zhost_control_fd(NULL) == -1 && zhost_control_fd(&h) == ctl[0]);
    assert(write(ctl[1], "AD", 2) == 2);
    assert(!zhost_pump(&h, sink, NULL, now()) && !zhost_request(&h));
    const char next[] = "MIN\nADMIN\nBAD\001\n";
    assert(write(ctl[1], next, sizeof(next) - 1) == (ssize_t)sizeof(next) - 1);
    for (int i = 0; i < 2; i++) {
        assert(!zhost_pump(&h, sink, NULL, now()));
        assert(zhost_request(&h) && !strcmp(zhost_request(&h), "ADMIN"));
        assert(zhost_control_fd(&h) == -1);
        zhost_submitted(&h);
        assert(!zhost_pump(&h, sink, NULL, now()) && !zhost_request(&h));
        assert(zhost_answer(&h, "OK\n"));
        assert(zhost_control_fd(&h) == ctl[0]);
    }
    assert(zhost_pump(&h, sink, NULL, now()) == -1);
    close(ctl[0]);
    close(ctl[1]);
    close(wire[0]);
    close(wire[1]);
}

/* The control channel can be ahead of the wire. Reading progress does not prove success. */
static void control_order(void) {
    int wire[2], control[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, wire));
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, control));
    assert(!nonblock(wire[0]) && !nonblock(control[0]));
    ZHost h = {.wire = wire[0], .control = control[0], .exited = 1, .started = 50};
    const char records[] = "IDLE 3600\nPROGRESS 1 1\nDONE OK 7 1\n";
    assert(write(control[1], records, sizeof(records) - 1) == (ssize_t)sizeof(records) - 1);
    assert(!zhost_pump(&h, sink, NULL, 100));
    assert(h.idle == 3605000 && h.started == 50 && !h.progress && !h.done);
    assert(write(wire[1], "a", 1) == 1);
    assert(!zhost_pump(&h, sink, NULL, 200));
    uint64_t bytes, total;
    assert(h.progress && !h.done && !zhost_progress(&h, &bytes, &total));
    assert(!zhost_pump(&h, sink, NULL, 300));
    ZHostReceipt receipt = zhost_receipt(&h);
    assert(h.done == 1 && receipt.id == 7 && receipt.size == 1 && h.started == 200);
    assert(zhost_progress(&h, &bytes, &total) && bytes == 1 && total == 1);
    assert(!zhost_progress(&h, &bytes, &total));
    assert(!close(wire[1]));
    assert(zhost_pump(&h, sink, NULL, 400) == 1);
    close(wire[0]);
    close(control[0]);
    close(control[1]);
}

static void control_limits(void) {
    static const char *const rejected[] = {"IDLE 0\n",
                                           "IDLE 3601\n",
                                           "IDLE 1 extra\n",
                                           "PROGRESS 2 1\n",
                                           "PROGRESS 0 17179869185\n",
                                           "PROGRESS 0 1 extra\n",
                                           "PFILE 61\n",
                                           "NEXT\n"};
    int wire[2], control[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, wire));
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, control));
    assert(!nonblock(wire[0]) && !nonblock(control[0]));
    for (size_t i = 0; i < sizeof(rejected) / sizeof(rejected[0]); i++) {
        ZHost h = {.wire = wire[0], .control = control[0], .exited = 1};
        size_t size = strlen(rejected[i]);
        assert(write(control[1], rejected[i], size) == (ssize_t)size);
        assert(zhost_pump(&h, sink, NULL, 1) == -1);
        assert(!h.done && !h.waiting && !h.progress);
    }
    close(wire[0]);
    close(wire[1]);
    close(control[0]);
    close(control[1]);
}

/* Verify the executable's arguments at the process boundary, including protocol prefixes. */
static void helper_arguments(const char *path) {
    static const struct {
        int mode;
        unsigned protocol;
        const char *action;
    } cases[] = {{0, 0, "send"},
                 {10, 0, "batch-mail"},
                 {12, 0, "receive-mail-many-resume"},
                 {3, 1, "x-receive-in"},
                 {0, 7, "k-send"}};
    FILE *file = fopen(path, "w");
    assert(file);
    assert(fputs("#!/bin/sh\n"
                 "[ \"$#\" = 5 ] && [ \"$1\" = \"$4\" ] && [ \"$2\" = 42 ] && "
                 "[ \"$3\" = alice ] && [ \"$5\" = 1234 ] || exit 1\n",
                 file) >= 0);
    assert(!fclose(file));
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        ZHost *h = zhost_start(path, cases[i].mode, 42, "alice", cases[i].action, 1234, now(),
                               cases[i].protocol);
        assert(h);
        wait_for_helper(h);
        assert(WIFEXITED(h->status) && !WEXITSTATUS(h->status));
        zhost_stop(h);
        assert(!zhost_pending());
    }
}

static void wait_for_slots(void) {
    uint64_t limit = now() + 5000;
    while (zhost_pending() && now() < limit) {
        zhost_reap(now());
        struct timespec pause = {0, 10000000};
        nanosleep(&pause, NULL);
    }
    assert(!zhost_pending());
}

static void failed_control_channel(const char *path) {
    first_pair[0] = first_pair[1] = -1;
    fail_control = 2;
    assert(!zhost_start(path, VAULT_UPLOAD, 0, "alice", "", 1, now(), 0));
    assert(!fail_control && !zhost_pending());
    for (int i = 0; i < 2; i++) {
        assert(first_pair[i] >= 0);
        assert(fcntl(first_pair[i], F_GETFD) == -1 && errno == EBADF);
    }
}

/* Input backpressure and snapshot lifetime must not depend on helper timing. */
static void host_buffers(void) {
    char storage[3];
    char data[] = {'a', 0, 'b'};
    ZHost h = {.personal = ZHOST_SEND_BINARY, .payload = storage};
    assert(!zhost_personal_source(&h, data, ZHOST_PERSONAL_MAX + 1u));
    assert(zhost_personal_source(&h, data, sizeof(data)));
    data[0] = 'z';
    assert(!zhost_personal_source(&h, data, sizeof(data)));
    assert(!memcmp(storage, "a\0b", sizeof(data)));
    size_t size;
    assert(!zhost_personal_payload(&h, &size) && size == sizeof(data));
    for (size_t i = 0; i < sizeof(h.input); i++) {
        assert(zhost_room(&h) && zhost_input(&h, (unsigned char)i));
    }
    assert(h.input_size == sizeof(h.input));
    assert(!zhost_room(&h));
    for (size_t i = 0; i < h.input_size; i++) {
        assert(h.input[i] == (unsigned char)i);
    }
    /* Give the optimizer an exact boundary for the independent refusal case. */
    h.input_size = sizeof(h.input);
    assert(!zhost_input(&h, 0));
    assert(h.input_size == sizeof(h.input));
}

static void transfer_capacity(const char *path) {
    for (int round = 0; round < 2; round++) {
        ZHost *hosts[ZMODEM_MAX];
        for (int i = 0; i < ZMODEM_MAX; i++) {
            hosts[i] = zhost_start(path, 1, 0, "alice", "", 1, now(), 0);
            assert(hosts[i]);
        }
        assert(!zhost_start(path, 1, 0, "alice", "", 1, now(), 0));
        for (int i = 0; i < ZMODEM_MAX; i++) {
            zhost_stop(hosts[i]);
        }
        wait_for_slots();
    }
}

/* The terminal may resume after the helper and its control buffer are gone. */
static void saved_receipts(void) {
    static const struct {
        const char *command;
        unsigned id;
        uint64_t bytes;
        int recovery;
    } cases[] = {
        {"DONE OK 0 0", 0, 0, 0},          {"DONE OK 27 4294967297", 27, UINT64_C(4294967297), 0},
        {"DONE RECOVER partial", 0, 0, 1}, {"DONE FAIL NO_PENDING", 0, 0, 2},
        {"DONE FAIL MISMATCH", 0, 0, 3},   {"DONE FAIL RECEIVER", 0, 0, 4},
        {"DONE FAIL TIMEOUT", 0, 0, 5},    {"DONE FAIL OTHER", 0, 0, 0},
        {"DONE FAIL TIMEOUT ", 0, 0, 0},   {"DONE FAIL mismatch", 0, 0, 0},
        {"DONE FAIL ", 0, 0, 0},           {"DONE RECOVER ", 0, 0, 1},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        ZHost host = {0};
        strcpy(host.command, cases[i].command);
        assert(accept_receipt(&host));
        assert(host.done == (i < 2 ? 1 : -1));
        ZHostReceipt receipt = zhost_receipt(&host);
        memset(&host, 0, sizeof(host));
        assert(receipt.id == cases[i].id);
        assert(receipt.size == cases[i].bytes);
        assert(receipt.recovery == cases[i].recovery);
    }
    ZHostReceipt missing = zhost_receipt(NULL);
    assert(!missing.id && !missing.size && !missing.recovery);
}

static void large_receipt(const char *path) {
    FILE *f = fopen(path, "w");
    assert(f);
    assert(fputs("#!/bin/sh\nprintf 'DONE OK 16 17179869184\\n' >&3\n", f) >= 0);
    assert(!fclose(f));
    ZHost *h = zhost_start(path, 10, 1, "alice", "", 1, now(), 0);
    assert(h);
    int done = 0;
    uint64_t limit = now() + 5000;
    while (!done && now() < limit) {
        done = zhost_pump(h, sink, NULL, now());
        struct timespec pause = {0, 10000000};
        nanosleep(&pause, NULL);
    }
    assert(done == 1);
    ZHostReceipt receipt = zhost_receipt(h);
    assert(receipt.id == 16 && receipt.size == UINT64_C(17179869184) && !receipt.recovery);
    zhost_stop(h);
    puts("PASS: 16GiB receipt preserved across helper control channel");
}

static void watchdog(const char *path) {
    FILE *f = fopen(path, "w");
    assert(f);
    assert(fputs("#!/bin/sh\nexec sleep 30\n", f) >= 0);
    assert(!fclose(f));
    ZHost *h = zhost_start(path, 1, 0, "alice", "", 1, 0, 0);
    assert(h);
    assert(zhost_input(h, 'a'));
    assert(zhost_pump(h, sink, NULL, 500000) == 0);
    assert(zhost_input(h, 'b'));
    assert(zhost_pump(h, sink, NULL, 1000000) == 0);
    assert(zhost_pump(h, sink, NULL, 1600001) == -1);
    assert(zhost_receipt(h).recovery == 5);
    zhost_stop(h);
    wait_for_slots();
    puts(
        "PASS: host watchdog permits continuing activity beyond ten minutes and terminates an idle helper");
}

static void protocol_actions(void) {
    static const char *const expected[] = {
        "send", "x-send", "y-send", "g-send", "m-send", "t-send", "s-send", "k-send",
    };
    char text[64];
    for (unsigned i = 0; i < sizeof(expected) / sizeof(*expected); i++) {
        assert(!strcmp(helper_action(VAULT_DOWNLOAD, i, text, sizeof(text)), expected[i]));
    }
    assert(!strcmp(helper_action(MAIL_RESUME_BATCH, 0, text, 0), "receive-mail-many-resume"));
    for (size_t capacity = 0; capacity <= sizeof(text); capacity++) {
        const char *value = helper_action(VAULT_DOWNLOAD, 1, text, capacity);
        assert(capacity <= strlen("x-send") ? !value : value && !strcmp(value, "x-send"));
    }
    assert(!helper_action(VAULT_DOWNLOAD, 8, text, sizeof(text)));
    assert(!helper_action(VAULT_DOWNLOAD, UINT32_MAX, text, sizeof(text)));
}

int main(void) {
    protocol_actions();
    saved_receipts();
    personal_frames();
    personal_digits();
    control_chunks();
    control_order();
    control_limits();
    char path[] = "/tmp/liner-zhost-XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0);
    const char code[] = "#!/bin/sh\nexec sleep 30\n";
    assert(write(fd, code, sizeof(code) - 1) == sizeof(code) - 1);
    assert(!fchmod(fd, 0700));
    close(fd);
    host_buffers();
    failed_control_channel(path);
    transfer_capacity(path);
    helper_arguments(path);
    puts("PASS: helper arguments, control limits and delayed progress until wire drain");
    queued_receipt(path, "DONE OK 41 4294967296\\n", 0, 1, 0);
    queued_receipt(path, "DONE FAIL TIMEOUT\\n", 0, -1, 5);
    queued_receipt(path, "ADMIN\\n", 0, -1, 0);
    queued_receipt(path, "", 0, -1, 0);
    queued_receipt(path, "DONE OK 41 4294967296", 0, -1, 0);
    queued_receipt(path, "DONE OK 41 4294967296\\n", 1, -1, 0);
    puts(
        "PASS: queued progress and final receipt after helper exit, missing receipts and unsuccessful exit");
    large_receipt(path);
    watchdog(path);
    const char valid[] = "printf 'PFILE 610d0a\\nDONE OK 0 3\\n' >&3\n";
    reject_stderr = 1;
    personal(path, valid, -1);
    reject_stderr = 0;
    personal(path, valid, 1);
    personal(path, "printf 'NEXT\\n' >&3\n", -1);
    assert(!zhost_start(path, ZHOST_RECEIVE_BINARY, 111, "alice", "", 1, now(), 2));
    assert(!zhost_start(path, ZHOST_SEND_BINARY, 111, "alice", "", 1, now(), 1));
    personal(path, "printf 'PFILE 610d0a\\nDONE OK 0 2\\n' >&3\n", -1);
    personal(path, "printf 'PFILE 61000a\\nDONE OK 0 3\\n' >&3\n", -1);
    personal(path, "printf 'PFILE 610d0a\\nDONE OK 0 3\\nPFILE 62\\n' >&3\n", -1);
    personal(path, "printf 'PFILE 610d0a\\nDONE OK 0 3\\n' >&3\nexit 1\n", -1);
    personal(path, "printf 'FILE 1\\n' >&3\n", -1);
    assert(!unlink(path));
    puts(
        "PASS: 24 concurrent ZMODEM children, twenty-fifth refused, all reaped and slots reusable");
    return 0;
}
