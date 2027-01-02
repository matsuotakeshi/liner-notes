/* Exercise the directory stream independently of the journal and payload backend. */
#define _POSIX_C_SOURCE 200809L
#include "vault_files.h"
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

static unsigned measured, closed;
static int fail_read, fail_close;

static struct dirent *read_entry(DIR *dir) {
    struct dirent *entry = readdir(dir);
    if (!entry && fail_read) {
        errno = EIO;
    }
    return entry;
}

static int close_directory(DIR *dir) {
    closed++;
    assert(!closedir(dir));
    if (fail_close) {
        errno = EIO;
        return -1;
    }
    return 0;
}

#undef readdir
#undef closedir
#define readdir read_entry
#define closedir close_directory
#include "../src/vault_disk_usage.c"
#undef readdir
#undef closedir

VaultPayloadStatus vault_payload_size(const char *root, uint32_t id, VaultPayloadKind kind,
                                      char file[VAULT_PATH_CAPACITY], uint64_t *size) {
    assert(id == 8 && kind == VAULT_PART && vault_payload_path(root, id, kind, file));
    measured++;
    *size = 11;
    /* Successful operations between directory reads may leave errno set. */
    errno = ENOENT;
    return PAYLOAD_PRESENT;
}

static void scan(const char *root, int read_error, int close_error) {
    VaultUsage usage = {.highest = 42, .bytes = 99};
    fail_read = read_error;
    fail_close = close_error;
    measured = closed = 0;
    VaultResult result = vault_disk_usage(root, 5, &usage);
    assert(measured == 1 && closed == 1);
    if (read_error || close_error) {
        assert(result == VAULT_STORAGE);
        assert(usage.highest == 42 && usage.bytes == 99);
    } else {
        assert(result == VAULT_OK);
        assert(usage.highest == 8 && usage.bytes == 11);
    }
}

static void path_limit(const char *tail, uint32_t id, VaultPayloadKind kind) {
    char root[VAULT_PATH_CAPACITY], path[VAULT_PATH_CAPACITY];
    size_t limit = sizeof(path) - strlen(tail) - 1;
    memset(root, 'x', limit);
    root[limit] = 0;
    assert(id ? vault_payload_path(root, id, kind, path) : vault_index_path(root, path));
    assert(!memcmp(path, root, limit) && !strcmp(path + limit, tail));

    /* One more root byte must fail before publishing a partial path. */
    root[limit] = 'x';
    root[limit + 1] = 0;
    memset(path, '?', sizeof(path));
    assert(!(id ? vault_payload_path(root, id, kind, path) : vault_index_path(root, path)));
    for (size_t i = 0; i < sizeof(path); i++) {
        assert(path[i] == '?');
    }
}

static void disk_names(void) {
    uint32_t id = 31;
    VaultPayloadKind kind = VAULT_PART;
    const char *bad[] = {"0000001.bin",      "000000001.part", "4294967296.bin",
                         "00000001.bin.old", "00000001.BIN",   "1/00000001.bin"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        assert(!vault_parse_payload(bad[i], &id, &kind));
        assert(id == 31 && kind == VAULT_PART);
    }
    assert(vault_parse_payload("00000000.bin", &id, &kind) && !id && kind == VAULT_BIN);
    assert(vault_parse_payload("4294967295.part", &id, &kind) && id == UINT32_MAX);
    assert(kind == VAULT_PART && !vault_file_id_valid(id));
    char path[VAULT_PATH_CAPACITY];
    assert(vault_payload_path("root", id, kind, path) && !strcmp(path, "root/4294967295.part"));
    char oversized[VAULT_PATH_CAPACITY];
    memset(oversized, 'x', sizeof(oversized) - 1);
    oversized[sizeof(oversized) - 1] = 0;
    assert(!vault_index_path(oversized, path));
    assert(!vault_payload_path(oversized, id, kind, path));
}

int main(int argc, char **argv) {
    assert(argc == 2);
    disk_names();
    path_limit("/index.dat", 0, VAULT_BIN);
    path_limit("/00000001.bin", 1, VAULT_BIN);
    path_limit("/99999999.part", 99999999, VAULT_PART);
    path_limit("/100000000.bin", 100000000, VAULT_BIN);
    path_limit("/4294967295.part", UINT32_MAX, VAULT_PART);
    char path[VAULT_PATH_CAPACITY];
    assert(vault_payload_path(argv[1], 8, VAULT_PART, path));
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && !close(fd));
    scan(argv[1], 0, 0);
    scan(argv[1], 1, 0);
    scan(argv[1], 0, 1);
    scan(argv[1], 1, 1);
    scan(argv[1], 0, 0);
    assert(!remove(path));
    puts("PASS: vault directory scan commits totals only after EOF and close");
    return 0;
}
