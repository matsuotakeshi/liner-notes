/* Exercise failures before and after the first index write with real files. */
#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#ifdef _WIN32
#include <io.h>
#endif

typedef enum { FAIL_PAYLOAD = 1, FAIL_ENTRY, FAIL_COPY_EVENT } FailureStage;
static unsigned writes_left, syncs_left;

static int fail_now(unsigned *remaining) {
    if (*remaining && --*remaining == 0) {
        errno = EIO;
        return 1;
    }
    return 0;
}

#ifdef _WIN32
static int test_write(int fd, const void *bytes, unsigned size) {
    return fail_now(&writes_left) ? -1 : _write(fd, bytes, size);
}
static int test_sync(int fd) {
    return fail_now(&syncs_left) ? -1 : _commit(fd);
}
#define _write test_write
#define _commit test_sync
#else
static ssize_t test_write(int fd, const void *bytes, size_t size) {
    return fail_now(&writes_left) ? -1 : storage_write(fd, bytes, size);
}
static int test_sync(int fd) {
    struct stat st;
    assert(!storage_fstat(fd, &st));
    if (S_ISREG(st.st_mode) && fail_now(&syncs_left)) {
        return -1;
    }
    return storage_sync(fd);
}
#define storage_write test_write
#define storage_sync test_sync
#endif

#undef _POSIX_C_SOURCE
#include "../src/vault.c"
#ifdef _WIN32
#undef _write
#undef _commit
#else
#undef storage_write
#undef storage_sync
#endif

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
    int recorded = stage == FAIL_COPY_EVENT || (stage == FAIL_ENTRY && on_sync);
    assert(vault_info(v, &manager, id, &out) == (recorded ? VAULT_OK : VAULT_NOT_FOUND));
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

int main(int argc, char **argv) {
    assert(argc == 2);
    char source[4096];
    int n = snprintf(source, sizeof(source), "%s/input", argv[1]);
    assert(n > 0 && (size_t)n < sizeof(source));
    FILE *file = fopen(source, "wb");
    assert(file && fputs("payload", file) >= 0 && !fclose(file));
    for (int sync_failure = 0; sync_failure <= 1; sync_failure++) {
        for (int copy = 0; copy <= 1; copy++) {
            failed_publication(argv[1], source, copy, FAIL_PAYLOAD, sync_failure);
            failed_publication(argv[1], source, copy, FAIL_ENTRY, sync_failure);
        }
        failed_publication(argv[1], source, 1, FAIL_COPY_EVENT, sync_failure);
    }
    puts("PASS: vault payload, index and copy event write and sync failures");
    return 0;
}
