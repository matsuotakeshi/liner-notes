/* Quota changes are process-local. Run with a fresh scratch path. */
#define _POSIX_C_SOURCE 200809L
#include "runtime_limit_config.h"
#include "runtime_limits.h"
#include <assert.h>
#include <inttypes.h>

static int load(const char *path, const char *contents) {
    FILE *file = fopen(path, "wb");
    assert(file);
    assert(fputs(contents, file) >= 0);
    assert(!fclose(file));
    return ln_limits_load(path);
}

static void check_ceilings(const char *path) {
    static const struct {
        const char *field;
        const char *suffix;
        uint64_t maximum;
    } limits[] = {{"members", "MEMBERS", MEMBER_MAX},
                  {"boards", "BOARDS", CATALOG_MAX},
                  {"input_bytes", "INPUT", INPUT_LINE_MAX},
                  {"body_bytes", "BODY", CONTENT_BODY},
                  {"connections", "CONNECTIONS", CONNECTION_MAX},
                  {"transfers", "TRANSFERS", ZMODEM_MAX},
                  {"file_bytes", "FILE", VAULT_MAX_BYTES},
                  {"batch_files", "BATCH_FILES", BATCH_CAPACITY},
                  {"batch_bytes", "BATCH_BYTES", VAULT_BATCH_BYTES}};
    for (size_t i = 0; i < sizeof(limits) / sizeof(*limits); i++) {
        char line[96];
        uint64_t maximum = limits[i].maximum;
        int size = snprintf(line, sizeof(line), "%s=%" PRIu64, limits[i].field, maximum);
        assert(size > 0 && (size_t)size < sizeof(line));
        assert(load(path, line));
        assert(ln_limit_default(limits[i].suffix, maximum, 0) == maximum);
        size = snprintf(line, sizeof(line), "%s=%" PRIu64 "\n", limits[i].field, maximum + 1);
        assert(size > 0 && (size_t)size < sizeof(line));
        assert(!load(path, line));
        assert(ln_limit_default(limits[i].suffix, maximum, 0) == maximum);
    }
}

static void check_transfer_limits(const char *path) {
    assert(load(path, "# local quotas\r\n\r\nfile_bytes=007\nbatch_files=3\n"
                      "batch_bytes=4294967297\ntransfers=1\n"));
    const char *raw = getenv("LINER_LIMIT_FILE");
    assert(ln_file_byte_limit() == 7 && raw && !strcmp(raw, "007"));
    assert(ln_batch_file_limit() == 3);
    assert(ln_batch_byte_limit() == UINT64_C(4294967297));
    assert(ln_limit("TRANSFERS", ZMODEM_MAX) == 1);
}

static void check_invalid_files(const char *path) {
    static const char *const invalid[] = {
        "connections",    "connections=",   "connections=0",  "connections=-1",
        "connections=+1", "connections= 1", "connections=1 ", "connections=1=2",
        "Connections=2",  "unknown=1",      "connections=1x", "connections=18446744073709551616",
    };
    assert(load(path, "connections=5\ntransfers=1\n"));
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); i++) {
        assert(!load(path, invalid[i]));
        assert(ln_limit("CONNECTIONS", CONNECTION_MAX) == 5);
    }
    char long_line[320];
    memset(long_line, '0', sizeof(long_line));
    memcpy(long_line, "connections=", strlen("connections="));
    long_line[sizeof(long_line) - 2] = '1';
    long_line[sizeof(long_line) - 1] = 0;
    assert(!load(path, long_line));
    /* A bad later entry aborts startup. Earlier assignments are not rolled back. */
    assert(!load(path, "connections=7\nconnections=8\ntransfers=2\n"));
    assert(ln_limit("CONNECTIONS", CONNECTION_MAX) == 7);
    assert(ln_limit("TRANSFERS", ZMODEM_MAX) == 1);
}

static void check_environment(void) {
    const char *key = "LINER_LIMIT_CONNECTIONS";
    /* The environment historically accepts strtoull syntax, the file does not. */
    static const char *const values[] = {"", "0", "3x", "999999", "  +2"};
    for (size_t i = 0; i < sizeof(values) / sizeof(*values); i++) {
#ifdef _WIN32
        assert(!_putenv_s(key, values[i]));
#else
        assert(!setenv(key, values[i], 1));
#endif
        int valid = !strcmp(values[i], "  +2");
        assert(ln_limit_default("CONNECTIONS", CONNECTION_MAX, CONNECTION_DEFAULT) ==
               (valid ? 2 : CONNECTION_DEFAULT));
        assert(ln_limit("CONNECTIONS", CONNECTION_MAX) == (valid ? 2 : CONNECTION_MAX));
    }
}

int main(int argc, char **argv) {
    assert(argc == 2);
    const char *path = argv[1];
    assert(!ln_limits_load(path));
    assert(load(path, ""));
    check_ceilings(path);
    check_transfer_limits(path);
    check_invalid_files(path);
    check_environment();
    puts("PASS: quota ceilings, file syntax, partial startup failure and environment defaults");
    return 0;
}
