/** @file
 * @brief Configure process quotas once, before starting workers.
 */
#define _POSIX_C_SOURCE 200809L
#include "runtime_limit_config.h"
#include "app_limits.h"
#include "decimal_input.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const struct {
    const char *field;
    const char *environment;
    uint64_t maximum;
} quotas[] = {
    {"members", "LINER_LIMIT_MEMBERS", MEMBER_MAX},
    {"boards", "LINER_LIMIT_BOARDS", CATALOG_MAX},
    {"input_bytes", "LINER_LIMIT_INPUT", INPUT_LINE_MAX},
    {"body_bytes", "LINER_LIMIT_BODY", CONTENT_BODY},
    {"connections", "LINER_LIMIT_CONNECTIONS", CONNECTION_MAX},
    {"transfers", "LINER_LIMIT_TRANSFERS", ZMODEM_MAX},
    {"file_bytes", "LINER_LIMIT_FILE", VAULT_MAX_BYTES},
    {"batch_files", "LINER_LIMIT_BATCH_FILES", BATCH_CAPACITY},
    {"batch_bytes", "LINER_LIMIT_BATCH_BYTES", VAULT_BATCH_BYTES},
};

enum { QUOTA_COUNT = sizeof(quotas) / sizeof(*quotas) };

/* Unlike inherited environment settings, the file requires ASCII digits only.
 * Validate the numeric range but publish the original digits, including zeros. */
static int apply_quota(char *line, unsigned char seen[QUOTA_COUNT]) {
    char *digits = strchr(line, '=');
    if (!digits) {
        return 0;
    }
    *digits++ = 0;
    size_t index = 0;
    while (index < QUOTA_COUNT && strcmp(line, quotas[index].field)) {
        index++;
    }
    if (index == QUOTA_COUNT || seen[index]) {
        return 0;
    }
    uint64_t value;
    const char *end = decimal_prefix64(digits, 1, quotas[index].maximum, &value);
    if (!end || *end) {
        return 0;
    }
#ifdef _WIN32
    int error = _putenv_s(quotas[index].environment, digits);
#else
    int error = setenv(quotas[index].environment, digits, 1);
#endif
    if (error) {
        return 0;
    }
    seen[index] = 1;
    return 1;
}

int ln_limits_load(const char *path) {
    FILE *file = fopen(path, "r");
    if (!file) {
        return 0;
    }
    char line[256];
    unsigned char seen[QUOTA_COUNT] = {0};
    int ok = 1;
    while (ok && fgets(line, sizeof(line), file)) {
        size_t n = strcspn(line, "\r\n");
        if (!line[n] && !feof(file)) {
            ok = 0;
            break;
        }
        line[n] = 0;
        if (*line && *line != '#') {
            ok = apply_quota(line, seen);
        }
    }
    if (ferror(file)) {
        ok = 0;
    }
    if (fclose(file)) {
        ok = 0;
    }
    return ok;
}
