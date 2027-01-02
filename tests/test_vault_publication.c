/* Exercise failures before and after the first index write with real files. */
#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "transfer.h"
#include "upload_status.h"
#include "vault_files.h"
#include "record_bytes.h"
#include <openssl/evp.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#ifdef _WIN32
#include <io.h>
#include <direct.h>
#define TEST_MKDIR(path) _mkdir(path)
#else
#include <sys/stat.h>
#include <unistd.h>
#define TEST_MKDIR(path) mkdir(path, 0700)
#endif

typedef enum { FAIL_PAYLOAD = 1, FAIL_ENTRY, FAIL_COPY_EVENT, FAIL_ASCII } FailureStage;
static unsigned writes_left, syncs_left;
static unsigned chunk_limit, reads_left;

/* Trace only the descriptors owned by the units under injection. The
 * directory sync is a separate operation in vault_files.c. */
static struct {
    int enabled;
    size_t count;
    int index_fd;
    int source_fd;
    char operations[12];
    int descriptors[12];
} trace;

static void trace_io(char op, int fd) {
    if (trace.enabled) {
        assert(trace.count + 1 < sizeof(trace.operations));
        trace.operations[trace.count] = op;
        trace.descriptors[trace.count++] = fd;
        trace.operations[trace.count] = '\0';
    }
}

static int test_open_regular(const char *path, int flags) {
    int fd = vault_open_regular(path, flags);
    if (trace.enabled) {
        assert(fd >= 0);
        if (flags == O_RDONLY) {
            trace.source_fd = fd;
        } else {
            assert(flags == O_RDWR);
            trace.index_fd = fd;
        }
    }
    return fd;
}

static int test_close(int fd) {
    trace_io('C', fd);
#ifdef _WIN32
    return _close(fd);
#else
    return storage_close(fd);
#endif
}

static int fail_now(unsigned *remaining) {
    if (*remaining && --*remaining == 0) {
        errno = EIO;
        return 1;
    }
    return 0;
}

#ifdef _WIN32
static int test_read(int fd, void *bytes, unsigned size) {
    if (chunk_limit && size > chunk_limit) {
        size = chunk_limit;
    }
    return fail_now(&reads_left) ? -1 : _read(fd, bytes, size);
}
static int test_write(int fd, const void *bytes, unsigned size) {
    if (chunk_limit && size > chunk_limit) {
        size = chunk_limit;
    }
    return fail_now(&writes_left) ? -1 : _write(fd, bytes, size);
}
static int test_sync(int fd) {
    trace_io('S', fd);
    return fail_now(&syncs_left) ? -1 : _commit(fd);
}
#define _read test_read
#define _write test_write
#define _commit test_sync
#define _close test_close
#else
static ssize_t test_read(int fd, void *bytes, size_t size) {
    if (chunk_limit && size > chunk_limit) {
        size = chunk_limit;
    }
    return fail_now(&reads_left) ? -1 : storage_read(fd, bytes, size);
}
static ssize_t test_write(int fd, const void *bytes, size_t size) {
    if (chunk_limit && size > chunk_limit) {
        size = chunk_limit;
    }
    return fail_now(&writes_left) ? -1 : storage_write(fd, bytes, size);
}
static int test_sync(int fd) {
    trace_io('S', fd);
    struct stat st;
    assert(!storage_fstat(fd, &st));
    if (S_ISREG(st.st_mode) && fail_now(&syncs_left)) {
        return -1;
    }
    return storage_sync(fd);
}
#define storage_read test_read
#define storage_write test_write
#define storage_sync test_sync
#define storage_close test_close
#endif

static unsigned root_syncs_left;

static int test_root_sync(const char *root) {
    trace_io('D', -1);
    return !fail_now(&root_syncs_left) && vault_sync_root(root);
}

#define vault_open_regular test_open_regular
#define vault_sync_root test_root_sync
#include "vault_descriptor.h"
#undef _POSIX_C_SOURCE
#include "../src/vault_payload.c"
#include "../src/vault_staging.c"
#include "journal_lock.h"

static unsigned locks_left;

static int test_index_lock(int fd) {
    return !fail_now(&locks_left) && journal_try_lock(fd);
}

#define journal_try_lock test_index_lock
#include "../src/vault_index.c"
#undef journal_try_lock
#include "../src/vault_snapshot.c"
#include "../src/vault_browse.c"
#include "../src/vault_upload.c"
#include "../src/vault_board_settings.c"
#include "../src/vault_file_edit.c"
#include "../src/vault.c"
#undef vault_sync_root
#undef vault_open_regular
#ifdef _WIN32
#undef _read
#undef _write
#undef _commit
#undef _close
#else
#undef storage_read
#undef storage_write
#undef storage_sync
#undef storage_close
#endif

/* No descriptor access for empty or oversized records. A short final
 * read is a valid count for payloads but cannot be replayed as a record. */
static void journal_boundaries(const char *source) {
    unsigned char bytes[8] = {0};
    size_t oversized = (size_t)INT_MAX + 1;
    int fd = vault_open_regular(source, O_RDONLY);
    assert(fd >= 0);
    reads_left = writes_left = 1;
    assert(journal_read_exact(fd, bytes, 0));
    assert(journal_write_exact(fd, bytes, 0));
    assert(journal_read_bytes(fd, bytes, oversized) == -1);
    assert(journal_write_bytes(fd, bytes, oversized) == -1);
    assert(!journal_read_exact(fd, bytes, oversized));
    assert(!journal_write_exact(fd, bytes, oversized));
    assert(reads_left == 1 && writes_left == 1);
    reads_left = writes_left = 0;

    chunk_limit = 2;
    assert(journal_read_bytes(fd, bytes, sizeof(bytes)) == 7);
    assert(!memcmp(bytes, "payload", 7) && bytes[7] == 0);
    assert(journal_read_bytes(fd, bytes, sizeof(bytes)) == 0);
    assert(test_close(fd) == 0);
    fd = vault_open_regular(source, O_RDONLY);
    assert(fd >= 0);
    assert(!journal_read_exact(fd, bytes, sizeof(bytes)));
    assert(test_close(fd) == 0);
    chunk_limit = 0;
}

/* Force short transfers for the index and payload. After a positive prefix,
 * an I/O error must stop the operation without publishing a partial copy. */
static void fragmented_transfers(const char *root, const char *source) {
    char dir[VAULT_ROOT_CAPACITY];
    int n = snprintf(dir, sizeof(dir), "%s/fragmented", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Principal manager = {"test:manager", CAP_VAULT_READ | CAP_VAULT_MANAGE, 0, 0, {0}, {0}};
    Vault *v = NULL;
    VaultEntry entry;
    chunk_limit = 3;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    assert(vault_import(v, &manager, source, "test", "", &entry) == VAULT_OK && entry.id == 1);

    writes_left = 2;
    assert(vault_copy(v, &manager, 1, "", &entry) == VAULT_STORAGE);
    assert(!writes_left && entry.id == 1 && v->last == 1);
    assert(vault_copy(v, &manager, 1, "", &entry) == VAULT_OK && entry.id == 2);
    vault_close(v);

    reads_left = 2;
    assert(vault_open(dir, &v) == VAULT_STORAGE && !v && !reads_left);
    assert(vault_open(dir, &v) == VAULT_OK);
    unsigned char data[9] = {0};
    size_t count = 0;
    assert(vault_read_block(v, &manager, 2, 0, data, sizeof(data), &count) == VAULT_OK);
    assert(count == 7 && !memcmp(data, "payload", count));
    vault_close(v);
    chunk_limit = 0;
}

/* A failed import must not publish its computed digest. A copy with a
 * different digest must fail before attempting to sync the target. */
static void payload_before_index(const char *root, const char *source) {
    Vault *v = NULL;
    char dir[3500];
    int n = snprintf(dir, sizeof(dir), "%s/before-index", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    int index_fd;
    assert(vault_index_begin(v, &index_fd) == VAULT_OK);
    VaultEntry entry = {.id = 1, .size = 7};
    unsigned char original[sizeof(entry.sha256)];
    memset(original, 0xa5, sizeof(original));
    memcpy(entry.sha256, original, sizeof(original));
    for (int copy = 0; copy <= 1; copy++) {
        int input = vault_open_regular(source, O_RDONLY);
        assert(input >= 0);
        VaultPayloadOperation op = copy ? PAYLOAD_COPY : PAYLOAD_IMPORT;
        syncs_left = 1;
        assert(publish_payload(v, op, input, index_fd, &entry) == VAULT_STORAGE);
        assert(syncs_left == (unsigned)copy);
        syncs_left = 0;
        assert(!vault_close_fd(input));
        assert(!memcmp(entry.sha256, original, sizeof(original)));
        assert(!v->last && !v->event_count);
        assert(vault_open_payload(v->root, entry.id, NULL) < 0 && errno == ENOENT);
    }
    assert(!vault_close_fd(index_fd));
    vault_close(v);
}

/* The same directory failure has different recovery rules for an exclusive
 * import or copy and a staged upload with a durable reservation. */
static void failed_new_sync(const char *root, const char *source) {
    Principal manager = {.subject = "test:manager",
                         .capabilities = CAP_VAULT_READ | CAP_VAULT_MANAGE};
    char dir[3500], path[VAULT_PATH_CAPACITY];
    int n = snprintf(dir, sizeof(dir), "%s/new-sync", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *v = NULL;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    VaultEntry entry = {.id = 99};
    uint64_t size;
    root_syncs_left = 1;
    assert(vault_import(v, &manager, source, "a", "", &entry) == VAULT_STORAGE);
    assert(!root_syncs_left && entry.id == 99 && !vault_last_id(v));
    assert(vault_payload_size(dir, 1, VAULT_BIN, path, &size) == PAYLOAD_ABSENT);
    assert(vault_import(v, &manager, source, "a", "", &entry) == VAULT_OK && entry.id == 1);
    root_syncs_left = 1;
    assert(vault_copy(v, &manager, 1, "", &entry) == VAULT_STORAGE);
    assert(!root_syncs_left && entry.id == 1 && vault_last_id(v) == 1);
    assert(vault_payload_size(dir, 2, VAULT_BIN, path, &size) == PAYLOAD_ABSENT);
    assert(vault_payload_size(dir, 1, VAULT_BIN, path, &size) == PAYLOAD_PRESENT && size == 7);
    assert(vault_copy(v, &manager, 1, "", &entry) == VAULT_OK && entry.id == 2);
    vault_close(v);
}

/* On retry recheck the linked file whether or not the partial name still exists. */
static void failed_upload_sync(const char *root, const char *source, unsigned stage) {
    Principal owner = {.subject = "test:owner",
                       .capabilities = CAP_VAULT_READ | CAP_VAULT_MANAGE | CAP_VAULT_UPLOAD};
    char dir[3500], path[VAULT_PATH_CAPACITY];
    int n = snprintf(dir, sizeof(dir), "%s/upload-sync-%u", root, stage);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *v = NULL;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    VaultEntry entry;
    uint32_t id, received = 42;
    const unsigned char bytes[] = "payload";
    assert(vault_import(v, &owner, source, "a", "", &entry) == VAULT_OK);
    assert(vault_upload_start(v, &owner, 7, entry.sha256, "b", "", &id) == VAULT_OK);
    root_syncs_left = 1;
    assert(vault_upload_write(v, &owner, id, 0, bytes, 7, &received) == VAULT_STORAGE);
    assert(!received && !root_syncs_left);
    assert(vault_upload_write(v, &owner, id, 0, bytes, 7, &received) == VAULT_OK && received == 7);
    root_syncs_left = stage;
    assert(vault_upload_finish(v, &owner, id, &entry) == VAULT_STORAGE);
    assert(!root_syncs_left && entry.id == 1);
    vault_close(v);

    uint64_t size;
    assert(vault_payload_size(dir, id, VAULT_BIN, path, &size) == PAYLOAD_PRESENT && size == 7);
    VaultPayloadStatus expected = stage == 1 ? PAYLOAD_PRESENT : PAYLOAD_ABSENT;
    assert(vault_payload_size(dir, id, VAULT_PART, path, &size) == expected);
    assert(vault_open(dir, &v) == VAULT_OK);
    VaultUpload upload;
    assert(vault_upload_status(v, &owner, id, &upload) == VAULT_OK);
    assert(upload.state == VAULT_UPLOAD_ACTIVE && upload.received == 7);
    assert(vault_info(v, &owner, id, &entry) == VAULT_NOT_FOUND);
    assert(vault_upload_finish(v, &owner, id, &entry) == VAULT_OK && entry.id == id);
    assert(vault_payload_size(dir, id, VAULT_PART, path, &size) == PAYLOAD_ABSENT);
    assert(vault_info(v, &owner, id, &entry) == VAULT_OK && entry.size == 7);
    vault_close(v);
}

/* A short source fits in one block. Each following write is one record.
 * A sync failure happens after those bytes have reached the file. */
static void failed_publication(const char *root, const char *source, int copy, FailureStage stage,
                               int on_sync) {
    Principal manager = {"test:manager", CAP_VAULT_READ | CAP_VAULT_MANAGE, 0, 0, {0}, {0}};
    VaultEntry out = {.id = 99};
    Vault *v = NULL;
    char dir[3500], target[4096];
    int n = snprintf(dir, sizeof(dir), "%s/case-%d-%u-%d", root, copy, (unsigned)stage, on_sync);
    assert(n > 0 && (size_t)n < sizeof(dir));
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    if (copy) {
        VaultEntry original;
        assert(vault_import(v, &manager, source, "a", "", &original) == VAULT_OK);
        if (stage == FAIL_ASCII) {
            assert(vault_ascii(v, &manager, original.id, 1) == VAULT_OK);
        }
    }
    unsigned *counter = on_sync ? &syncs_left : &writes_left;
    *counter = stage;
    VaultResult result = copy ? vault_copy(v, &manager, 1, "", &out)
                              : vault_import(v, &manager, source, "a", "", &out);
    assert(!*counter && result == VAULT_STORAGE && out.id == 99);
    vault_close(v);

    assert(vault_open(dir, &v) == VAULT_OK);
    uint32_t id = copy ? 2 : 1;
    if (copy) {
        assert(vault_info(v, &manager, 1, &out) == VAULT_OK);
    }
    int recorded = stage >= FAIL_COPY_EVENT || (stage == FAIL_ENTRY && on_sync);
    assert(vault_info(v, &manager, id, &out) == (recorded ? VAULT_OK : VAULT_NOT_FOUND));
    if (stage == FAIL_ASCII || stage == FAIL_COPY_EVENT) {
        /* The payload is already published. Replay only the records actually written. */
        char protocol[12];
        assert(vault_protocol(v, &manager, id, protocol) == VAULT_OK);
        int tagged = stage == FAIL_ASCII || on_sync;
        assert(!strcmp(protocol, tagged ? "COPY" : "UNKNOWN"));
        assert(out.ascii == (stage == FAIL_ASCII && on_sync));
    }
    n = snprintf(target, sizeof(target), "%s/%08u.bin", dir, (unsigned)id);
    assert(n > 0 && (size_t)n < sizeof(target));
    FILE *payload = fopen(target, "rb");
    if (stage == FAIL_PAYLOAD) {
        assert(!payload && errno == ENOENT);
    } else {
        char bytes[8] = {0};
        assert(payload && fread(bytes, 1, sizeof(bytes), payload) == 7);
        assert(!strcmp(bytes, "payload") && !fclose(payload));
    }
    vault_close(v);
}

static int allow_until(void *context) {
    unsigned *remaining = context;
    if (!*remaining) {
        return 0;
    }
    (*remaining)--;
    return 1;
}

/* Check the borrowed descriptor contract below upload and download accounting.
 * The caller publishes progress only on success, even after a partial read. */
static void payload_boundaries(const char *source) {
    int fd = vault_open_regular(source, O_RDONLY);
    assert(fd >= 0);
    unsigned char data[8] = {0};
    size_t count = 99;
    assert(vault_payload_read(fd, 7, 8, data, 1, &count) == VAULT_INVALID);
    assert(vault_payload_read(fd, 7, 0, data, VAULT_BLOCK + 1, &count) == VAULT_INVALID);
    assert(count == 99);
    assert(vault_payload_read(fd, 8, 0, data, sizeof(data), &count) == VAULT_STORAGE);
    assert(count == 99 && !memcmp(data, "payload", 7));
    assert(vault_payload_read(fd, 7, 3, data, sizeof(data), &count) == VAULT_OK);
    assert(count == 4 && !memcmp(data, "load", 4));
    unsigned remaining = 1;
    VaultPayloadGuard guard = {allow_until, &remaining};
    data[0] = 'X';
    assert(vault_payload_resume(&guard, fd, 7, 3, data, count) == VAULT_INVALID && remaining == 1);
    data[0] = 'l';
    assert(vault_payload_resume(&guard, fd, 7, 3, data, count) == VAULT_OK && !remaining);
    assert(vault_payload_resume(&guard, fd, 7, 3, data, count) == VAULT_DENIED);
    assert(vault_payload_read(fd, 7, 7, data, sizeof(data), &count) == VAULT_OK && !count);
    assert(!vault_close_fd(fd));
}

/* Restoration requires exact EOF. Upload verification relies on the prior
 * length check and distinguishes changed bytes from unreadable storage. */
static void payload_verification(const char *source) {
    VaultEntry upload = {.size = 7};
    unsigned length = 0;
    assert(EVP_Digest("payload", 7, upload.sha256, &length, EVP_sha256(), NULL) && length == 32);
    int fd = vault_open_regular(source, O_RDONLY);
    assert(fd >= 0);
    unsigned remaining = 0;
    VaultPayloadGuard guard = {allow_until, &remaining};
    assert(vault_payload_restore(&guard, fd, 7, upload.sha256) == VAULT_STORAGE);
    remaining = 1;
    assert(vault_payload_restore(&guard, fd, 7, upload.sha256) == VAULT_OK && !remaining);
    assert(vault_payload_upload(fd, &upload) == VAULT_STORAGE);
    assert(!vault_close_fd(fd));

    fd = vault_open_regular(source, O_RDONLY);
    assert(fd >= 0);
    upload.sha256[0] ^= 1;
    assert(vault_payload_upload(fd, &upload) == VAULT_INVALID);
    assert(!vault_close_fd(fd));

    fd = vault_open_regular(source, O_RDONLY);
    assert(fd >= 0);
    assert(EVP_Digest("payloa", 6, upload.sha256, &length, EVP_sha256(), NULL) && length == 32);
    remaining = 1;
    assert(vault_payload_restore(&guard, fd, 6, upload.sha256) == VAULT_STORAGE && !remaining);
    assert(!vault_close_fd(fd));
}

/* A failed block must not expose either an earlier reply or the bytes
 * copied before the injected read error. Retry from the same offset. */
static void transfer_replies(Vault *v, const Principal *owner, uint32_t id, unsigned header_reads) {
    TransferBackend backend = vault_transfer_backend(v);
    static TransferRequest request;
    static TransferReply reply;
    static const unsigned char empty[sizeof(reply)] = {0};
    assert(backend.context == v && backend.execute);
    memset(&request, 0, sizeof(request));
    request.operation = TRANSFER_INFO;
    request.id = id;
    assert(backend.execute(v, owner, &request, &reply) == VAULT_OK);
    assert(reply.entry.id == id && reply.entry.size == 7);

    request.operation = TRANSFER_READ;
    request.offset = 1;
    reads_left = header_reads + 2;
    assert(backend.execute(v, owner, &request, &reply) == VAULT_STORAGE);
    assert(!reads_left && !memcmp(&reply, empty, sizeof(reply)));
    assert(backend.execute(v, owner, &request, &reply) == VAULT_OK);
    assert(!reply.entry.id && reply.count == 6 && !memcmp(reply.bytes, "ayload", 6));
    request.count = VAULT_BLOCK + 1;
    assert(backend.execute(v, owner, &request, &reply) == VAULT_INVALID);
    assert(!memcmp(&reply, empty, sizeof(reply)));

    request.operation = TRANSFER_STATUS;
    assert(backend.execute(v, owner, &request, &reply) == VAULT_OK);
    assert(reply.upload.id == id && reply.upload.received == 7);
    assert(!strcmp(upload_status_label(reply.upload.state), "COMMITTED"));
    assert(!strcmp(upload_status_label(VAULT_UPLOAD_ACTIVE), "ACTIVE"));
    assert(!strcmp(upload_status_label(VAULT_UPLOAD_CANCELLED), "CANCELLED"));
    assert(!strcmp(upload_status_label(-1), "CANCELLED"));
}

/* A failed overlap read must stop before the guard. A short suffix or a
 * failed sync can leave bytes on disk but cannot acknowledge them. */
static void fragmented_resume(const char *root, const char *source) {
    Principal owner = {
        "test:owner", CAP_VAULT_READ | CAP_VAULT_MANAGE | CAP_VAULT_UPLOAD, 0, 0, {0}, {0}};
    char dir[VAULT_ROOT_CAPACITY];
    int n = snprintf(dir, sizeof(dir), "%s/resume-errors", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *v = NULL;
    VaultEntry entry;
    VaultUpload state;
    uint32_t id, next;
    const unsigned char data[] = "payload";
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    assert(vault_import(v, &owner, source, "original", "", &entry) == VAULT_OK);
    assert(vault_upload_start(v, &owner, 7, entry.sha256, "resume", "", &id) == VAULT_OK);
    assert(vault_upload_write(v, &owner, id, 0, data, 4, &next) == VAULT_OK && next == 4);

    unsigned remaining = 3;
    vault_set_guard(v, allow_until, &remaining);
    chunk_limit = 2;
    /* Each operation rereads the index header before opening the payload. */
    unsigned header_reads = (VAULT_HEADER_BYTES + chunk_limit - 1) / chunk_limit;
    reads_left = header_reads + 2;
    assert(vault_upload_write(v, &owner, id, 1, data + 1, 6, &next) == VAULT_STORAGE);
    assert(!reads_left && !next && remaining == 3);
    assert(vault_upload_status(v, &owner, id, &state) == VAULT_OK && state.received == 4);

    writes_left = 2;
    assert(vault_upload_write(v, &owner, id, 1, data + 1, 6, &next) == VAULT_STORAGE);
    assert(!writes_left && !next && remaining == 2);
    assert(vault_upload_status(v, &owner, id, &state) == VAULT_OK && state.received == 6);

    syncs_left = 1;
    assert(vault_upload_write(v, &owner, id, 1, data + 1, 6, &next) == VAULT_STORAGE);
    assert(!syncs_left && !next && remaining == 1);
    assert(vault_upload_status(v, &owner, id, &state) == VAULT_OK && state.received == 7);
    /* Even a complete replay must sync before it can acknowledge the file. */
    remaining = 2;
    syncs_left = 1;
    assert(vault_upload_write(v, &owner, id, 1, data + 1, 6, &next) == VAULT_STORAGE);
    assert(!syncs_left && !next && remaining == 1);
    assert(vault_upload_write(v, &owner, id, 1, data + 1, 6, &next) == VAULT_OK);
    assert(next == 7 && !remaining);
    vault_set_guard(v, NULL, NULL);
    chunk_limit = 0;
    assert(vault_upload_finish(v, &owner, id, &entry) == VAULT_OK);

    unsigned char out[7];
    size_t count = 99;
    chunk_limit = 2;
    reads_left = header_reads + 2;
    assert(vault_read_block(v, &owner, id, 1, out, sizeof(out), &count) == VAULT_STORAGE);
    assert(!reads_left && !count);
    assert(vault_read_block(v, &owner, id, 1, out, sizeof(out), &count) == VAULT_OK);
    assert(count == 6 && !memcmp(out, data + 1, count));
    transfer_replies(v, &owner, id, header_reads);
    chunk_limit = 0;
    vault_close(v);
}

typedef struct {
    Vault *vault;
    unsigned remaining;
    unsigned calls;
} GuardSwitch;

static int change_guard(void *context) {
    GuardSwitch *next = context;
    next->calls++;
    vault_set_guard(next->vault, allow_until, &next->remaining);
    return 1;
}

/* Copies and restores must consult the current guard for every 8 KiB
 * block. Import checks only the journal write. A failed last block must
 * neither retain a partial copy nor make a hidden file visible. */
static void guarded_blocks(const char *root) {
    Principal manager = {"test:manager", CAP_VAULT_READ | CAP_VAULT_MANAGE, 0, 0, {0}, {0}};
    char dir[3500], path[4096];
    int n = snprintf(dir, sizeof(dir), "%s/guarded-blocks", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    n = snprintf(path, sizeof(path), "%s/block-input", root);
    assert(n > 0 && (size_t)n < sizeof(path));
    unsigned char data[8193] = {0};
    data[8192] = 1;
    FILE *file = fopen(path, "wb");
    assert(file && fwrite(data, 1, sizeof(data), file) == sizeof(data) && !fclose(file));

    Vault *v = NULL;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    unsigned remaining = 1;
    vault_set_guard(v, allow_until, &remaining);
    VaultEntry original, copy = {.id = 99};
    assert(vault_import(v, &manager, path, "blocks", "", &original) == VAULT_OK && !remaining);
    GuardSwitch next = {.vault = v};
    vault_set_guard(v, change_guard, &next);
    assert(vault_copy(v, &manager, 1, "", &copy) == VAULT_STORAGE);
    assert(next.calls == 1 && copy.id == 99 && vault_last_id(v) == 1);
    assert(vault_open_payload(dir, 2, NULL) < 0 && errno == ENOENT);
    vault_set_guard(v, allow_until, &remaining);
    remaining = 4;
    assert(vault_copy(v, &manager, 1, "", &copy) == VAULT_OK && !remaining && copy.id == 2);
    assert(copy.size == sizeof(data) && !memcmp(copy.sha256, original.sha256, sizeof(copy.sha256)));

    remaining = 1;
    assert(vault_hide(v, &manager, 1) == VAULT_OK && !remaining);
    vault_set_guard(v, change_guard, &next);
    assert(vault_restore(v, &manager, 1) == VAULT_STORAGE && next.calls == 2);
    assert(vault_info(v, &manager, 1, &copy) == VAULT_NOT_FOUND);
    vault_set_guard(v, allow_until, &remaining);
    remaining = 3;
    assert(vault_restore(v, &manager, 1) == VAULT_OK && !remaining);
    assert(vault_info(v, &manager, 1, &copy) == VAULT_OK);
    vault_close(v);
}

/* Import and an upload reservation both allocate the next ID. Only the
 * reservation needs a second event slot for its eventual outcome. */
static void new_entry_order(const char *root, const char *source) {
    Principal admin = {
        "test:manager", CAP_VAULT_READ | CAP_VAULT_MANAGE | CAP_VAULT_UPLOAD, 0, 0, {0}, {0}};
    char dir[3500], absent[4096];
    int n = snprintf(dir, sizeof(dir), "%s/new-entry", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    n = snprintf(absent, sizeof(absent), "%s/missing", dir);
    assert(n > 0 && (size_t)n < sizeof(absent));
    Vault *v = NULL;
    VaultEntry entry = {.id = 99};
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    v->quota.events = 0;
    assert(vault_import(v, NULL, absent, "", "", &entry) == VAULT_DENIED);
    assert(vault_import_in(v, &admin, absent, "a", "", "../bad", &entry) == VAULT_INVALID);
    assert(vault_import(v, &admin, absent, "a", "", &entry) == VAULT_STORAGE);
    assert(vault_import(v, &admin, source, "a", "", &entry) == VAULT_LIMIT);
    assert(entry.id == 99 && !vault_last_id(v));

    v->quota.events = 1;
    unsigned remaining = 0;
    vault_set_guard(v, allow_until, &remaining);
    assert(vault_import(v, &admin, source, "a", "", &entry) == VAULT_DENIED);
    assert(entry.id == 99 && !vault_last_id(v));
    vault_set_guard(v, NULL, NULL);
    uint32_t id = 99;
    unsigned char hash[32] = {0};
    assert(vault_upload_start(v, &admin, 7, hash, "b", "", &id) == VAULT_LIMIT && id == 0);
    assert(vault_import(v, &admin, source, "a", "", &entry) == VAULT_OK);
    assert(entry.id == 1 && entry.size == 7 && !strcmp(entry.publisher, admin.subject));
    v->quota.events = 3;
    assert(vault_upload_start(v, &admin, 7, entry.sha256, "b", "", &id) == VAULT_OK && id == 2);
    assert(vault_import(v, &admin, source, "c", "", &entry) == VAULT_LIMIT && entry.id == 1);
    assert(vault_upload_cancel(v, &admin, id) == VAULT_OK);
    vault_close(v);

    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_last_id(v) == 2 && vault_info(v, &admin, 1, &entry) == VAULT_OK);
    v->quota.events = 4;
    assert(vault_board_set(v, &admin, "", "all", "none") == VAULT_OK);
    /* Resolve an unknown target before checking the exhausted journal. */
    assert(vault_import_in(v, &admin, source, "c", "", "unknown", &entry) == VAULT_INVALID);
    assert(vault_upload_start_in(v, &admin, 7, hash, "c", "", "unknown", &id) == VAULT_DENIED);
    assert(entry.id == 1 && !id && vault_last_id(v) == 2);
    assert(vault_import(v, &admin, source, "c", "", &entry) == VAULT_LIMIT);
    v->quota.events = 5;
    assert(vault_import(v, &admin, source, "c", "", &entry) == VAULT_OK && entry.id == 3);
    vault_close(v);
}

/* A copy needs room for the optional ASCII event even for a binary file.
 * The unused slot must remain available and cancellation must still fit. */
static void copy_budget(const char *root, const char *source) {
    Principal admin = {
        "test:manager", CAP_VAULT_READ | CAP_VAULT_MANAGE | CAP_VAULT_UPLOAD, 0, 0, {0}, {0}};
    char dir[3500];
    int n = snprintf(dir, sizeof(dir), "%s/copy-budget", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *v = NULL;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    VaultEntry original, copy = {.id = 99};
    assert(vault_import(v, &admin, source, "first", "", &original) == VAULT_OK);
    uint32_t pending;
    assert(vault_upload_start(v, &admin, 7, original.sha256, "next", "", &pending) == VAULT_OK);
    assert(pending == 2 && v->event_count == 2 && v->active.count == 1);

    v->quota.events = 5;
    assert(vault_copy(v, &admin, original.id, "", &copy) == VAULT_LIMIT);
    assert(copy.id == 99 && vault_last_id(v) == 2 && v->event_count == 2);
    v->quota.events = 6;
    assert(vault_copy(v, &admin, original.id, "", &copy) == VAULT_OK);
    assert(copy.id == 3 && !copy.ascii && copy.created == original.created);
    assert(v->event_count == 4 && vault_index_has_room(v, 1) && !vault_index_has_room(v, 2));
    assert(vault_import(v, &admin, source, "last", "", &copy) == VAULT_OK && copy.id == 4);
    assert(!vault_index_has_room(v, 1) && vault_upload_cancel(v, &admin, pending) == VAULT_OK);
    assert(v->event_count == 6 && !v->active.count);
    vault_close(v);
}

static void quota_file(const char *dir, uint32_t id, VaultPayloadKind kind, const char *text) {
    char file[VAULT_PATH_CAPACITY];
    assert(vault_payload_path(dir, id, kind, file));
    FILE *fp = fopen(file, "wb");
    assert(fp && fputs(text, fp) >= 0 && !fclose(fp));
}

/* Status looks up metadata before measuring an active upload. A corrupt
 * partial file must not turn that metadata into a usable reply. */
static void transfer_uploads(const char *root) {
    Principal owner = {.subject = "test:owner", .capabilities = CAP_VAULT_READ | CAP_VAULT_UPLOAD};
    Principal viewer = {.subject = "test:viewer", .capabilities = CAP_VAULT_READ};
    char dir[VAULT_ROOT_CAPACITY];
    int n = snprintf(dir, sizeof(dir), "%s/transfer-uploads", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *v = NULL;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    TransferBackend backend = vault_transfer_backend(v);
    static TransferRequest request = {.operation = TRANSFER_CHECK, .name = "test", .size = 3};
    static TransferReply reply;
    static const unsigned char empty[sizeof(reply)] = {0};
    assert(backend.execute(v, &viewer, &request, &reply) == VAULT_DENIED);
    assert(backend.execute(v, &owner, &request, &reply) == VAULT_OK);
    request.operation = TRANSFER_START;
    unsigned length;
    assert(EVP_Digest("abc", 3, request.sha256, &length, EVP_sha256(), NULL) && length == 32);
    assert(backend.execute(v, &owner, &request, &reply) == VAULT_OK && reply.id);
    request.id = reply.id;
    request.operation = TRANSFER_WRITE;
    request.count = 3;
    memcpy(request.bytes, "abc", 3);
    assert(backend.execute(v, &owner, &request, &reply) == VAULT_OK && reply.received == 3);
    quota_file(dir, request.id, VAULT_PART, "abcd");
    request.operation = TRANSFER_STATUS;
    assert(backend.execute(v, &owner, &request, &reply) == VAULT_STORAGE);
    assert(!memcmp(&reply, empty, sizeof(reply)));
    quota_file(dir, request.id, VAULT_PART, "abc");
    assert(backend.execute(v, &owner, &request, &reply) == VAULT_OK);
    assert(reply.upload.state == VAULT_UPLOAD_ACTIVE && reply.upload.received == 3);
    request.operation = TRANSFER_FINISH;
    assert(backend.execute(v, &owner, &request, &reply) == VAULT_OK);
    assert(reply.entry.id == request.id && reply.entry.size == 3);
    request.operation = TRANSFER_CANCEL;
    assert(backend.execute(v, &owner, &request, &reply) == VAULT_INVALID);
    assert(!memcmp(&reply, empty, sizeof(reply)));
    vault_close(v);
}

/* Each disk name counts, but a reservation contributes only its missing bytes.
 * The orphan also advances the next ID beyond the journal's highest ID. */
static void copy_disk_usage(const char *root, const char *source) {
    Principal admin = {
        "test:manager", CAP_VAULT_READ | CAP_VAULT_MANAGE | CAP_VAULT_UPLOAD, 0, 0, {0}, {0}};
    char dir[3500];
    int n = snprintf(dir, sizeof(dir), "%s/copy-usage", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *v = NULL;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    VaultEntry original, copy = {.id = 99};
    assert(vault_import(v, &admin, source, "first", "", &original) == VAULT_OK);
    assert(original.size == 7);
    uint32_t id;
    assert(vault_upload_start(v, &admin, 7, original.sha256, "both", "", &id) == VAULT_OK);
    assert(id == 2);
    assert(vault_upload_start(v, &admin, 5, original.sha256, "empty", "", &id) == VAULT_OK);
    assert(id == 3);
    quota_file(dir, 2, VAULT_BIN, "abc");
    quota_file(dir, 2, VAULT_PART, "de");
    quota_file(dir, 8, VAULT_PART, "lost");

    /* Original 7 + max(7, 3 + 2) + 5 + orphan 4 + copy 7. */
    v->quota.bytes = 29;
    assert(vault_copy(v, &admin, original.id, "", &copy) == VAULT_LIMIT);
    assert(copy.id == 99 && vault_last_id(v) == 3);
    v->quota.bytes = 30;
    assert(vault_copy(v, &admin, original.id, "", &copy) == VAULT_OK && copy.id == 9);

    /* A staged file can already cover the entire reservation. Its leftover
     * part still costs two bytes, even after reopening the index. */
    vault_close(v);
    quota_file(dir, 2, VAULT_BIN, "payload");
    assert(vault_open(dir, &v) == VAULT_OK);
    v->quota.bytes = 38;
    assert(vault_copy(v, &admin, original.id, "", &copy) == VAULT_LIMIT);
    assert(copy.id == 9 && vault_last_id(v) == 9);
    v->quota.bytes = 39;
    assert(vault_copy(v, &admin, original.id, "", &copy) == VAULT_OK && copy.id == 10);
    vault_close(v);
}

/* Failed measurements must not publish partial totals or advance the ID. */
static void disk_usage_errors(const char *root) {
    char dir[3500];
    int n = snprintf(dir, sizeof(dir), "%s/disk-errors", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    VaultUsage usage = {.highest = 5, .bytes = 16};
    assert(vault_disk_usage(dir, 9, &usage) == VAULT_STORAGE);
    assert(usage.highest == 5 && usage.bytes == 16);
    assert(vault_init(dir) == VAULT_OK);
    quota_file(dir, 4, VAULT_PART, "a");
    assert(vault_disk_usage(dir, 9, &usage) == VAULT_OK);
    assert(usage.highest == 9 && usage.bytes == 1);
    quota_file(dir, VAULT_ID_MAX + 1, VAULT_BIN, "b");
    assert(vault_disk_usage(dir, 10, &usage) == VAULT_STORAGE);
    assert(usage.highest == 9 && usage.bytes == 1);
    usage.bytes = UINT64_MAX - 1;
    assert(vault_disk_reservation(dir, 4, 3, &usage) == VAULT_STORAGE);
    assert(usage.highest == 9 && usage.bytes == UINT64_MAX - 1);
    assert(vault_disk_reservation(dir, 4, 2, &usage) == VAULT_OK);
    assert(usage.highest == 9 && usage.bytes == UINT64_MAX);
}

static void file_limit(const char *value) {
#ifdef _WIN32
    assert(!_putenv_s("LINER_LIMIT_FILE", value));
#else
    if (*value) {
        assert(!setenv("LINER_LIMIT_FILE", value, 1));
    } else {
        assert(!unsetenv("LINER_LIMIT_FILE"));
    }
#endif
}

/* A lower file limit gates new entries without hiding the original. */
static void configured_file_limit(const char *root, const char *source) {
    Principal admin = {
        "test:manager", CAP_VAULT_READ | CAP_VAULT_MANAGE | CAP_VAULT_UPLOAD, 0, 0, {0}, {0}};
    char dir[3500];
    int n = snprintf(dir, sizeof(dir), "%s/file-limit", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *v = NULL;
    VaultEntry original, out = {.id = 99};
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    assert(vault_import(v, &admin, source, "a", "", &original) == VAULT_OK);
    assert(original.id == 1 && original.size == 7);
    file_limit("6");
    uint32_t id = 99;
    assert(vault_import(v, &admin, source, "b", "", &out) == VAULT_LIMIT && out.id == 99);
    assert(vault_copy(v, &admin, 1, "", &out) == VAULT_LIMIT && out.id == 99);
    assert(vault_upload_start(v, &admin, 7, original.sha256, "c", "", &id) == VAULT_LIMIT);
    assert(id == 99 && vault_last_id(v) == 1);
    assert(vault_info(v, &admin, 1, &out) == VAULT_OK && out.size == 7);
    file_limit("7");
    assert(vault_copy(v, &admin, 1, "", &out) == VAULT_OK && out.id == 2);
    assert(vault_import(v, &admin, source, "b", "", &out) == VAULT_OK && out.id == 3);
    assert(vault_upload_start(v, &admin, 7, original.sha256, "c", "", &id) == VAULT_OK && id == 4);
    assert(vault_upload_cancel(v, &admin, id) == VAULT_OK);
    vault_close(v);
    file_limit("");
}

/* Each copy inherits the source's current metadata. The operator, not the
 * publisher, records the COPY tag and any following ASCII flag. */
static void copy_lineage(const char *root, const char *source) {
    Principal manager = {"test:manager", CAP_VAULT_READ | CAP_VAULT_MANAGE, 0, 0, {0}, {0}};
    char dir[3500];
    int length = snprintf(dir, sizeof(dir), "%s/lineage", root);
    assert(length > 0 && (size_t)length < sizeof(dir));
    Vault *v = NULL;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    VaultEntry file;
    assert(vault_import(v, &manager, source, "a", "", &file) == VAULT_OK);
    assert(vault_owner(v, &manager, 1, "test:first") == VAULT_OK);
    assert(vault_ascii(v, &manager, 1, 1) == VAULT_OK);
    assert(vault_copy(v, &manager, 1, "", &file) == VAULT_OK);
    assert(file.id == 2 && file.ascii && !strcmp(file.publisher, "test:first"));
    assert(vault_owner(v, &manager, 2, "test:second") == VAULT_OK);
    assert(vault_ascii(v, &manager, 2, 0) == VAULT_OK);
    unsigned remaining = 3;
    vault_set_guard(v, allow_until, &remaining);
    assert(vault_copy(v, &manager, 2, "", &file) == VAULT_OK && !remaining);
    assert(file.id == 3 && !file.ascii && !strcmp(file.publisher, "test:second"));
    vault_close(v);

    assert(vault_open(dir, &v) == VAULT_OK);
    VaultEvent events[4];
    size_t count;
    uint32_t next;
    assert(vault_audit(v, &manager, 4, events, &count, &next) == VAULT_OK);
    assert(count == 4 && next == 8);
    assert(events[0].action == 'A' && !strcmp(events[0].actor, "test:first"));
    assert(events[1].action == 'Q' && !strcmp(events[1].after, "COPY"));
    assert(events[2].action == 'T' && !strcmp(events[2].after, "1"));
    assert(!strcmp(events[1].actor, manager.subject) && !strcmp(events[2].actor, manager.subject));
    assert(vault_audit(v, &manager, next, events, &count, &next) == VAULT_OK);
    assert(count == 3 && !next);
    assert(events[1].action == 'A' && !strcmp(events[1].actor, "test:second"));
    assert(events[2].file == 3 && events[2].action == 'Q' && !strcmp(events[2].after, "COPY"));
    assert(!strcmp(events[2].actor, manager.subject));
    assert(vault_info(v, &manager, 1, &file) == VAULT_OK && file.ascii);
    assert(vault_info(v, &manager, 3, &file) == VAULT_OK && !file.ascii);
    vault_close(v);
}

/* One block, the publication, the COPY tag and the ASCII flag each require
 * separate permission. After publication the stored bytes must survive. */
static void interrupted_copy(const char *root, const char *source, unsigned permitted) {
    Principal manager = {"test:manager", CAP_VAULT_READ | CAP_VAULT_MANAGE, 0, 0, {0}, {0}};
    char dir[3500];
    int length = snprintf(dir, sizeof(dir), "%s/guard-%u", root, permitted);
    assert(length > 0 && (size_t)length < sizeof(dir));
    Vault *v = NULL;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    VaultEntry original, copy = {.id = 99};
    assert(vault_import(v, &manager, source, "a", "", &original) == VAULT_OK);
    assert(vault_ascii(v, &manager, original.id, 1) == VAULT_OK);
    unsigned remaining = permitted;
    vault_set_guard(v, allow_until, &remaining);
    VaultResult result = vault_copy(v, &manager, original.id, "", &copy);
    assert(!remaining);
    assert(result == (permitted == 4 ? VAULT_OK : VAULT_DENIED));
    assert(copy.id == (permitted == 4 ? 2u : 99u));
    vault_close(v);

    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_info(v, &manager, 1, &original) == VAULT_OK && original.ascii);
    if (permitted == 1) {
        assert(vault_info(v, &manager, 2, &copy) == VAULT_NOT_FOUND);
        assert(vault_copy(v, &manager, 1, "", &copy) == VAULT_OK && copy.id == 2);
    } else {
        char protocol[12];
        assert(vault_info(v, &manager, 2, &copy) == VAULT_OK);
        assert(vault_protocol(v, &manager, 2, protocol) == VAULT_OK);
        assert(!strcmp(protocol, permitted >= 3 ? "COPY" : "UNKNOWN"));
        assert(copy.ascii == (permitted == 4));
    }
    assert(!memcmp(copy.sha256, original.sha256, sizeof(copy.sha256)));
    unsigned char data[8];
    size_t count = 0;
    assert(vault_read_block(v, &manager, 2, 0, data, sizeof(data), &count) == VAULT_OK);
    assert(count == 7 && !memcmp(data, "payload", count));
    vault_close(v);
}

/* A failed part removal must leave the numbered file untouched. A failed
 * numbered removal is later, but must still keep the reservation active. */
static void cancel_two_names(const char *root, VaultPayloadKind blocked) {
    Principal owner = {
        "test:owner", CAP_VAULT_READ | CAP_VAULT_UPLOAD | CAP_VAULT_MANAGE, 0, 0, {0}, {0}};
    char dir[VAULT_ROOT_CAPACITY], file[VAULT_PATH_CAPACITY];
    int n = snprintf(dir, sizeof(dir), "%s/cancel-blocked-%d", root, (int)blocked);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *v = NULL;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    unsigned char hash[32] = {0};
    uint32_t id;
    assert(vault_upload_start(v, &owner, 3, hash, "a", "", &id) == VAULT_OK);
    VaultPayloadKind other = blocked == VAULT_PART ? VAULT_BIN : VAULT_PART;
    quota_file(dir, id, other, "abc");
    assert(vault_payload_path(dir, id, blocked, file) && !TEST_MKDIR(file));

    writes_left = 1;
    assert(vault_upload_cancel(v, &owner, id) == VAULT_STORAGE && writes_left == 1);
    writes_left = 0;
    vault_close(v);
    uint64_t size;
    assert(vault_payload_size(dir, id, blocked, file, &size) == PAYLOAD_ERROR);
    VaultPayloadStatus status = vault_payload_size(dir, id, other, file, &size);
    if (blocked == VAULT_PART) {
        assert(status == PAYLOAD_PRESENT && size == 3);
    } else {
        assert(status == PAYLOAD_ABSENT);
    }

    assert(vault_payload_path(dir, id, blocked, file) && !rmdir(file));
    assert(vault_open(dir, &v) == VAULT_OK);
    VaultUpload upload;
    assert(vault_upload_status(v, &owner, id, &upload) == VAULT_OK);
    assert(upload.state == VAULT_UPLOAD_ACTIVE);
    assert(vault_upload_cancel(v, &owner, id) == VAULT_OK);
    assert(vault_payload_size(dir, id, VAULT_PART, file, &size) == PAYLOAD_ABSENT);
    assert(vault_payload_size(dir, id, VAULT_BIN, file, &size) == PAYLOAD_ABSENT);
    vault_close(v);
}

/* A failed directory sync leaves both upload names absent but the reservation
 * active. Reclaim has already recorded its deletion and must not repeat it. */
static void failed_discard_sync(const char *root, const char *source) {
    Principal owner = {.subject = "test:owner",
                       .capabilities = CAP_VAULT_READ | CAP_VAULT_MANAGE | CAP_VAULT_UPLOAD};
    char dir[VAULT_ROOT_CAPACITY], path[VAULT_PATH_CAPACITY];
    int n = snprintf(dir, sizeof(dir), "%s/discard-sync", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *v = NULL;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    VaultEntry entry;
    assert(vault_import(v, &owner, source, "a", "", &entry) == VAULT_OK && entry.id == 1);
    uint32_t id;
    assert(vault_upload_start(v, &owner, 7, entry.sha256, "b", "", &id) == VAULT_OK && id == 2);
    quota_file(dir, id, VAULT_PART, "payload");
    quota_file(dir, id, VAULT_BIN, "payload");

    uint32_t events = v->event_count;
    root_syncs_left = 1;
    assert(vault_upload_cancel(v, &owner, id) == VAULT_STORAGE);
    assert(!root_syncs_left && v->event_count == events);
    uint64_t size;
    assert(vault_payload_size(dir, id, VAULT_PART, path, &size) == PAYLOAD_ABSENT);
    assert(vault_payload_size(dir, id, VAULT_BIN, path, &size) == PAYLOAD_ABSENT);
    root_syncs_left = 1;
    assert(vault_reclaim(v, &owner, 1) == VAULT_STORAGE);
    assert(!root_syncs_left && v->event_count == events + 1);
    assert(vault_payload_size(dir, 1, VAULT_BIN, path, &size) == PAYLOAD_ABSENT);
    vault_close(v);

    assert(vault_open(dir, &v) == VAULT_OK);
    VaultUpload upload;
    assert(vault_upload_status(v, &owner, id, &upload) == VAULT_OK);
    assert(upload.state == VAULT_UPLOAD_ACTIVE && upload.received == 0);
    assert(vault_info(v, &owner, 1, &entry) == VAULT_NOT_FOUND);
    root_syncs_left = 3;
    assert(vault_reclaim(v, &owner, 1) == VAULT_OK && root_syncs_left == 2);
    assert(v->event_count == events + 1);
    assert(vault_upload_cancel(v, &owner, id) == VAULT_OK && root_syncs_left == 1);
    assert(v->event_count == events + 2);
    root_syncs_left = 0;
    vault_close(v);
}

/* Reclaim must record deletion before unlinking. Cancellation deliberately
 * removes uncommitted bytes first. Simulate failures on both sides of sync. */
static void failed_removal(const char *root, const char *source, int cancel, int on_sync) {
    Principal owner = {
        "test:owner", CAP_VAULT_READ | CAP_VAULT_UPLOAD | CAP_VAULT_MANAGE, 0, 0, {0}, {0}};
    char dir[3500];
    int n = snprintf(dir, sizeof(dir), "%s/remove-%d-%d", root, cancel, on_sync);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *v = NULL;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    VaultEntry entry;
    uint32_t id;
    char file[4096];
    if (cancel) {
        unsigned char hash[32] = {0};
        uint32_t received;
        assert(vault_upload_start(v, &owner, 2, hash, "a", "", &id) == VAULT_OK);
        assert(vault_upload_write(v, &owner, id, 0, (const unsigned char *)"A", 1, &received) ==
               VAULT_OK);
        assert(received == 1);
        assert(vault_payload_path(dir, id, VAULT_PART, file));
    } else {
        assert(vault_import(v, &owner, source, "a", "", &entry) == VAULT_OK);
        id = entry.id;
        assert(vault_payload_path(dir, id, VAULT_BIN, file));
    }
    uint64_t size;
    assert(vault_file_size(file, &size) == 1 && size == (cancel ? 1u : 7u));
    unsigned *counter = on_sync ? &syncs_left : &writes_left;
    *counter = 1;
    VaultResult result = cancel ? vault_upload_cancel(v, &owner, id) : vault_reclaim(v, &owner, id);
    assert(!*counter && result == VAULT_STORAGE);
    vault_close(v);

    assert(vault_file_size(file, &size) == (cancel ? 0 : 1));
    assert(vault_open(dir, &v) == VAULT_OK);
    if (cancel) {
        VaultUpload upload;
        assert(vault_upload_status(v, &owner, id, &upload) == VAULT_OK);
        assert(upload.state == (on_sync ? VAULT_UPLOAD_CANCELLED : VAULT_UPLOAD_ACTIVE));
        assert(upload.received == 0);
        assert(vault_upload_cancel(v, &owner, id) == VAULT_OK);
        assert(vault_upload_status(v, &owner, id, &upload) == VAULT_OK);
        assert(upload.state == VAULT_UPLOAD_CANCELLED);
    } else {
        VaultResult expected = on_sync ? VAULT_NOT_FOUND : VAULT_OK;
        assert(vault_info(v, &owner, id, &entry) == expected);
        assert(vault_reclaim(v, &owner, id) == VAULT_OK);
        assert(vault_info(v, &owner, id, &entry) == VAULT_NOT_FOUND);
    }
    assert(vault_file_size(file, &size) == 0);
    vault_close(v);
}

/* Try shorter, same-size and longer replacements. Only equal lengths
 * reach the digest comparison. None may sync or publish a new payload. */
static void mismatched_payload(const char *root, const char *source, const char *replacement) {
    Principal owner = {
        "test:owner", CAP_VAULT_READ | CAP_VAULT_UPLOAD | CAP_VAULT_MANAGE, 0, 0, {0}, {0}};
    char dir[3500], file[4096];
    int n = snprintf(dir, sizeof(dir), "%s/mismatch-%zu", root, strlen(replacement));
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *v = NULL;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    VaultEntry original, out = {.id = 99};
    assert(vault_import(v, &owner, source, "a", "", &original) == VAULT_OK);
    assert(vault_payload_path(dir, original.id, VAULT_BIN, file));
    FILE *blob = fopen(file, "wb");
    assert(blob && fputs(replacement, blob) >= 0 && !fclose(blob));

    syncs_left = 1;
    assert(vault_copy(v, &owner, original.id, "", &out) == VAULT_STORAGE);
    assert(syncs_left == 1 && out.id == 99);
    syncs_left = 0;
    assert(vault_payload_path(dir, original.id + 1, VAULT_BIN, file));
    uint64_t size;
    assert(vault_file_size(file, &size) == 0);
    assert(vault_hide(v, &owner, original.id) == VAULT_OK);
    syncs_left = 1;
    assert(vault_restore(v, &owner, original.id) == VAULT_STORAGE && syncs_left == 1);
    syncs_left = 0;

    uint32_t id, received;
    assert(vault_upload_start(v, &owner, 7, original.sha256, "b", "", &id) == VAULT_OK);
    assert(id == original.id + 1);
    const unsigned char *bytes = (const unsigned char *)replacement;
    uint32_t initial = strlen(replacement) == 6 ? 6 : 7;
    assert(vault_upload_write(v, &owner, id, 0, bytes, initial, &received) == VAULT_OK);
    assert(received == initial);
    /* A valid prefix with a stray byte must not be accepted as a complete file. */
    if (strlen(replacement) > 7) {
        assert(vault_payload_path(dir, id, VAULT_PART, file));
        blob = fopen(file, "wb");
        assert(blob && fputs(replacement, blob) >= 0 && !fclose(blob));
        VaultUpload state;
        assert(vault_upload_status(v, &owner, id, &state) == VAULT_STORAGE);
        assert(state.size == 7 && !state.received);
        assert(vault_upload_write(v, &owner, id, 6, bytes + 6, 1, &received) == VAULT_STORAGE);
        assert(!received && vault_file_size(file, &size) == 1 && size == 8);
    }
    syncs_left = 1;
    assert(vault_upload_finish(v, &owner, id, &out) == VAULT_INVALID);
    assert(syncs_left == 1 && out.id == 99);
    syncs_left = 0;
    vault_close(v);
    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_copy(v, &owner, original.id, "", &out) == VAULT_NOT_FOUND);
    assert(vault_upload_cancel(v, &owner, id) == VAULT_OK);
    vault_close(v);
}

/* The old literal search and the hierarchical views use the same names.
 * News includes descendants even before the catalog is configured. */
static void category_scopes(void) {
    const char *parent = "A/\xe3\x81\x82";
    VaultEntry entry = {0};
    VaultFilter filter = {.kind = VAULT_FILTER_SEARCH, .query = "", .category = parent};
    strcpy(entry.category, parent);
    assert(vault_filter_matches(&filter, &entry, 0));
    assert(vault_filter_matches(&filter, &entry, 1));
    strcat(entry.category, "/child/file");
    assert(!vault_filter_matches(&filter, &entry, 0));
    assert(vault_filter_matches(&filter, &entry, 1));
    filter.kind = VAULT_FILTER_NEWS;
    assert(vault_filter_matches(&filter, &entry, 0));
    strcpy(entry.category, parent);
    strcat(entry.category, "x/child");
    assert(!vault_filter_matches(&filter, &entry, 0));
    assert(!vault_filter_matches(&filter, &entry, 1));
    filter.category = "";
    assert(vault_filter_matches(&filter, &entry, 0));
    entry.category[0] = 0;
    assert(vault_filter_matches(&filter, &entry, 1));
}

/* Legacy file categories can have missing components. A delegation covers
 * exactly the named board and descendants separated by a literal slash. */
static void delegated_categories(void) {
    static const char *const names[] = {"", "A", "A/B", "A/B/C", "A/BB", "AB", "a"};
    static const char *const targets[] = {
        "",       "A",  "a",  "A/B", "A/BB", "A/B/C", "A/BBB", "AB/C", "A/B/C/deep/new",
        "A/B//d", "A/", "/A", "a/B", "Other"};
    enum { COUNT = sizeof(names) / sizeof(*names) };
    Principal reader = {"test:scope", CAP_VAULT_READ, 0, 0, {0}, {0}};
    Vault *v = calloc(1, sizeof(*v));
    assert(v && !vault_access_category(&v->catalog, &reader, "A/B"));
    for (unsigned i = 0; i < COUNT; i++) {
        char text[241];
        vault_policy_format(text, names[i], "none", "none");
        assert(vault_catalog_apply_policy(&v->catalog, text));
    }
    for (unsigned mask = 0; mask < (1u << COUNT); mask++) {
        for (unsigned i = 0; i < COUNT; i++) {
            strcpy(v->catalog.boards[i].sigop, mask & (1u << i) ? reader.subject : "other");
        }
        for (size_t j = 0; j < sizeof(targets) / sizeof(*targets); j++) {
            int expected = 0;
            for (unsigned i = 0; i < COUNT; i++) {
                expected |= (mask & (1u << i)) && vault_category_under(targets[j], names[i]);
            }
            assert(vault_access_category(&v->catalog, &reader, targets[j]) == expected);
        }
    }
    reader.capabilities = 0;
    assert(!vault_access_category(&v->catalog, &reader, "A/B/C/deep/new"));
    reader.capabilities = CAP_VAULT_MANAGE;
    assert(vault_access_category(&v->catalog, &reader, "Other"));
    free(v);
}

/* A copy needs both scopes. A menu can receive a category change but
 * not a payload. An ancestor can manage old files under a missing name,
 * never turn that missing name into a destination. */
static void file_board_pairs(void) {
    Vault *v = calloc(1, sizeof(*v));
    assert(v);
    Principal p = {"test:operator", CAP_VAULT_READ, 0, 0, {0}, {0}};
    VaultDestination dest;
    assert(vault_resolve_destination(&v->catalog, "New", &dest));
    assert(!vault_access_pair(&v->catalog, &p, "Old", &dest));
    assert(vault_catalog_apply_policy(&v->catalog, "-|none|none"));
    assert(vault_catalog_apply_policy(&v->catalog, "Old|none|none"));
    assert(vault_catalog_apply_policy(&v->catalog, "New|none|none"));
    for (unsigned mask = 0; mask < 32; mask++) {
        int source = !!(mask & (1 | 4));
        int target = !!(mask & (2 | 4));
        p.capabilities = mask & 8 ? 0 : CAP_VAULT_READ;
        if (mask & 4) {
            p.capabilities |= CAP_VAULT_MANAGE;
        } else if (mask & 8) {
            source = target = 0;
        }
        strcpy(v->catalog.boards[1].sigop, mask & 1 ? p.subject : "other");
        strcpy(v->catalog.boards[2].sigop, mask & 2 ? p.subject : "other");
        v->catalog.boards[2].layout.menu = !!(mask & 16);
        assert(vault_resolve_destination(&v->catalog, NULL, &dest));
        assert(vault_access_pair(&v->catalog, &p, "Old", &dest) == source);
        assert(!vault_resolve_destination(&v->catalog, "New/Missing", &dest));
        assert(vault_resolve_destination(&v->catalog, "New", &dest));
        assert(vault_access_pair(&v->catalog, &p, "New", &dest) == target);
        assert(vault_access_pair(&v->catalog, &p, "Old", &dest) == (source && target));
        assert(vault_access_pair(&v->catalog, &p, "Old/Missing", &dest) == (source && target));
        assert(!vault_access_copy(&v->catalog, &p, "Old", "New/Missing"));
        int copy = source && target && !(mask & 16);
        assert(vault_access_copy(&v->catalog, &p, "Old", "New") == copy);
        assert(vault_access_copy(&v->catalog, &p, "Old/Missing", "New") == copy);
    }
    free(v);
}

static void invalid_principal(const VaultCatalog *catalog, const Principal *p) {
    assert(!vault_capable(p, 0));
    assert(!vault_access_or_manager(p, CAP_VAULT_UPLOAD));
    assert(!vault_access_manage(catalog, p, -1));
    assert(!vault_access_manage(catalog, p, 0));
}

static void operation_capabilities(void) {
    VaultCatalog *catalog = calloc(1, sizeof(*catalog));
    assert(catalog && vault_catalog_apply_policy(catalog, "-|all|all"));
    Principal p = {.capabilities = CAP_VAULT_MANAGE};
    invalid_principal(catalog, NULL);
    invalid_principal(catalog, &p);
    strcpy(p.subject, "test:\n");
    invalid_principal(catalog, &p);
    memset(p.subject, 'x', sizeof(p.subject));
    invalid_principal(catalog, &p);
    p.subject[VAULT_PUBLISHER_BYTES] = '\0';
    assert(vault_access_or_manager(&p, CAP_VAULT_READ));
    assert(vault_access_manage(catalog, &p, -1));

    strcpy(catalog->boards[0].sigop, "test:operator");
    for (unsigned mask = 0; mask < 8; mask++) {
        p.capabilities = mask;
        int global = !!(mask & CAP_VAULT_MANAGE);
        strcpy(p.subject, "test:operator");
        for (unsigned required = 0; required < 8; required++) {
            int all = (mask & required) == required;
            assert(vault_capable(&p, required) == all);
            assert(vault_access_or_manager(&p, required) == (all || global));
        }
        assert(vault_access_manage(catalog, &p, -1) == global);
        assert(vault_access_manage(catalog, &p, 0) == (global || (mask & CAP_VAULT_READ)));
        strcpy(p.subject, "test:other");
        assert(vault_access_manage(catalog, &p, 0) == global);
    }
    free(catalog);
}

/* Each request must check the current ancestor grants and policy. Only
 * existing records can use delegated access to a missing destination. */
static void board_access_paths(void) {
    Vault *v = calloc(1, sizeof(*v));
    assert(v);
    const char *names[] = {"", "Games", "Games/New"};
    Principal reader = {"user", CAP_VAULT_READ | CAP_VAULT_UPLOAD, 0, 0, {0}, {0}};
    for (unsigned i = 0; i < 3; i++) {
        char text[241];
        vault_policy_format(text, names[i], "all", "all");
        assert(vault_catalog_apply_policy(&v->catalog, text));
        v->catalog.boards[i].revision = 11 + i;
    }
    for (unsigned mask = 0; mask < 256; mask++) {
        for (unsigned i = 0; i < 3; i++) {
            reader.vault_grants[i + 1] = mask & (1u << i) ? 11 + i : 10 + i;
        }
        strcpy(v->catalog.boards[1].sigop, mask & 8 ? reader.subject : "other");
        reader.capabilities = CAP_VAULT_READ | CAP_VAULT_UPLOAD;
        if (mask & 16) {
            reader.capabilities |= CAP_VAULT_MANAGE;
        }
        char text[241];
        vault_policy_format(text, names[0], mask & 32 ? "none" : "all", "all");
        assert(vault_catalog_apply_policy(&v->catalog, text));
        vault_policy_format(text, names[2], "all", mask & 64 ? "none" : "all");
        assert(vault_catalog_apply_policy(&v->catalog, text));
        v->catalog.boards[2].layout.menu = !!(mask & 128);
        int manager = !!(mask & 24);
        int readable = manager || ((mask & 7) == 7 && !(mask & 32));
        int upload = readable && !(mask & 128) && (manager || !(mask & 64));
        assert(vault_access_category(&v->catalog, &reader, names[2]) == manager);
        assert(vault_access_existing(&v->catalog, &reader, names[2], VAULT_FILE_READ) == readable);
        assert(vault_access_existing(&v->catalog, &reader, names[2], VAULT_FILE_UPLOAD) == upload);
        assert(vault_access_existing(&v->catalog, &reader, "Games/Missing", VAULT_FILE_READ) ==
               manager);
        VaultDestination dest;
        assert(!vault_resolve_destination(&v->catalog, "Games/Missing", &dest));
    }
    free(v);
}

/* Exercise every catalog slot without requiring one durable sync per board. */
static void full_board_catalog(void) {
    Vault *v = calloc(1, sizeof(*v));
    assert(v && vault_catalog_index(&v->catalog, "") == -1);
    assert(vault_catalog_apply_policy(&v->catalog, "-|all|none"));
    assert(!vault_catalog_apply_policy(&v->catalog, "missing/sub|all|none"));
    char name[32], text[241];
    for (unsigned i = 1; i < VAULT_CATALOG_CAPACITY; i++) {
        snprintf(name, sizeof(name), "Board%04u", VAULT_CATALOG_CAPACITY - i);
        assert(vault_catalog_index(&v->catalog, name) == -1);
        vault_policy_format(text, name, "all", "none");
        assert(vault_catalog_apply_policy(&v->catalog, text));
    }
    assert(v->catalog.board_count == VAULT_CATALOG_CAPACITY &&
           vault_catalog_index(&v->catalog, "") == 0);
    assert(!vault_catalog_apply_policy(&v->catalog, "extra|none|none"));
    assert(vault_catalog_apply_policy(&v->catalog, "Board0001|none|none"));
    assert(!strcmp(v->catalog.boards[VAULT_CATALOG_CAPACITY - 1].policy.read, "none"));
    for (unsigned i = 1; i < VAULT_CATALOG_CAPACITY; i++) {
        snprintf(name, sizeof(name), "Board%04u", i);
        assert(vault_catalog_index(&v->catalog, name) == (int)(VAULT_CATALOG_CAPACITY - i));
        name[0] = 'b';
        assert(vault_catalog_index(&v->catalog, name) == -1);
    }
    free(v);
}

static void checked_metadata(Vault *v, char tag, uint32_t id, const char *text) {
    unsigned char row[VAULT_RECORD_BYTES];
    VaultEvent event = {.file = id, .at = 42, .action = tag};
    strcpy(event.actor, "test:scope");
    strcpy(event.after, text);
    vault_record_event(row, &event);
    assert(vault_record_seal(row));
    VaultEvent decoded = {.action = tag, .sequence = 13};
    assert(vault_catalog_apply_event(&v->catalog, row, &decoded));
}

/* These three orders differ: insertion, exact-name lookup and display priority. */
static void stable_catalog_indices(void) {
    Vault *v = calloc(1, sizeof(*v));
    assert(v && vault_catalog_apply_policy(&v->catalog, "-|all|none"));
    assert(vault_catalog_apply_policy(&v->catalog, "z|all|none"));
    assert(vault_catalog_apply_policy(&v->catalog, "z/leaf|all|none"));
    assert(vault_catalog_order(&v->catalog)[2] == 2);
    assert(vault_catalog_apply_policy(&v->catalog, "a|all|none"));
    assert(vault_catalog_order(&v->catalog)[3] == 3);
    checked_metadata(v, 'n', 2, "Zed");
    checked_metadata(v, 'v', 2, "BOARD 9 42");
    checked_metadata(v, 'v', 4, "BOARD 9 7");
    const unsigned first[] = {0, 2, 1, 3};
    assert(!memcmp(vault_catalog_order(&v->catalog), first, sizeof(first)));
    assert(vault_catalog_apply_policy(&v->catalog, "z|none|none"));
    assert(!strcmp(v->catalog.boards[1].display, "Zed") && v->catalog.boards[1].layout.keep == 42);
    checked_metadata(v, 'v', 4, "BOARD 3 7");
    const unsigned next[] = {0, 2, 3, 1};
    assert(!memcmp(vault_catalog_order(&v->catalog), next, sizeof(next)));
    assert(vault_catalog_index(&v->catalog, "z") == 1 &&
           vault_catalog_index(&v->catalog, "a") == 3);
    assert(vault_catalog_parent(&v->catalog, 2) == 1 && vault_catalog_parent(&v->catalog, 0) == -1);
    assert(vault_catalog_ancestor(&v->catalog, "z/leaf/missing/item") == 2);
    assert(vault_catalog_ancestor(&v->catalog, "z/leaflet/item") == 1);
    assert(vault_catalog_ancestor(&v->catalog, "zz/leaf/item") == 0);
    free(v);
}

static void register_file(Vault *v, uint32_t id, const char *owner, VaultEntryKind kind) {
    unsigned char row[VAULT_RECORD_BYTES];
    VaultEntry entry = {.id = id, .created = 10};
    strcpy(entry.name, "file.txt");
    strcpy(entry.publisher, owner);
    vault_record_entry(row, &entry, kind);
    assert(vault_record_seal(row) && apply_record(v, row));
}

static void replay_change(Vault *v, uint32_t id, char action, const char *actor, const char *value,
                          const char *before) {
    unsigned char row[VAULT_RECORD_BYTES];
    VaultEvent e = {.file = id, .action = action, .at = 25};
    strcpy(e.actor, actor);
    strcpy(e.after, value);
    vault_record_event(row, &e);
    uint32_t count = v->event_count;
    assert(vault_record_seal(row));
    assert(apply_record(v, row) == (before != NULL));
    assert(v->event_count == count + (before != NULL));
    if (before) {
        const VaultEvent *record = vault_event(v, count);
        assert(record->sequence == count + 1 && record->file == id && record->action == action);
        assert(!strcmp(record->before, before) && !strcmp(record->after, value));
    }
}

/* A policy names its board in the text and always carries ID zero. Metadata
 * addresses an existing one-based ID, even while inserting a new policy. */
static void replay_catalog_targets(void) {
    Vault *v = calloc(1, sizeof(*v));
    assert(v);
    replay_change(v, 1, 'B', "test:a", "-|all|none", NULL);
    replay_change(v, 0, 'B', "test:a", "child|all|none", NULL);
    replay_change(v, 1, 'n', "test:a", "missing", NULL);
    assert(!v->catalog.board_count);
    replay_change(v, 0, 'B', "test:a", "-|all|none", "");
    replay_change(v, 1, 'B', "test:a", "child|all|none", NULL);
    replay_change(v, UINT32_MAX, 'B', "test:a", "child|all|none", NULL);
    replay_change(v, 0, 'B', "test:a", "child|invalid|none", NULL);
    replay_change(v, 0, 'n', "test:a", "bad", NULL);
    replay_change(v, 2, 'n', "test:a", "bad", NULL);
    assert(v->catalog.board_count == 1 && !v->catalog.boards[0].display[0]);

    replay_change(v, 0, 'B', "test:a", "child|all|none", "");
    replay_change(v, 2, 'n', "test:a", "display", "");
    replay_change(v, 2, 'i', "test:a", "3", "");
    replay_change(v, 0, 'B', "test:a", "child|none|none", NULL);
    assert(!strcmp(v->catalog.boards[1].policy.read, "all"));
    replay_change(v, 2, 'j', "test:a", "abc", "");
    replay_change(v, 2, 'k', "test:a", "", "");
    replay_change(v, 0, 'B', "test:a", "child|none|none", "");
    const VaultCatalogBoard *child = &v->catalog.boards[1];
    assert(v->catalog.board_count == 2 && child->parent == 0);
    assert(!strcmp(child->policy.read, "none") && !strcmp(child->display, "display"));
    assert(!strcmp(child->info, "abc") && !v->catalog.guide.board);
    assert(!v->last && !v->active.count && v->event_count == 7);
    vault_close(v);
}

/* Exercise the locked checks after the public capability gates. Exhaust the
 * event budget so an authorized reclaim stops before touching the payload. */
static void publisher_permissions(void) {
    Vault *v = calloc(1, sizeof(*v));
    assert(v);
    register_file(v, 1, "test:owner", VAULT_PUBLICATION);
    v->quota.events = v->event_count;
    assert(vault_catalog_apply_policy(&v->catalog, "-|all|all"));
    assert(vault_catalog_apply_policy(&v->catalog, "Docs|all|all"));
    assert(vault_catalog_apply_policy(&v->catalog, "Docs/Sub|all|all"));
    VaultCatalogBoard *parent = &v->catalog.boards[1];
    VaultCatalogBoard *child = &v->catalog.boards[2];
    parent->revision = 8;
    for (unsigned mask = 0; mask < 128; mask++) {
        Principal p = {"test:owner", CAP_VAULT_READ | CAP_VAULT_UPLOAD, 0, 0, {0}, {0}};
        if (mask & 1) {
            strcpy(p.subject, "test:other");
        }
        if (mask & 2) {
            p.capabilities |= CAP_VAULT_MANAGE;
        }
        strcpy(parent->sigop, mask & 4 ? p.subject : "test:other-sigop");
        p.vault_grants[2] = mask & 8 ? 8 : 7;
        assert(vault_catalog_apply_policy(&v->catalog,
                                          mask & 16 ? "Docs/Sub|all|all" : "Docs/Sub|all|none"));
        child->layout.menu = !!(mask & 32);
        VaultEntry *entry = &vault_file(v, 1)->entry;
        strcpy(entry->category, mask & 64 ? "Docs/Missing" : "Docs/Sub");
        int manager = !!(mask & (2 | 4));
        int publish = manager || (!(mask & (1 | 32 | 64)) && (mask & 8) && (mask & 16));
        assert(vault_access_property(&v->catalog, &p, entry, VAULT_EDIT_NAME) == manager);
        assert(vault_access_property(&v->catalog, &p, entry, VAULT_EDIT_OWNER) == manager);
        assert(vault_access_property(&v->catalog, &p, entry, VAULT_EDIT_ASCII) == publish);
        assert(vault_access_property(&v->catalog, &p, entry, VAULT_EDIT_DESCRIPTION) == publish);
        assert(reclaim_locked(v, -1, &p, 1) == (publish ? VAULT_LIMIT : VAULT_DENIED));
    }
    assert(v->event_count == 1 && !v->broken);
    vault_close(v);
}

/* File IDs can skip a number. A slot below the high-water mark does not
 * imply publication or upload ownership. No case below may append a record. */
static void sparse_file_lookups(void) {
    Vault *v = calloc(1, sizeof(*v));
    assert(v);
    Principal owner = {"test:a", CAP_VAULT_UPLOAD, 0, 0, {0}, {0}};
    register_file(v, 2, owner.subject, VAULT_PUBLICATION);
    register_file(v, 4, owner.subject, VAULT_RESERVATION);
    static const struct {
        uint32_t id;
        VaultResult upload;
        VaultResult protocol;
    } cases[] = {
        {0, VAULT_INVALID, VAULT_NOT_FOUND},
        {1, VAULT_NOT_FOUND, VAULT_DENIED},
        {2, VAULT_NOT_FOUND, VAULT_DENIED},
        {3, VAULT_NOT_FOUND, VAULT_DENIED},
        {4, VAULT_OK, VAULT_OK},
        {5, VAULT_NOT_FOUND, VAULT_NOT_FOUND},
        {VAULT_ID_MAX, VAULT_NOT_FOUND, VAULT_NOT_FOUND},
        {UINT32_MAX, VAULT_INVALID, VAULT_NOT_FOUND},
    };
    replay_change(v, 4, 'Q', owner.subject, "LINE", "");
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        uint32_t id = cases[i].id;
        const VaultFileState *entry = vault_lookup_indexed(v, id);
        assert((entry != NULL) == (id == 2));
        const VaultFileState *upload = NULL;
        assert(upload_access(v, &owner, id, UPLOAD_OWNER, &upload) == cases[i].upload);
        assert((upload != NULL) == (id == 4));
        assert(log_upload_protocol(v, -1, &owner, id, "LINE") == cases[i].protocol);
    }
    assert(v->last == 4 && v->event_count == 3 && v->active.count == 1);
    vault_close(v);
}

/* Check the actual wire offsets, not just a round trip through the same codec. */
static void vault_entry_wire_bytes(void) {
    VaultEntry file = {
        .id = 29,
        .size = 7,
        .created = UINT64_C(4294967299),
        .name = "item",
        .description = "memo",
        .publisher = "owner",
        .category = "a/b",
    };
    memset(file.sha256, 0x5a, sizeof(file.sha256));
    unsigned char expected[640] = {'r'};
    record_put32(expected + 4, 29);
    record_put32(expected + 8, 7);
    record_put64(expected + 12, UINT64_C(4294967299));
    memset(expected + 20, 0x5a, 32);
    record_put32(expected + 52, 4);
    record_put32(expected + 56, 4);
    memcpy(expected + 60, "item", 4);
    memcpy(expected + 188, "memo", 4);
    memcpy(expected + 444, "owner", 5);
    record_put32(expected + 524, 5);
    record_put32(expected + 528, 3);
    memcpy(expected + 532, "a/b", 3);
    unsigned digest = 0;
    assert(EVP_Digest(expected, 608, expected + 608, &digest, EVP_sha256(), NULL) && digest == 32);

    unsigned char row[640];
    assert(sizeof(row) == VAULT_RECORD_BYTES);
    memset(row, 0xff, sizeof(row));
    vault_record_entry(row, &file, VAULT_RESERVATION);
    assert(vault_record_seal(row) && !memcmp(row, expected, sizeof(row)));
    VaultEntry decoded;
    assert(vault_record_read_entry(row, &decoded));
    assert(!strcmp(decoded.category, "a/b") && decoded.created == file.created);
    row[639] ^= 1;
    assert(!vault_record_read_entry(row, &decoded));
    row[607] = 1;
    assert(vault_record_seal(row) && !vault_record_read_entry(row, &decoded));
}

static void vault_event_wire_bytes(void) {
    VaultEvent event = {
        .file = 29, .at = UINT64_C(4294967301), .action = 'E', .actor = "owner", .after = "new"};
    unsigned char expected[640] = {'E'};
    record_put32(expected + 4, 29);
    record_put64(expected + 8, UINT64_C(4294967301));
    record_put32(expected + 16, 5);
    record_put32(expected + 20, 3);
    memcpy(expected + 24, "owner", 5);
    memcpy(expected + 104, "new", 3);
    unsigned digest = 0;
    assert(EVP_Digest(expected, 608, expected + 608, &digest, EVP_sha256(), NULL) && digest == 32);
    unsigned char row[640];
    memset(row, 0xff, sizeof(row));
    vault_record_event(row, &event);
    assert(vault_record_seal(row) && !memcmp(row, expected, sizeof(row)));
    VaultEvent decoded = {.action = 'E'};
    assert(vault_record_read_file_event(row, &decoded, 29));
    assert(!strcmp(decoded.after, "new") && decoded.at == event.at);
    row[608] ^= 1;
    assert(!vault_record_read_file_event(row, &decoded, 29));
}

/* Old D records omit the category and contain the entry itself. They hide
 * a matching entry without deleting it or changing its current board. */
static void replay_legacy_hide(void) {
    Vault *v = calloc(1, sizeof(*v));
    assert(v);
    unsigned char row[VAULT_RECORD_BYTES];
    VaultEntry entry = {.id = 8, .created = 29, .name = "old.bin", .publisher = "test:a"};
    vault_record_entry(row, &entry, VAULT_PUBLICATION);
    row[0] = 'D';
    assert(vault_record_seal(row) && !apply_record(v, row));
    assert(!v->event_count && !v->last);
    strcpy(entry.category, "Docs");
    vault_record_entry(row, &entry, VAULT_PUBLICATION);
    assert(row[0] == 'a' && vault_record_seal(row) && apply_record(v, row));
    assert(!apply_record(v, row) && v->event_count == 1);
    const VaultEvent *published = vault_event(v, 0);
    assert(published->action == 'A' && published->at == 29 && published->file == 8);
    assert(!strcmp(published->actor, "test:a"));
    entry.category[0] = 0;
    entry.size = 1;
    vault_record_entry(row, &entry, VAULT_PUBLICATION);
    row[0] = 'D';
    assert(vault_record_seal(row) && !apply_record(v, row));
    assert(v->event_count == 1 && !vault_file(v, 8)->hidden);
    entry.size = 0;
    vault_record_entry(row, &entry, VAULT_PUBLICATION);
    row[0] = 'D';
    assert(vault_record_seal(row) && apply_record(v, row));
    assert(!apply_record(v, row) && v->event_count == 2 && v->last == 8);
    const VaultEvent *hidden = vault_event(v, 1);
    assert(hidden->action == 'D' && hidden->file == 8 && !hidden->at);
    assert(!strcmp(hidden->actor, "unknown"));
    const VaultFileState *file = vault_file(v, 8);
    assert(file->hidden && !file->deleted && !strcmp(file->entry.category, "Docs"));
    replay_change(v, 8, 'S', "test:b", "", "");
    assert(!vault_file(v, 8)->hidden);
    vault_close(v);
}

/* A correctly sealed plain entry may open an empty index only as A/a or R/r.
 * Legacy lowercase rows without a category still have their original byte tag. */
static void replay_entry_tags(void) {
    unsigned char row[VAULT_RECORD_BYTES];
    VaultEntry entry = {.id = 1, .name = "file.txt", .publisher = "test:a"};
    vault_record_entry(row, &entry, VAULT_PUBLICATION);
    Vault *v = calloc(1, sizeof(*v));
    assert(v);
    for (unsigned tag = 0; tag <= UINT8_MAX; tag++) {
        row[0] = (unsigned char)tag;
        assert(vault_record_seal(row));
        if (tag == 'A' || tag == 'a' || tag == 'R' || tag == 'r') {
            assert(apply_record(v, row));
            int reserved = tag == 'R' || tag == 'r';
            assert(v->last == 1 && v->event_count == 1);
            assert(v->active.count == (unsigned)reserved);
            assert(vault_event(v, 0)->action == (reserved ? 'R' : 'A'));
            vault_close(v);
            v = calloc(1, sizeof(*v));
            assert(v);
        } else {
            assert(!apply_record(v, row));
            assert(!v->last && !v->event_count && !v->active.count);
        }
        unsigned expected = tag == 'a' ? 'A' : tag == 'r' ? 'R' : tag;
        assert(vault_record_action(row) == expected);
        assert(row[0] == tag);
    }
    vault_close(v);
}

static void replay_reservation_ids(void) {
    Vault *v = calloc(1, sizeof(*v));
    assert(v);
    register_file(v, 3, "test:a", VAULT_RESERVATION);
    unsigned char row[VAULT_RECORD_BYTES];
    VaultEntry entry = {
        .id = 7, .created = 23, .name = "part", .publisher = "test:a", .category = "Docs"};
    vault_record_entry(row, &entry, VAULT_RESERVATION);
    assert(row[0] == 'r' && vault_record_seal(row) && apply_record(v, row));
    const VaultEvent *registered = vault_event(v, 1);
    assert(registered->action == 'R' && registered->at == 23 && registered->file == 7);
    assert(!strcmp(registered->actor, "test:a"));
    entry.id = 9;
    vault_record_entry(row, &entry, VAULT_RESERVATION);
    assert(vault_record_seal(row) && !apply_record(v, row));
    assert(v->last == 7 && v->event_count == 2 && v->active.count == 2);
    assert(!vault_file(v, 9)->upload.id);
    replay_change(v, 3, 'X', "test:a", "", "");
    assert(apply_record(v, row) && v->last == 9 && v->active.count == 2);
    assert(v->active.ids[0] == 7 && v->active.ids[1] == 9);
    assert(!strcmp(vault_file(v, 9)->upload.category, "Docs"));
    vault_close(v);
}

/* A reservation occupies a journal row now and a second row at completion.
 * Replay ignores the local write quota but must still leave room for the outcome. */
static void reservation_budget(void) {
    Vault *v = calloc(1, sizeof(*v));
    assert(v);
    v->quota.events = 4;
    register_file(v, 1, "test:a", VAULT_RESERVATION);
    assert(vault_index_has_room(v, 2) && !vault_index_has_room(v, 3) &&
           !vault_index_has_room(v, SIZE_MAX));
    register_file(v, 2, "test:b", VAULT_RESERVATION);
    assert(vault_index_has_room(v, 0) && !vault_index_has_room(v, 1));
    v->quota.events = 3;
    assert(!vault_index_has_room(v, 0));
    replay_change(v, 1, 'X', "test:a", "", "");
    assert(v->event_count == 3 && v->active.count == 1 && !vault_index_has_room(v, 0));

    /* Call only the entry decoder near the format limit. No huge index is needed. */
    unsigned char row[VAULT_RECORD_BYTES];
    VaultEntry entry = {.id = 3, .name = "file.txt", .publisher = "test:b"};
    vault_record_entry(row, &entry, VAULT_RESERVATION);
    assert(vault_record_seal(row));
    VaultEvent event = {.action = (char)vault_record_action(row)};
    assert(event.action == 'R');
    v->event_count = VAULT_ID_MAX - 2;
    assert(!apply_entry_record(v, row, &event));
    assert(v->last == 2 && v->active.count == 1 && !vault_file(v, 3)->upload.id);
    v->event_count--;
    assert(apply_entry_record(v, row, &event));
    assert(v->last == 3 && v->active.count == 2 && event.action == 'R');
    vault_close(v);
}

/** A full roster blocks a fresh publisher, but consumes neither ID nor event. */
static void replay_full_roster(void) {
    Vault *v = calloc(1, sizeof(*v));
    assert(v);
    for (unsigned slot = 0; slot < VAULT_UPLOADS; slot++) {
        char owner[32];
        int length = snprintf(owner, sizeof(owner), "test:%u", slot);
        assert(length > 0 && (size_t)length < sizeof(owner));
        register_file(v, slot + 1, owner, VAULT_RESERVATION);
    }
    VaultEntry entry = {.id = VAULT_UPLOADS + 1, .name = "new", .publisher = "test:new"};
    unsigned char row[VAULT_RECORD_BYTES];
    vault_record_entry(row, &entry, VAULT_RESERVATION);
    assert(vault_record_seal(row) && !apply_record(v, row));
    assert(v->active.count == VAULT_UPLOADS && v->event_count == VAULT_UPLOADS);
    assert(v->last == VAULT_UPLOADS && !vault_file(v, entry.id)->upload.id);
    replay_change(v, 2, 'X', "test:1", "", "");
    assert(apply_record(v, row));
    assert(v->active.count == VAULT_UPLOADS && v->event_count == VAULT_UPLOADS + 2);
    assert(v->active.ids[0] == 1 && v->active.ids[1] == 3);
    assert(v->active.ids[VAULT_UPLOADS - 1] == entry.id && v->last == entry.id);
    assert(active_by_subject(v, "test:new") == 1 && !active_by_subject(v, "test:1"));
    vault_close(v);
}

static void refuse_invalid_registration(void) {
    VaultFileState file = {0};
    VaultActiveUploads active = {.count = VAULT_UPLOADS};
    VaultEntry entry = {.id = 19, .created = 7, .name = "note", .publisher = "test:c"};
    VaultEvent event = {.file = 19, .action = 'R'};
    assert(!vault_file_apply_entry(&file, &active, &entry, &event));
    assert(!file.upload.id && !file.state && active.count == VAULT_UPLOADS);
    event.action = 'Q';
    assert(!vault_file_apply_entry(&file, &active, &entry, &event));
    assert(!file.entry.id && !file.upload.id && !event.at && !*event.actor);
    event.action = 'A';
    assert(vault_file_apply_entry(&file, &active, &entry, &event));
    assert(file.entry.id == 19 && !file.upload.id && active.count == VAULT_UPLOADS);
}

/* No lookup or writes are needed to check an outcome against the live slots. */
static void check_slot_removal(void) {
    VaultActiveUploads active = {.ids = {2, 5, 7}, .count = 3};
    VaultFileState file = {.upload = {.id = 4, .publisher = "test:a"},
                           .state = VAULT_UPLOAD_ACTIVE};
    VaultEvent event = {.file = 4, .action = 'P', .actor = "test:a", .at = 41};
    assert(!vault_file_apply_event(&file, &active, &event));
    assert(!file.entry.id && file.state == VAULT_UPLOAD_ACTIVE && active.count == 3);
    active.ids[1] = 4;
    assert(vault_file_apply_event(&file, &active, &event));
    assert(active.count == 2 && active.ids[0] == 2 && active.ids[1] == 7);
    assert(file.entry.id == 4 && file.entry.created == 41 && file.state == VAULT_UPLOAD_COMMITTED);
}

/* A rejected event must not consume a reservation or create an audit record.
 * Resolve the middle reservation first, then both of its neighbors. */
static void replay_uploads(void) {
    Vault *v = calloc(1, sizeof(*v));
    assert(v);
    register_file(v, 2, "test:a", VAULT_RESERVATION);
    register_file(v, 3, "test:b", VAULT_RESERVATION);
    register_file(v, 4, "test:a", VAULT_RESERVATION);
    replay_change(v, 1, 'Q', "test:a", "COPY", NULL);
    replay_change(v, 3, 'Q', "test:b", "ZMODEM", "");
    replay_change(v, 3, 'P', "test:a", "", NULL);
    replay_change(v, 3, 'X', "test:b", "bad", NULL);
    assert(active_by_subject(v, "test:a") == 2 && active_by_subject(v, "test:b") == 1);
    replay_change(v, 3, 'P', "test:b", "", "");
    assert(vault_file(v, 3)->entry.created == 25);
    assert(!strcmp(vault_file(v, 3)->protocol, "ZMODEM"));
    replay_change(v, 3, 'P', "test:b", "", NULL);
    replay_change(v, 3, 'X', "test:b", "", NULL);
    replay_change(v, 2, 'X', "test:a", "", "");
    assert(!vault_file(v, 2)->entry.id && active_by_subject(v, "test:a") == 1);
    replay_change(v, 4, 'P', "test:a", "", "");
    assert(!active_by_subject(v, "test:a") && !active_by_subject(v, "test:b"));
    vault_close(v);
}

/* Copy metadata follows publication. Replay keeps the old values for audit
 * and distinguishes a temporary hide from a permanent deletion. */
static void replay_copy(void) {
    Vault *v = calloc(1, sizeof(*v));
    assert(v);
    register_file(v, 1, "test:a", VAULT_PUBLICATION);
    replay_change(v, 1, 'Q', "test:a", "COPY", "");
    replay_change(v, 1, 'Q', "test:a", "", NULL);
    replay_change(v, 1, 'Q', "test:a", "012345678901", NULL);
    replay_change(v, 1, 'Q', "test:a", "01234567890", "COPY");
    replay_change(v, 1, 'T', "test:a", "1", "");
    assert(vault_file(v, 1)->entry.ascii);
    replay_change(v, 1, 'N', "test:a", "other.txt", "file.txt");
    replay_change(v, 1, 'O', "test:a", "test:b", "test:a");
    replay_change(v, 1, 'E', "test:a", "note", "");
    replay_change(v, 1, 'E', "test:a", "note", NULL);
    replay_change(v, 1, 'H', "test:a", "", "");
    replay_change(v, 1, 'H', "test:a", "", NULL);
    replay_change(v, 1, 'C', "test:a", "new", NULL);
    replay_change(v, 1, 'S', "test:a", "", "");
    replay_change(v, 1, 'C', "test:a", "new", "");
    replay_change(v, 1, 'F', "test:a", "", "");
    replay_change(v, 1, 'S', "test:a", "", NULL);
    assert(vault_file(v, 1)->deleted && vault_file(v, 1)->hidden);
    vault_close(v);
}

static void check_snapshot_prefix(const char *output, long expected, unsigned rows,
                                  const char *actions) {
    FILE *file = fopen(output, "rb");
    assert(file && !fseek(file, 0, SEEK_END) && ftell(file) == expected);
    if (rows) {
        assert(!fseek(file, VAULT_HEADER_BYTES, SEEK_SET));
        for (unsigned i = 0; i < rows; i++) {
            unsigned char row[VAULT_RECORD_BYTES];
            assert(fread(row, 1, sizeof(row), file) == sizeof(row));
            assert(vault_record_action(row) == (unsigned char)actions[i]);
        }
    }
    assert(!fclose(file));
}

/* A failed write leaves the prior prefix. A failed sync leaves that record too,
 * but neither failure permits the next one. Check order as well as length. */
static void snapshot_interruptions(Vault *v, const char *root, const char *actions) {
    const unsigned records = (unsigned)strlen(actions);
    char output[4096];
    int n;
    for (int on_sync = 0; on_sync <= 1; on_sync++) {
        unsigned *counter = on_sync ? &syncs_left : &writes_left;
        /* Include the header write and the final sync. */
        for (unsigned stage = 1; stage <= records + 1; stage++) {
            n = snprintf(output, sizeof(output), "%s/partial-%d-%u", root, on_sync, stage);
            assert(n > 0 && (size_t)n < sizeof(output));
            *counter = stage;
            assert(vault_compact_index(v, output) == VAULT_STORAGE && !*counter);
            unsigned rows = stage > 1 ? stage - 2 : 0;
            if (on_sync) {
                rows = stage > records ? records : stage;
            }
            long expected =
                (on_sync || stage > 1) ? VAULT_HEADER_BYTES + rows * VAULT_RECORD_BYTES : 0;
            check_snapshot_prefix(output, expected, rows, actions);
        }
    }
    n = snprintf(output, sizeof(output), "%s/complete", root);
    assert(n > 0 && (size_t)n < sizeof(output));
    assert(vault_compact_index(v, output) == VAULT_OK);
    assert(vault_compact_index(v, output) == VAULT_STORAGE);
}

static void snapshot_file_fields(void) {
    VaultFileState file = {0};
    VaultFileSnapshot plan = {.outcome = '?'};
    assert(!vault_file_snapshot(&file, &plan) && plan.outcome == '?');

    file.upload = (VaultEntry){.id = 7, .created = 42, .publisher = "source", .name = "old"};
    file.entry = (VaultEntry){.id = 7,
                              .created = UINT64_C(5000000000),
                              .publisher = "owner",
                              .name = "current",
                              .ascii = 1};
    file.state = VAULT_UPLOAD_COMMITTED;
    file.hidden = file.deleted = 1;
    strcpy(file.protocol, "LINE");
    assert(vault_file_snapshot(&file, &plan) && plan.reservation);
    assert(!strcmp(plan.registration.name, "current"));
    assert(!strcmp(plan.registration.publisher, "source") && plan.registration.created == 42);
    assert(plan.outcome == 'P' && plan.outcome_time == UINT64_C(5000000000));
    assert(plan.owner == file.entry.publisher && plan.protocol == file.protocol);
    assert(plan.ascii && plan.visibility == 'F');

    file.entry = (VaultEntry){0};
    file.hidden = file.deleted = 0;
    file.protocol[0] = 0;
    file.state = VAULT_UPLOAD_CANCELLED;
    assert(vault_file_snapshot(&file, &plan) && plan.reservation);
    assert(plan.outcome == 'X' && !plan.outcome_time && !strcmp(plan.registration.name, "old"));
    assert(!plan.owner && !plan.protocol && !plan.ascii && !plan.visibility);
    file.state = VAULT_UPLOAD_ACTIVE;
    assert(vault_file_snapshot(&file, &plan) && plan.reservation && !plan.outcome);
}

static void snapshot_file_failures(const char *root, const char *source) {
    Principal manager = {
        "test:manager", CAP_VAULT_READ | CAP_VAULT_MANAGE | CAP_VAULT_UPLOAD, 0, 0, {0}, {0}};
    char dir[3500];
    int n = snprintf(dir, sizeof(dir), "%s/file-fields", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *v = NULL;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    VaultEntry entry;
    uint32_t id, received;
    const unsigned char bytes[] = "payload";
    assert(vault_import(v, &manager, source, "a", "", &entry) == VAULT_OK);
    assert(vault_upload_start(v, &manager, 7, entry.sha256, "b", "", &id) == VAULT_OK);
    assert(vault_upload_write(v, &manager, id, 0, bytes, 7, &received) == VAULT_OK &&
           received == 7);
    assert(vault_upload_finish(v, &manager, id, &entry) == VAULT_OK);
    assert(vault_ascii(v, &manager, id, 1) == VAULT_OK);
    assert(vault_owner(v, &manager, id, "test:other") == VAULT_OK);
    assert(vault_upload_protocol(v, &manager, id, "LINE") == VAULT_OK);
    assert(vault_hide(v, &manager, id) == VAULT_OK);
    /* A cancelled reservation has an outcome, a pending one has none.
     * Reclamation of a direct publication must not become a reversible hide. */
    assert(vault_upload_start(v, &manager, 7, entry.sha256, "c", "", &id) == VAULT_OK);
    assert(vault_upload_protocol(v, &manager, id, "LINE") == VAULT_OK);
    assert(vault_upload_cancel(v, &manager, id) == VAULT_OK);
    assert(vault_upload_start(v, &manager, 7, entry.sha256, "d", "", &id) == VAULT_OK);
    assert(vault_import(v, &manager, source, "e", "", &entry) == VAULT_OK);
    assert(vault_reclaim(v, &manager, entry.id) == VAULT_OK);
    snapshot_interruptions(v, dir, "ARQPOTHRQXRAF");
    vault_close(v);
}

static void snapshot_failures(const char *root) {
    Principal manager = {"test:manager", CAP_VAULT_READ | CAP_VAULT_MANAGE, 0, 0, {0}, {0}};
    char dir[3500];
    int n = snprintf(dir, sizeof(dir), "%s/board", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *v = NULL;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    assert(vault_board_set(v, &manager, "", "all", "none") == VAULT_OK);
    assert(vault_board_metadata(v, &manager, "", 'n', "Library") == VAULT_OK);
    assert(vault_board_metadata(v, &manager, "", 'o', "staff") == VAULT_OK);
    assert(vault_password(v, &manager, "", "fixture only") == VAULT_OK);
    assert(vault_board_metadata(v, &manager, "", 'i', "guide") == VAULT_OK);

    snapshot_interruptions(v, root, "Bnopvijk");
    vault_close(v);
}

/* Opening an absent vault must not initialize it. Reject an existing regular
 * file and a link to a real vault before touching the index. */
static void vault_directory_contract(const char *root, const char *source) {
    char dir[VAULT_ROOT_CAPACITY], long_name[VAULT_ROOT_CAPACITY + 1];
    memset(long_name, 'x', sizeof(long_name) - 1);
    long_name[sizeof(long_name) - 1] = 0;
    Vault *v = NULL;
    assert(vault_init(NULL) == VAULT_INVALID && vault_open(NULL, &v) == VAULT_INVALID && !v);
    assert(vault_init(long_name) == VAULT_INVALID);
    assert(vault_open(long_name, &v) == VAULT_INVALID && !v);
    assert(vault_open(source, &v) == VAULT_INVALID && !v);

    int n = snprintf(dir, sizeof(dir), "%s/root-check", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    assert(vault_open(dir, &v) == VAULT_INVALID && !v);
    assert(!TEST_MKDIR(dir));
    assert(vault_open(dir, &v) == VAULT_STORAGE && !v);
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    vault_close(v);
#ifndef _WIN32
    char link_path[VAULT_ROOT_CAPACITY];
    n = snprintf(link_path, sizeof(link_path), "%s/root-alias", root);
    assert(n > 0 && (size_t)n < sizeof(link_path));
    assert(!symlink("root-check", link_path));
    assert(vault_init(link_path) == VAULT_INVALID);
    assert(vault_open(link_path, &v) == VAULT_INVALID && !v);
    assert(!unlink(link_path));
#endif
}

/* Creation reports a bad limits file directly. Reusing an existing index
 * preserves the older initialization error contract, without rewriting it. */
static void index_initialization(const char *root) {
    char dir[VAULT_ROOT_CAPACITY], limits[VAULT_PATH_CAPACITY];
    int n = snprintf(dir, sizeof(dir), "%s/init", root);
    assert(n > 0 && (size_t)n < sizeof(dir) && !TEST_MKDIR(dir));
    n = snprintf(limits, sizeof(limits), "%s/limits.conf", dir);
    assert(n > 0 && (size_t)n < sizeof(limits));
    FILE *file = fopen(limits, "wb");
    assert(file && fputs("max_files=-1\n", file) >= 0 && !fclose(file));
    assert(vault_init(dir) == VAULT_INVALID);
    assert(vault_init(dir) == VAULT_STORAGE);
    Vault *v = NULL;
    assert(vault_open(dir, &v) == VAULT_INVALID && !v);
    assert(!remove(limits));
    assert(vault_init(dir) == VAULT_OK);
}

/* Losing the lock race leaves a reusable handle. Losing replay retires
 * it. Neither failure may transfer the descriptor to the caller. */
static void index_descriptors(const char *root) {
    char dir[VAULT_ROOT_CAPACITY];
    int n = snprintf(dir, sizeof(dir), "%s/index-fd", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *v = NULL;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);

    int fd = -99;
    locks_left = reads_left = 1;
    trace.index_fd = -1;
    trace.count = 0;
    trace.enabled = 1;
    assert(vault_index_begin(v, &fd) == VAULT_BUSY);
    assert(!locks_left && reads_left == 1 && !v->broken && fd == -99);
    assert(trace.index_fd >= 0 && trace.count == 1 && trace.operations[0] == 'C');
    assert(trace.descriptors[0] == trace.index_fd);

    reads_left = 0;
    trace.index_fd = -1;
    assert(vault_index_begin(v, &fd) == VAULT_OK);
    assert(fd >= 0 && trace.index_fd == fd && trace.count == 1);
    assert(!vault_close_fd(fd) && trace.count == 2 && trace.descriptors[1] == fd);

    fd = -99;
    reads_left = 1;
    trace.index_fd = -1;
    assert(vault_index_begin(v, &fd) == VAULT_STORAGE);
    assert(!reads_left && v->broken && fd == -99);
    assert(trace.index_fd >= 0 && trace.count == 3 && !strcmp(trace.operations, "CCC"));
    assert(trace.descriptors[2] == trace.index_fd);
    trace.index_fd = -1;
    assert(vault_index_begin(v, &fd) == VAULT_STORAGE && fd == -99);
    assert(trace.index_fd == -1 && trace.count == 3);
    trace.enabled = 0;
    vault_close(v);
}

/* A missing path has not changed the cache. Losing the guard in a guide
 * sequence leaves a prefix that neither this handle nor a new one can use. */
static void index_recovery_boundary(const char *root) {
    char dir[VAULT_ROOT_CAPACITY];
    char path[VAULT_PATH_CAPACITY];
    char saved[VAULT_PATH_CAPACITY];
    int n = snprintf(dir, sizeof(dir), "%s/recovery", root);
    assert(n > 0 && (size_t)n < sizeof(dir) && vault_index_path(dir, path));
    n = snprintf(saved, sizeof(saved), "%s/saved", dir);
    assert(n > 0 && (size_t)n < sizeof(saved));
    Vault *v = NULL;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    Principal manager = {"test:manager", CAP_VAULT_READ | CAP_VAULT_MANAGE, 0, 0, {0}, {0}};
    assert(vault_board_set(v, &manager, "", "all", "none") == VAULT_OK);

    VaultBoard board;
    assert(!rename(path, saved));
    int fd = -99;
    assert(vault_index_begin(v, &fd) == VAULT_STORAGE && fd == -99 && !v->broken);
    assert(vault_board_get(v, &manager, "", &board) == VAULT_STORAGE);
    assert(!v->broken && v->event_count == 1);
    assert(!rename(saved, path));
    assert(vault_board_get(v, &manager, "", &board) == VAULT_OK);
    assert(!board.info[0] && v->event_count == 1);

    unsigned remaining = 1;
    vault_set_guard(v, allow_until, &remaining);
    assert(vault_board_metadata(v, &manager, "", 'i', "guide") == VAULT_DENIED);
    assert(!remaining && v->broken && v->event_count == 2);
    vault_set_guard(v, NULL, NULL);
    assert(vault_board_get(v, &manager, "", &board) == VAULT_STORAGE);
    vault_close(v);
    assert(vault_open(dir, &v) == VAULT_STORAGE && !v);
}

/* Rejecting a write is recoverable. Once I/O starts, only complete records
 * advance a handle's cursor, even when another handle has a longer prefix. */
static void index_progress(const char *root) {
    char dir[VAULT_ROOT_CAPACITY];
    int n = snprintf(dir, sizeof(dir), "%s/progress", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *writer = NULL, *reader = NULL;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &writer) == VAULT_OK);
    assert(vault_open(dir, &reader) == VAULT_OK);
    Principal manager = {"test:manager", CAP_VAULT_READ | CAP_VAULT_MANAGE, 0, 0, {0}, {0}};
    unsigned remaining = 0;
    vault_set_guard(writer, allow_until, &remaining);
    assert(vault_board_set(writer, &manager, "", "all", "none") == VAULT_DENIED);
    vault_set_guard(writer, NULL, NULL);
    writer->quota.events = 0;
    assert(vault_board_set(writer, &manager, "", "all", "none") == VAULT_LIMIT);
    assert(!writer->broken && !writer->event_count && writer->loaded == VAULT_HEADER_BYTES);

    writer->quota.events = 3;
    assert(vault_board_set(writer, &manager, "", "all", "none") == VAULT_OK);
    assert(vault_board_set(writer, &manager, "", "all", "all") == VAULT_OK);
    assert(writer->event_count == 2);
    assert(writer->loaded == VAULT_HEADER_BYTES + 2 * VAULT_RECORD_BYTES);
    int fd = -1;
    reads_left = 3; /* Header and first row succeed. */
    assert(vault_index_begin(reader, &fd) == VAULT_STORAGE && fd == -1 && !reads_left);
    assert(reader->broken && reader->event_count == 1);
    assert(reader->loaded == VAULT_HEADER_BYTES + VAULT_RECORD_BYTES);
    assert(vault_index_begin(reader, &fd) == VAULT_STORAGE && fd == -1);
    vault_close(reader);
    assert(vault_open(dir, &reader) == VAULT_OK);
    assert(reader->loaded == writer->loaded && reader->event_count == writer->event_count);

    syncs_left = 1;
    assert(vault_board_set(writer, &manager, "", "all", "none") == VAULT_STORAGE);
    assert(!syncs_left && writer->broken && writer->event_count == 2);
    assert(writer->loaded == reader->loaded && vault_index_begin(writer, &fd) == VAULT_STORAGE &&
           fd == -1);
    vault_close(reader);
    vault_close(writer);
}

/* The reader sees each new record once. After a failed replay its borrowed
 * cache is unusable even if the original file is restored under the same name. */
static void index_reload(const char *root, const char *source) {
    char dir[VAULT_ROOT_CAPACITY], path[VAULT_PATH_CAPACITY];
    int n = snprintf(dir, sizeof(dir), "%s/reload", root);
    assert(n > 0 && (size_t)n < sizeof(dir) && vault_index_path(dir, path));
    Vault *writer = NULL, *reader = NULL;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &reader) == VAULT_OK);
    assert(vault_open(dir, &writer) == VAULT_OK);
    Principal manager = {"test:manager", CAP_VAULT_READ | CAP_VAULT_MANAGE, 0, 0, {0}, {0}};
    VaultEntry entry;
    assert(vault_import(writer, &manager, source, "test", "", &entry) == VAULT_OK);
    vault_close(writer);
    assert(vault_init(dir) == VAULT_OK && reader->event_count == 0);
    unsigned char saved[VAULT_HEADER_BYTES + VAULT_RECORD_BYTES];
    FILE *file = fopen(path, "rb");
    assert(file && fread(saved, 1, sizeof(saved), file) == sizeof(saved));
    assert(fgetc(file) == EOF && !fclose(file));

    enum { SHRUNK, BAD_HEADER, SHORT_TAIL, BAD_RECORD };
    for (int fault = SHRUNK; fault <= BAD_RECORD; fault++) {
        int fd = -1;
        assert(vault_index_begin(reader, &fd) == VAULT_OK && reader->event_count == 1);
        assert(!vault_close_fd(fd));
        assert(vault_index_begin(reader, &fd) == VAULT_OK && reader->event_count == 1);
        assert(!vault_close_fd(fd));
        file = fopen(path, "wb");
        assert(file);
        unsigned char data[sizeof(saved)];
        memcpy(data, saved, sizeof(data));
        size_t bytes = fault == SHRUNK ? VAULT_HEADER_BYTES : sizeof(data);
        if (fault == BAD_HEADER) {
            data[0] ^= 1;
        }
        assert(fwrite(data, 1, bytes, file) == bytes);
        if (fault == SHORT_TAIL) {
            assert(fputc(0, file) == 0);
        } else if (fault == BAD_RECORD) {
            unsigned char bad[VAULT_RECORD_BYTES] = {0};
            assert(fwrite(bad, 1, sizeof(bad), file) == sizeof(bad));
        }
        assert(!fclose(file));
        fd = -1;
        assert(vault_index_begin(reader, &fd) == VAULT_STORAGE && fd == -1 && reader->broken);
        file = fopen(path, "wb");
        assert(file && fwrite(saved, 1, sizeof(saved), file) == sizeof(saved) && !fclose(file));
        assert(vault_index_begin(reader, &fd) == VAULT_STORAGE && fd == -1);
        vault_close(reader);
        assert(vault_open(dir, &reader) == VAULT_OK && reader->last == entry.id);
    }
    vault_close(reader);
}

/* Never mistake a failed probe for an absent file or for a valid empty one. */
static void payload_measurement(const char *root) {
    char file[VAULT_PATH_CAPACITY];
    assert(vault_payload_path(root, 1, VAULT_BIN, file));
    uint64_t size = 19;
    assert(vault_file_size(root, &size) == -1 && size == 19);
    assert(vault_file_size(file, &size) == 0 && size == 19);
    FILE *out = fopen(file, "wb");
    assert(out && !fclose(out));
    assert(vault_file_size(file, &size) == 1 && !size);
    assert(!vault_remove_payload(root, 0, VAULT_BIN));
    assert(!vault_remove_payload(root, 1, (VaultPayloadKind)99));
    assert(vault_file_size(file, &size) == PAYLOAD_PRESENT && !size);
    assert(vault_remove_payload(root, 1, VAULT_BIN));
    assert(vault_remove_payload(root, 1, VAULT_BIN));
}

/* Isolate descriptor selection from the journal. The final name wins over
 * a partial file, and a failed probe never permits creating a substitute. */
static void upload_file_selection(const char *root) {
    char dir[VAULT_ROOT_CAPACITY];
    int n = snprintf(dir, sizeof(dir), "%s/upload-selection", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *v = NULL;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    char bin[VAULT_PATH_CAPACITY], part[VAULT_PATH_CAPACITY];
    assert(vault_payload_path(dir, 1, VAULT_BIN, bin));
    assert(vault_payload_path(dir, 1, VAULT_PART, part));
    VaultUploadSource source = {.fd = -1};
    VaultUploadPart resume = {.fd = -1, .size = 17};
    uint64_t size;
    uint32_t offset = 9;
    assert(vault_upload_received(v->root, 1, 8, &offset) == VAULT_OK && offset == 0);
    assert(vault_open_upload_finish(v->root, 1, 8, &source) == VAULT_STORAGE);
    assert(source.fd == -1 && errno == ENOENT);
    assert(vault_open_upload_finish(v->root, 1, 0, &source) == VAULT_OK);
    assert(!source.staged && !vault_close_fd(source.fd));
    assert(vault_file_size(part, &size) == PAYLOAD_PRESENT && !size);
    assert(vault_file_size(bin, &size) == PAYLOAD_ABSENT);
    FILE *out = fopen(part, "wb");
    assert(out && fputs("abc", out) >= 0 && !fclose(out));
    assert(vault_upload_received(v->root, 1, 2, &offset) == VAULT_STORAGE && !offset);
    assert(vault_open_upload_part(v->root, 1, 2, &resume) == VAULT_STORAGE);
    assert(resume.fd == -1 && resume.size == 17);
    assert(vault_open_upload_part(v->root, 1, 3, &resume) == VAULT_OK);
    assert(resume.size == 3 && !vault_close_fd(resume.fd));
    assert(vault_upload_received(v->root, 1, 8, &offset) == VAULT_OK && offset == 3);

    out = fopen(bin, "wb");
    assert(out && fputs("ok", out) >= 0 && !fclose(out));
    assert(vault_upload_received(v->root, 1, 8, &offset) == VAULT_OK && offset == 2);
    resume = (VaultUploadPart){.fd = -1, .size = 19};
    assert(vault_open_upload_part(v->root, 1, 8, &resume) == VAULT_INVALID);
    assert(resume.fd == -1 && resume.size == 19);
    assert(vault_open_upload_finish(v->root, 1, 8, &source) == VAULT_OK);
    assert(source.staged && vault_file_size(bin, &size) == PAYLOAD_PRESENT && size == 2);
    assert(vault_check_payload_length(source.fd, 8) == VAULT_INVALID);
    assert(vault_check_payload_length(source.fd, 2) == VAULT_OK && !vault_close_fd(source.fd));
    assert(!remove(bin) && !TEST_MKDIR(bin));
    assert(vault_upload_received(v->root, 1, 8, &offset) == VAULT_STORAGE && offset == 2);
    source = (VaultUploadSource){.fd = -1, .staged = 1};
    assert(vault_open_upload_part(v->root, 1, 8, &resume) == VAULT_STORAGE);
    assert(resume.fd == -1 && resume.size == 19);
    assert(vault_open_upload_finish(v->root, 1, 8, &source) == VAULT_STORAGE);
    assert(source.fd == -1 && source.staged);
    vault_close(v);
}

/* A second handle may change visibility after the reader cached an entry.
 * Index-only pages and direct payload reads must observe the same grants. */
static void check_browse_visibility(Vault *v, const Principal *p, int visible) {
    VaultEntry rows[VAULT_PAGE_ENTRIES];
    VaultCategory categories[VAULT_PAGE_ENTRIES];
    size_t count;
    uint32_t next;
    size_t expected = visible ? 1 : 0;
    assert(vault_list(v, p, 0, rows, &count, &next) == VAULT_OK && count == expected && !next);
    assert(vault_search(v, p, 0, "sample", NULL, rows, &count, &next) == VAULT_OK);
    assert(count == expected && !next);
    assert(vault_news(v, p, 0, 0, rows, &count, &next) == VAULT_OK && count == expected && !next);
    assert(vault_categories(v, p, 0, categories, &count, &next) == VAULT_OK);
    assert(count == expected && !next);
    if (visible) {
        assert(rows[0].id == 1 && categories[0].count == 1);
    }
    VaultResult result = visible ? VAULT_OK : VAULT_NOT_FOUND;
    VaultEntry detail = {.id = 99};
    char protocol[VAULT_PROTOCOL_BYTES + 1] = "unchanged";
    unsigned char bytes[8] = {0};
    assert(vault_info(v, p, 1, &detail) == result);
    assert(vault_protocol(v, p, 1, protocol) == result);
    assert(vault_read_block(v, p, 1, 0, bytes, sizeof(bytes), &count) == result);
    if (visible) {
        assert(detail.id == 1 && !strcmp(protocol, "UNKNOWN"));
        assert(count == 7 && !memcmp(bytes, "payload", count));
    } else {
        assert(detail.id == 99 && !strcmp(protocol, "unchanged"));
        assert(!count && !bytes[0]);
    }
}

static void browse_after_change(const char *root, const char *source) {
    char dir[VAULT_ROOT_CAPACITY];
    int n = snprintf(dir, sizeof(dir), "%s/browse", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *writer = NULL;
    Vault *reader = NULL;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &writer) == VAULT_OK);
    Principal admin = {"test:manager", CAP_VAULT_READ | CAP_VAULT_MANAGE, 0, 0, {0}, {0}};
    Principal member = {"test:reader", CAP_VAULT_READ, 0, 0, {0}, {0}};
    VaultEntry file;
    assert(vault_board_set(writer, &admin, "", "all", "none") == VAULT_OK);
    assert(vault_import(writer, &admin, source, "sample", "", &file) == VAULT_OK);
    assert(vault_open(dir, &reader) == VAULT_OK);
    check_browse_visibility(reader, &member, 1);
    assert(vault_board_set(writer, &admin, "", "none", "none") == VAULT_OK);
    check_browse_visibility(reader, &member, 0);
    assert(vault_board_set(writer, &admin, "", "all", "none") == VAULT_OK);
    check_browse_visibility(reader, &member, 1);
    assert(vault_hide(writer, &admin, file.id) == VAULT_OK);
    check_browse_visibility(reader, &member, 0);
    assert(vault_restore(writer, &admin, file.id) == VAULT_OK);
    check_browse_visibility(reader, &member, 1);
    vault_close(reader);
    vault_close(writer);
}

/* A manager may review or cancel an upload, but cannot resume or publish it
 * on the owner's behalf. Each retry must observe changes from another handle. */
static void upload_after_change(const char *root, const char *source) {
    char dir[VAULT_ROOT_CAPACITY];
    int n = snprintf(dir, sizeof(dir), "%s/upload-scope", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *station = NULL;
    Vault *client = NULL;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &station) == VAULT_OK);
    Principal admin = {.subject = "test:admin",
                       .capabilities = CAP_VAULT_READ | CAP_VAULT_MANAGE | CAP_VAULT_UPLOAD};
    Principal owner = {.subject = "test:sender", .capabilities = CAP_VAULT_READ | CAP_VAULT_UPLOAD};
    assert(vault_board_set(station, &admin, "", "all", "all") == VAULT_OK);
    VaultEntry sample;
    assert(vault_import(station, &admin, source, "sample", "", &sample) == VAULT_OK);
    assert(vault_open(dir, &client) == VAULT_OK);
    uint32_t id;
    assert(vault_upload_start(client, &owner, 7, sample.sha256, "file", "", &id) == VAULT_OK);
    assert(vault_upload_protocol(client, &owner, id, "LINE") == VAULT_OK);
    assert(vault_upload_protocol(station, &admin, id, "LINE") == VAULT_DENIED);
    const unsigned char text[] = "payload";
    uint32_t end;
    assert(vault_upload_write(client, &owner, id, 0, text, 3, &end) == VAULT_OK && end == 3);

    assert(vault_board_set(station, &admin, "", "all", "none") == VAULT_OK);
    VaultUpload status;
    assert(vault_upload_status(client, &owner, id, &status) == VAULT_DENIED);
    assert(vault_upload_write(client, &owner, id, 3, text + 3, 4, &end) == VAULT_DENIED && !end);
    assert(vault_upload_cancel(client, &owner, id) == VAULT_DENIED);
    VaultEntry result = {.id = 99};
    assert(vault_upload_finish(client, &owner, id, &result) == VAULT_DENIED);
    assert(vault_upload_status(station, &admin, id, &status) == VAULT_OK);
    assert(status.state == VAULT_UPLOAD_ACTIVE && status.received == 3);
    assert(vault_upload_write(station, &admin, id, 3, text + 3, 4, &end) == VAULT_DENIED);
    assert(vault_upload_finish(station, &admin, id, &result) == VAULT_DENIED && result.id == 99);

    assert(vault_board_set(station, &admin, "", "all", "all") == VAULT_OK);
    assert(vault_upload_write(client, &owner, id, 3, text + 3, 4, &end) == VAULT_OK && end == 7);
    assert(vault_upload_finish(client, &owner, id, &result) == VAULT_OK && result.id == id);
    uint32_t events = client->event_count;
    assert(vault_upload_finish(client, &owner, id, &result) == VAULT_OK);
    assert(client->event_count == events);
    assert(vault_hide(station, &admin, id) == VAULT_OK);
    assert(vault_upload_finish(client, &owner, id, &result) == VAULT_NOT_FOUND);
    assert(vault_upload_status(station, &admin, id, &status) == VAULT_OK);
    assert(status.state == VAULT_UPLOAD_COMMITTED && status.received == 7);
    assert(vault_upload_cancel(station, &admin, id) == VAULT_INVALID);
    vault_close(client);
    vault_close(station);
}

/* A delegated writer must refresh the parent scope even for unchanged ACLs.
 * Keep the download retention policy tied to the board, including hidden files. */
static void delegated_board_changes(const char *root, const char *source) {
    char dir[VAULT_ROOT_CAPACITY];
    int n = snprintf(dir, sizeof(dir), "%s/delegation", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *station = NULL;
    Vault *client = NULL;
    Principal admin = {.subject = "test:admin", .capabilities = CAP_VAULT_READ | CAP_VAULT_MANAGE};
    Principal delegate = {.subject = "test:delegate", .capabilities = CAP_VAULT_READ};
    const char *child = "Docs/Sub";
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &station) == VAULT_OK);
    assert(vault_board_set(station, &admin, "", "all", "none") == VAULT_OK);
    assert(vault_board_set(station, &admin, "Docs", "all", "none") == VAULT_OK);
    assert(vault_board_set(station, &admin, child, "all", "none") == VAULT_OK);
    assert(vault_board_metadata(station, &admin, "Docs", 'o', delegate.subject) == VAULT_OK);
    VaultEntry file;
    assert(vault_import_in(station, &admin, source, "manual", "", child, &file) == VAULT_OK);
    assert(vault_open(dir, &client) == VAULT_OK);
    unsigned remaining = 1;
    vault_set_guard(client, allow_until, &remaining);
    assert(vault_board_set(client, &delegate, child, "all", "none") == VAULT_OK && remaining == 1);
    assert(vault_board_metadata(client, &delegate, child, 'v', "MENU 0 1") == VAULT_INVALID);
    assert(vault_board_metadata(client, &delegate, child, 'v', "BOARD 0 17") == VAULT_OK);
    assert(!remaining);
    unsigned board;
    unsigned keep;
    assert(vault_log_policy(station, file.id, &board, &keep) && board == 3 && keep == 17);

    assert(vault_board_metadata(station, &admin, "Docs", 'o', "") == VAULT_OK);
    remaining = 1;
    assert(vault_board_set(client, &delegate, child, "all", "none") == VAULT_DENIED);
    assert(vault_board_metadata(client, &delegate, child, 'o', delegate.subject) == VAULT_DENIED);
    assert(vault_board_metadata(client, &delegate, child, 'v', "BOARD 0 1") == VAULT_DENIED);
    assert(remaining == 1 && client->event_count == station->event_count);
    assert(vault_hide(station, &admin, file.id) == VAULT_OK);
    assert(vault_log_policy(client, file.id, &board, &keep) && board == 3 && keep == 17);
    assert(vault_board_metadata(station, &admin, child, 'v', "BOARD 0 42") == VAULT_OK);
    assert(vault_log_policy(client, file.id, &board, &keep) && board == 3 && keep == 42);
    vault_close(client);
    vault_close(station);
}

/* Revoking one side of a move must also affect a stale editing handle.
 * A failed directory sync leaves a deletion, not permission to retry cleanup. */
static void edits_after_delegation(const char *root, const char *source) {
    char dir[VAULT_ROOT_CAPACITY];
    int n = snprintf(dir, sizeof(dir), "%s/edit-rights", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *station = NULL;
    Vault *client = NULL;
    Principal admin = {.subject = "test:admin", .capabilities = CAP_VAULT_READ | CAP_VAULT_MANAGE};
    Principal editor = {.subject = "test:editor",
                        .capabilities = CAP_VAULT_READ | CAP_VAULT_UPLOAD};
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &station) == VAULT_OK);
    assert(vault_board_set(station, &admin, "", "all", "none") == VAULT_OK);
    assert(vault_board_set(station, &admin, "From", "all", "none") == VAULT_OK);
    assert(vault_board_set(station, &admin, "To", "all", "none") == VAULT_OK);
    assert(vault_board_metadata(station, &admin, "From", 'o', editor.subject) == VAULT_OK);
    assert(vault_board_metadata(station, &admin, "To", 'o', editor.subject) == VAULT_OK);
    VaultEntry file;
    assert(vault_import_in(station, &admin, source, "note", "", "From", &file) == VAULT_OK);
    uint32_t id = file.id;
    assert(vault_open(dir, &client) == VAULT_OK);
    assert(vault_board_metadata(station, &admin, "To", 'o', "") == VAULT_OK);
    assert(vault_category(client, &editor, id, "To") == VAULT_DENIED);
    assert(client->event_count == station->event_count);
    assert(vault_hide(client, &editor, id) == VAULT_OK);
    assert(vault_description(client, &editor, id, "edited") == VAULT_OK);
    assert(vault_board_metadata(station, &admin, "From", 'o', "") == VAULT_OK);
    assert(vault_description(client, &editor, id, "edited") == VAULT_DENIED);
    assert(vault_hide(client, &editor, id) == VAULT_DENIED);
    assert(vault_restore(client, &editor, id) == VAULT_DENIED);
    assert(vault_reclaim(client, &editor, id) == VAULT_DENIED);
    assert(client->event_count == station->event_count);
    assert(vault_restore(station, &admin, id) == VAULT_OK);
    assert(vault_board_metadata(station, &admin, "To", 'o', editor.subject) == VAULT_OK);
    assert(vault_category(client, &editor, id, "To") == VAULT_DENIED);
    assert(vault_board_metadata(station, &admin, "From", 'o', editor.subject) == VAULT_OK);
    assert(vault_category(client, &editor, id, "To") == VAULT_OK);
    assert(vault_info(client, &editor, id, &file) == VAULT_OK);
    assert(!strcmp(file.category, "To") && !strcmp(file.description, "edited"));

    root_syncs_left = 1;
    assert(vault_reclaim(client, &editor, id) == VAULT_STORAGE && !root_syncs_left);
    assert(vault_board_metadata(station, &admin, "To", 'o', "") == VAULT_OK);
    root_syncs_left = 2;
    assert(vault_reclaim(client, &editor, id) == VAULT_DENIED && root_syncs_left == 2);
    assert(vault_restore(client, &editor, id) == VAULT_NOT_FOUND);
    assert(vault_rename(client, &editor, id, "retry") == VAULT_NOT_FOUND);
    assert(vault_reclaim(station, &admin, id) == VAULT_OK && root_syncs_left == 1);
    assert(client->event_count == station->event_count);
    root_syncs_left = 0;
    vault_close(client);
    vault_close(station);
}

/* An import closes the payload before syncing its directory. Only a
 * durable payload can reach index sync. Always release index then source. */
static void import_descriptors(const char *root, const char *source, unsigned failure) {
    char dir[VAULT_ROOT_CAPACITY];
    int n = snprintf(dir, sizeof(dir), "%s/import-fd-%u", root, failure);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *v = NULL;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    Principal admin = {.subject = "test:admin", .capabilities = CAP_VAULT_MANAGE};
    VaultEntry entry;
    syncs_left = failure;
    trace.index_fd = trace.source_fd = -1;
    trace.count = 0;
    trace.enabled = 1;
    VaultResult result = vault_import(v, &admin, source, "note", "data", &entry);
    trace.enabled = 0;
    assert(!syncs_left && result == (failure ? VAULT_STORAGE : VAULT_OK));
    /* S = sync, C = close, D = directory sync (cleanup on payload failure). */
    assert(!strcmp(trace.operations, failure == 1 ? "SCDCC" : "SCDSCC"));
    assert(trace.descriptors[0] == trace.descriptors[1]);
    if (failure != 1) {
        assert(trace.descriptors[3] == trace.descriptors[4]);
    }
    assert(trace.index_fd >= 0 && trace.source_fd >= 0 && trace.index_fd != trace.source_fd);
    assert(trace.descriptors[trace.count - 2] == trace.index_fd);
    assert(trace.descriptors[trace.count - 1] == trace.source_fd);
    assert(trace.descriptors[0] != trace.index_fd && trace.descriptors[0] != trace.source_fd);
    vault_close(v);
}

static void replay_and_catalog_cases(void) {
    replay_legacy_hide();
    replay_entry_tags();
    replay_catalog_targets();
    replay_reservation_ids();
    reservation_budget();
    replay_full_roster();
    refuse_invalid_registration();
    check_slot_removal();
    publisher_permissions();
    sparse_file_lookups();
    replay_uploads();
    replay_copy();
    delegated_categories();
    category_scopes();
    operation_capabilities();
    board_access_paths();
    file_board_pairs();
    full_board_catalog();
    stable_catalog_indices();
}

static void interrupted_publications(const char *root, const char *source) {
    mismatched_payload(root, source, "payloa");
    mismatched_payload(root, source, "changed");
    mismatched_payload(root, source, "payload!");
    for (unsigned permitted = 1; permitted <= 4; permitted++) {
        interrupted_copy(root, source, permitted);
    }
    for (int sync_failure = 0; sync_failure <= 1; sync_failure++) {
        for (int copy = 0; copy <= 1; copy++) {
            failed_publication(root, source, copy, FAIL_PAYLOAD, sync_failure);
            failed_publication(root, source, copy, FAIL_ENTRY, sync_failure);
        }
        failed_publication(root, source, 1, FAIL_COPY_EVENT, sync_failure);
        failed_publication(root, source, 1, FAIL_ASCII, sync_failure);
        failed_removal(root, source, 0, sync_failure);
        failed_removal(root, source, 1, sync_failure);
    }
}

int main(int argc, char **argv) {
    assert(argc == 2);
    char source[4096];
    int n = snprintf(source, sizeof(source), "%s/input", argv[1]);
    assert(n > 0 && (size_t)n < sizeof(source));
    FILE *file = fopen(source, "wb");
    assert(file && fputs("payload", file) >= 0 && !fclose(file));
    for (unsigned failure = 0; failure <= 2; failure++) {
        import_descriptors(argv[1], source, failure);
    }
    journal_boundaries(source);
    payload_boundaries(source);
    payload_verification(source);
    fragmented_resume(argv[1], source);
    transfer_uploads(argv[1]);
    guarded_blocks(argv[1]);
    fragmented_transfers(argv[1], source);
    payload_before_index(argv[1], source);
    failed_new_sync(argv[1], source);
    failed_upload_sync(argv[1], source, 1);
    failed_upload_sync(argv[1], source, 2);
    payload_measurement(argv[1]);
    upload_file_selection(argv[1]);
    cancel_two_names(argv[1], VAULT_PART);
    cancel_two_names(argv[1], VAULT_BIN);
    failed_discard_sync(argv[1], source);
    vault_directory_contract(argv[1], source);
    index_initialization(argv[1]);
    index_reload(argv[1], source);
    index_progress(argv[1]);
    browse_after_change(argv[1], source);
    upload_after_change(argv[1], source);
    delegated_board_changes(argv[1], source);
    edits_after_delegation(argv[1], source);
    index_descriptors(argv[1]);
    index_recovery_boundary(argv[1]);
    new_entry_order(argv[1], source);
    copy_budget(argv[1], source);
    copy_disk_usage(argv[1], source);
    disk_usage_errors(argv[1]);
    configured_file_limit(argv[1], source);
    copy_lineage(argv[1], source);
    snapshot_failures(argv[1]);
    snapshot_file_fields();
    snapshot_file_failures(argv[1], source);
    vault_entry_wire_bytes();
    vault_event_wire_bytes();
    puts("PASS: vault entry and event bytes, wide timestamps, checksum and padding");
    replay_and_catalog_cases();
    interrupted_publications(argv[1], source);
    puts("PASS: reclaim and cancellation order, reopen and retry after write or sync failure");
    puts("PASS: vault payload, index and copy event write and sync failures");
    return 0;
}
