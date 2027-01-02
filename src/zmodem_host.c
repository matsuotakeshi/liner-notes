#define _POSIX_C_SOURCE 200809L
#include "runtime_limits.h"
#include "zmodem_host.h"
#include "transfer_protocol.h"
#include <inttypes.h>
#include "app_limits.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#ifdef _WIN32
struct ZHost {
    int unused;
};
int zhost_pending(void) {
    return 0;
}
int zhost_control_fd(const ZHost *h) {
    (void)h;
    return -1;
}
int zhost_supported(const char *p) {
    (void)p;
    return 0;
}
ZHost *zhost_start(const char *p, int r, unsigned i, const char *u, const char *t, unsigned port,
                   uint64_t n, unsigned protocol) {
    (void)protocol;
    (void)p;
    (void)r;
    (void)i;
    (void)u;
    (void)t;
    (void)port;
    (void)n;
    return NULL;
}
int zhost_room(ZHost *h) {
    (void)h;
    return 0;
}
int zhost_input(ZHost *h, unsigned char b) {
    (void)h;
    (void)b;
    return 0;
}
int zhost_pump(ZHost *h, int (*w)(void *, const unsigned char *, size_t), void *c, uint64_t n) {
    (void)h;
    (void)w;
    (void)c;
    (void)n;
    return -1;
}
const char *zhost_request(ZHost *h) {
    (void)h;
    return NULL;
}
void zhost_submitted(ZHost *h) {
    (void)h;
}
int zhost_answer(ZHost *h, const char *s) {
    (void)h;
    (void)s;
    return 0;
}
ZHostReceipt zhost_receipt(const ZHost *host) {
    (void)host;
    return (ZHostReceipt){0};
}
void zhost_stop(ZHost *h) {
    (void)h;
}
void zhost_reap(uint64_t n) {
    (void)n;
}
int zhost_personal_source(ZHost *h, const char *p, size_t n) {
    (void)h;
    (void)p;
    (void)n;
    return 0;
}
const char *zhost_personal_payload(ZHost *h, size_t *size) {
    (void)h;
    *size = 0;
    return NULL;
}
int zhost_progress(ZHost *h, uint64_t *b, uint64_t *t) {
    (void)h;
    (void)b;
    (void)t;
    return 0;
}
#else
#include "hex_lower.h"
#include <unistd.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <openssl/crypto.h>
struct ZHost {
    int personal, control_eof, personal_ok;
    size_t personal_size, sent;
    char *payload;
    int source_ready, source_end;
    int progress, wire_drained;
    uint64_t progress_bytes, progress_total, idle;
    pid_t pid;
    int wire, control, waiting, done, eof, exited, status;
    uint64_t started;
    ZHostReceipt receipt;
    unsigned char input[8192];
    size_t input_size;
    char buffered[1100];
    size_t cursor, available;
    char command[1100], answer[4096];
    size_t command_size, answer_size;
};
static struct {
    pid_t pid;
    uint64_t at;
} retired[ZMODEM_MAX];
static unsigned active;
int zhost_pending(void) {
    return active != 0;
}
int zhost_control_fd(const ZHost *h) {
    if (!h || h->waiting || h->control_eof || (h->done && !h->personal)) {
        return -1;
    }
    return h->control;
}
static uint64_t clock_now;
static int nonblock(int fd) {
    int f = fcntl(fd, F_GETFL);
    return f < 0 || fcntl(fd, F_SETFL, f | O_NONBLOCK) < 0;
}
static int again(void) {
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}
int zhost_supported(const char *path) {
    return path && path[0] == '/' && access(path, X_OK) == 0;
}
void zhost_reap(uint64_t now) {
    clock_now = now;
    for (int i = 0; i < ZMODEM_MAX; i++) {
        pid_t child = retired[i].pid;
        if (!child) {
            continue;
        }
        int status;
        pid_t result = waitpid(child, &status, WNOHANG);
        if (result == child || (result < 0 && errno == ECHILD)) {
            retired[i].pid = 0;
            if (active) {
                active--;
            }
        } else if (now - retired[i].at > 2000) {
            kill(-child, SIGKILL);
        }
    }
}

typedef struct {
    int wire;
    int control;
} HelperChannels;

/* A failed duplication can leave either endpoint absent. */
static void close_channels(int wire, int control) {
    if (wire >= 0) {
        close(wire);
    }
    if (control >= 0) {
        close(control);
    }
}

/* Keep both child endpoints above stdio and descriptor 3, even with closed standard streams.
 * On failure neither the host nor the caller owns an open descriptor. */
static int open_channels(ZHost *h, HelperChannels *child) {
    int wire[2], control[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, wire)) {
        return 0;
    }
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, control)) {
        close(wire[0]);
        close(wire[1]);
        return 0;
    }
    child->wire = fcntl(wire[1], F_DUPFD, 4);
    child->control = fcntl(control[1], F_DUPFD, 4);
    close_channels(wire[1], control[1]);
    if (child->wire < 0 || child->control < 0) {
        close_channels(child->wire, child->control);
        close_channels(wire[0], control[0]);
        return 0;
    }
    h->wire = wire[0];
    h->control = control[0];
    return 1;
}

/* Match the action argument of scripts/zmodem_host.py. Protocol zero has no prefix. */
static const char *helper_action(int mode, unsigned protocol, char *buffer, size_t capacity) {
    static const char *const actions[] = {
        [VAULT_DOWNLOAD] = "send",
        [VAULT_UPLOAD] = "receive",
        [VAULT_SEND_BATCH] = "batch",
        [VAULT_UPLOAD_IN] = "receive-in",
        [MAIL_UPLOAD] = "receive-mail",
        [MAIL_DOWNLOAD] = "send-mail",
        [VAULT_UPLOAD_BATCH] = "receive-many",
        [VAULT_RESUME] = "receive-resume",
        [MAIL_RESUME] = "receive-mail-resume",
        [VAULT_RESUME_BATCH] = "receive-many-resume",
        [MAIL_SEND_BATCH] = "batch-mail",
        [MAIL_UPLOAD_BATCH] = "receive-mail-many",
        [MAIL_RESUME_BATCH] = "receive-mail-many-resume",
        [ZHOST_RECEIVE_PERSONAL] = "receive-pfile",
        [ZHOST_RECEIVE_BINARY] = "receive-pfile-bin",
        [ZHOST_SEND_BINARY] = "send-pfile-bin",
    };
    const char *action = "receive";
    if (mode >= 0 && (size_t)mode < sizeof(actions) / sizeof(actions[0])) {
        action = actions[mode];
    }
    const TransferProtocolLabels *labels = transfer_protocol_labels(protocol);
    if (!labels) {
        return NULL;
    }
    if (!labels->helper_prefix) {
        return action;
    }
    int length = snprintf(buffer, capacity, "%c-%s", labels->helper_prefix, action);
    return length >= 0 && (size_t)length < capacity ? buffer : NULL;
}

static void child_descriptors(HelperChannels child, long maxfd) {
    if (setpgid(0, 0) < 0 || dup2(child.wire, STDIN_FILENO) < 0 ||
        dup2(child.wire, STDOUT_FILENO) < 0 || dup2(child.control, 3) < 0) {
        _exit(126);
    }
    int nullfd = open("/dev/null", O_WRONLY);
    if (nullfd < 0 || dup2(nullfd, STDERR_FILENO) < 0) {
        _exit(126);
    }
    for (int fd = 4; fd < maxfd; fd++) {
        close(fd);
    }
}

ZHost *zhost_start(const char *helper, int receive, unsigned id, const char *user, const char *text,
                   unsigned port, uint64_t now, unsigned protocol) {
    zhost_reap(now);
    if (active >= ln_limit("TRANSFERS", ZMODEM_MAX) || !zhost_supported(helper)) {
        return NULL;
    }
    int personal = zhost_personal_transfer(receive);
    if (personal && receive != ZHOST_RECEIVE_PERSONAL && protocol != 0) {
        return NULL;
    }
    ZHost *h = calloc(1, sizeof(*h) + (personal ? ZHOST_PERSONAL_MAX + 1u : 0));
    if (!h) {
        return NULL;
    }
    if (personal) {
        h->personal = receive;
        h->payload = (char *)(h + 1);
    }
    HelperChannels child;
    if (!open_channels(h, &child)) {
        free(h);
        return NULL;
    }
    /* Prepare strings in the parent. Keep invalid protocol failure after descriptor setup. */
    char number[24], service[24], selected[48];
    snprintf(number, sizeof(number), "%u", id);
    snprintf(service, sizeof(service), "%u", port);
    const char *action = helper_action(receive, protocol, selected, sizeof(selected));
    long maxfd = sysconf(_SC_OPEN_MAX);
    pid_t pid = fork();
    if (!pid) {
        child_descriptors(child, maxfd < 0 ? 65536 : maxfd);
        if (action) {
            execl(helper, helper, action, number, user, text, service, (char *)NULL);
        }
        _exit(127);
    }
    close_channels(child.wire, child.control);
    if (pid < 0) {
        close_channels(h->wire, h->control);
        free(h);
        return NULL;
    }
    setpgid(pid, pid);
    h->pid = pid;
    h->started = now;
    active++;
    if (nonblock(h->wire) || nonblock(h->control)) {
        zhost_stop(h);
        return NULL;
    }
    return h;
}

int zhost_room(ZHost *h) {
    return h->input_size < sizeof(h->input);
}
int zhost_input(ZHost *h, unsigned char byte) {
    if (!zhost_room(h)) {
        return 0;
    }
    h->input[h->input_size++] = byte;
    return 1;
}
static int flush(int fd, void *buffer, size_t *size) {
    if (!*size) {
        return 1;
    }
    ssize_t n = write(fd, buffer, *size);
    if (n < 0) {
        return again();
    }
    if (!n) {
        return 0;
    }
    memmove(buffer, (char *)buffer + n, *size - (size_t)n);
    *size -= (size_t)n;
    return 1;
}
const char *zhost_request(ZHost *h) {
    return h->waiting == 1 ? h->command : NULL;
}
void zhost_submitted(ZHost *h) {
    h->waiting = 2;
}
int zhost_answer(ZHost *h, const char *text) {
    if (h->waiting != 2 || h->answer_size || strlen(text) >= sizeof(h->answer)) {
        return 0;
    }
    strcpy(h->answer, text);
    h->answer_size = strlen(text);
    h->waiting = 0;
    h->command_size = 0;
    return 1;
}
/* The helper can only pull successive chunks of this session's snapshot.
 * No file name, offset or member identifier is accepted from it. */
int zhost_personal_source(ZHost *h, const char *data, size_t size) {
    if (!h || h->personal != ZHOST_SEND_BINARY || h->source_ready || !data ||
        size > ZHOST_PERSONAL_MAX) {
        return 0;
    }
    memcpy(h->payload, data, size);
    h->personal_size = size;
    h->source_ready = 1;
    return 1;
}

static int personal_next(ZHost *h) {
    enum { CHUNK_BYTES = 500 };
    _Static_assert(5 + 2 * CHUNK_BYTES + 1 <= sizeof(h->answer), "personal DATA frame");
    if (h->personal != ZHOST_SEND_BINARY || !h->source_ready || h->source_end || h->answer_size) {
        return 0;
    }
    if (h->sent == h->personal_size) {
        memcpy(h->answer, "END\n", 4);
        h->answer_size = 4;
        h->source_end = 1;
    } else {
        memcpy(h->answer, "DATA ", 5);
        h->answer_size = 5;
        if (h->sent < h->personal_size) {
            size_t remaining = h->personal_size - h->sent;
            size_t count = remaining < CHUNK_BYTES ? remaining : CHUNK_BYTES;
            const unsigned char *bytes = (const unsigned char *)h->payload + h->sent;
            h->answer_size += hex_lower_encode(h->answer + h->answer_size, bytes, count);
            h->sent += count;
        }
        /* The framing newline replaces the encoder's trailing NUL. */
        h->answer[h->answer_size++] = '\n';
    }
    h->command_size = 0;
    return 1;
}
static int personal_chunk(ZHost *h) {
    size_t length = h->command_size - 6;
    if (!zhost_personal_receive(h->personal) || !length || length % 2 ||
        length / 2 > ZHOST_PERSONAL_MAX - h->personal_size) {
        return 0;
    }
    for (size_t i = 6; i < h->command_size; i += 2) {
        int byte = hex_lower_decode_byte(h->command + i);
        if (byte < 0 || (h->personal == ZHOST_RECEIVE_PERSONAL && byte == 0)) {
            return 0;
        }
        h->payload[h->personal_size++] = (char)byte;
    }
    return 1;
}

static void failed_receipt(ZHost *h) {
    h->done = -1;
    h->receipt.recovery = TRANSFER_RECOVERY_NONE;
    if (!strncmp(h->command, "DONE RECOVER ", 13)) {
        h->receipt.recovery = TRANSFER_RECOVERY_PARTIAL;
        fprintf(stderr, "ZMODEM recovery: %s\n", h->command + 13);
        return;
    }
    if (strncmp(h->command, "DONE FAIL ", 10)) {
        return;
    }
    /* The session maps these stable receipt codes to transfer messages. */
    static const struct {
        const char *name;
        int code;
    } reasons[] = {
        {"NO_PENDING", TRANSFER_RECOVERY_NO_PENDING},
        {"MISMATCH", TRANSFER_RECOVERY_MISMATCH},
        {"RECEIVER", TRANSFER_RECOVERY_RECEIVER},
        {"TIMEOUT", TRANSFER_RECOVERY_TIMEOUT},
    };
    for (size_t i = 0; i < sizeof(reasons) / sizeof(reasons[0]); i++) {
        if (!strcmp(h->command + 10, reasons[i].name)) {
            h->receipt.recovery = reasons[i].code;
            fprintf(stderr, "ZMODEM failure: %s\n", reasons[i].name);
            return;
        }
    }
}

static int accept_receipt(ZHost *h) {
    if (h->personal && strncmp(h->command, "DONE FAIL ", 10)) {
        if (h->personal == ZHOST_SEND_BINARY && (!h->source_end || h->answer_size)) {
            return 0;
        }
        h->receipt.size = h->personal_size;
        char expected[64];
        snprintf(expected, sizeof(expected), "DONE OK 0 %zu", h->personal_size);
        if (strcmp(h->command, expected)) {
            return 0;
        }
        h->command_size = 0;
        h->done = 1;
    } else if (sscanf(h->command, "DONE OK %u %" SCNu64, &h->receipt.id, &h->receipt.size) == 2) {
        h->done = 1;
    } else {
        failed_receipt(h);
    }
    return 1;
}

typedef enum { CONTROL_ERROR, CONTROL_YIELD, CONTROL_CONTINUE } ControlStep;

static ControlStep control_record(ZHost *h, uint64_t now) {
    h->command[h->command_size] = 0;
    if (!strcmp(h->command, "NEXT")) {
        if (!personal_next(h)) {
            return CONTROL_ERROR;
        }
        h->started = now;
    } else if (!strncmp(h->command, "PFILE ", 6)) {
        if (!personal_chunk(h)) {
            return CONTROL_ERROR;
        }
        h->command_size = 0;
        h->started = now;
        return CONTROL_CONTINUE;
    } else if (!strncmp(h->command, "PROGRESS ", 9)) {
        char extra;
        if (sscanf(h->command, "PROGRESS %" SCNu64 " %" SCNu64 " %c", &h->progress_bytes,
                   &h->progress_total, &extra) != 2 ||
            h->progress_bytes > h->progress_total || h->progress_total > 17179869184ULL) {
            return CONTROL_ERROR;
        }
        h->progress = 1;
        h->started = now;
        h->command_size = 0;
    } else if (!strncmp(h->command, "IDLE ", 5)) {
        unsigned seconds;
        char extra;
        if (sscanf(h->command, "IDLE %u %c", &seconds, &extra) != 1 || seconds < 1 ||
            seconds > 3600) {
            return CONTROL_ERROR;
        }
        h->idle = (uint64_t)(seconds + 5) * 1000;
        h->command_size = 0;
    } else if (!strncmp(h->command, "DONE ", 5)) {
        if (!accept_receipt(h)) {
            return CONTROL_ERROR;
        }
    } else {
        int admin = !strcmp(h->command, "ADMIN");
        if (h->personal && !admin) {
            return CONTROL_ERROR;
        }
        h->waiting = 1;
        if (!admin) {
            h->started = now;
        }
    }
    return CONTROL_YIELD;
}

static ControlStep refill_control(ZHost *h) {
    ssize_t n = read(h->control, h->buffered, sizeof(h->buffered));
    if (n < 0) {
        return again() ? CONTROL_YIELD : CONTROL_ERROR;
    }
    if (!n) {
        h->control_eof = 1;
        return CONTROL_YIELD;
    }
    h->cursor = 0;
    h->available = (size_t)n;
    return CONTROL_CONTINUE;
}

/* Process at most one command per turn, except consecutive personal chunks.
 * Bound both by the same byte budget and retain partial lines across turns. */
static int pump_control(ZHost *h, uint64_t now) {
    for (size_t budget = 0; budget < sizeof(h->command); budget++) {
        if (h->cursor == h->available) {
            ControlStep step = refill_control(h);
            if (step != CONTROL_CONTINUE) {
                return step == CONTROL_YIELD;
            }
        }
        char ch = h->buffered[h->cursor++];
        if (h->done) {
            return 0;
        }
        if (ch == '\n') {
            ControlStep step = control_record(h, now);
            if (step != CONTROL_CONTINUE) {
                return step == CONTROL_YIELD;
            }
            continue;
        }
        if ((unsigned char)ch < 32 || (unsigned char)ch == 127 ||
            h->command_size >= sizeof(h->command) - 1) {
            return 0;
        }
        h->command[h->command_size++] = ch;
    }
    return 1;
}

int zhost_pump(ZHost *h, int (*write_bytes)(void *, const unsigned char *, size_t), void *context,
               uint64_t now) {
    if (!h->exited) {
        pid_t p = waitpid(h->pid, &h->status, WNOHANG);
        if (p == h->pid) {
            h->exited = 1;
        } else if (p < 0 && errno != EINTR) {
            return -1;
        }
    }
    size_t pending_input = h->input_size;
    if (!h->exited && !flush(h->wire, h->input, &h->input_size)) {
        return -1;
    }
    if (h->input_size < pending_input) {
        h->started = now;
    }
    if (!flush(h->control, h->answer, &h->answer_size)) {
        return -1;
    }
    unsigned char data[1024];
    ssize_t n = read(h->wire, data, sizeof(data));
    if (n > 0) {
        h->started = now;
        if (!write_bytes(context, data, (size_t)n)) {
            return -1;
        }
    } else if (!n) {
        h->eof = 1;
    } else if (!again()) {
        return -1;
    }
    h->wire_drained = n <= 0;
    if (zhost_control_fd(h) >= 0 && !pump_control(h, now)) {
        return -1;
    }
    if (now - h->started > (h->idle > 600000 ? h->idle : 600000)) {
        h->receipt.recovery = TRANSFER_RECOVERY_TIMEOUT;
        return -1;
    }
    if (!h->exited || !h->eof) {
        return 0;
    }
    if (h->waiting) {
        return -1;
    } /* The helper exited with an unanswered request. */
    /* Wire EOF does not drain the separate control socket. A progress record
     * can consume this pump iteration while the final receipt is still queued.
     * Personal transfers also check for unexpected bytes after their receipt. */
    if (!h->control_eof && (!h->done || h->personal)) {
        return 0;
    }
    int ok = h->done == 1 && WIFEXITED(h->status) && WEXITSTATUS(h->status) == 0;
    h->personal_ok = zhost_personal_receive(h->personal) && ok;
    return ok ? 1 : -1;
}
const char *zhost_personal_payload(ZHost *h, size_t *size) {
    *size = h->personal_size;
    return h->personal_ok ? h->payload : NULL;
}
ZHostReceipt zhost_receipt(const ZHost *host) {
    return host ? host->receipt : (ZHostReceipt){0};
}
int zhost_progress(ZHost *h, uint64_t *bytes, uint64_t *total) {
    if (!h || !h->progress || !h->wire_drained) {
        return 0;
    }
    *bytes = h->progress_bytes;
    *total = h->progress_total;
    h->progress = 0;
    return 1;
}
void zhost_stop(ZHost *h) {
    if (!h) {
        return;
    }
    close_channels(h->wire, h->control);
    if (h->exited) {
        kill(-h->pid, SIGKILL);
        if (active) {
            active--;
        }
    } else {
        kill(-h->pid, SIGTERM);
        for (int i = 0; i < ZMODEM_MAX; i++) {
            if (!retired[i].pid) {
                retired[i].pid = h->pid;
                retired[i].at = clock_now;
                break;
            }
        }
    }
    OPENSSL_cleanse(h, sizeof(*h) + (h->personal ? ZHOST_PERSONAL_MAX + 1u : 0));
    free(h);
}
#endif
