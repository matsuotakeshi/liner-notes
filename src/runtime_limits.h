#ifndef LN_RUNTIME_LIMITS_H
#define LN_RUNTIME_LIMITS_H
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "app_limits.h"
#include "content_limits.h"
/* Immutable after startup. Lower quotas never invalidate previously saved data. */
static inline uint64_t ln_limit_default(const char *name, uint64_t maximum, uint64_t fallback) {
    char key[80];
    snprintf(key, sizeof(key), "LINER_LIMIT_%s", name);
    const char *v = getenv(key);
    if (!v || !*v) {
        return fallback;
    }
    char *end;
    unsigned long long n = strtoull(v, &end, 10);
    return !*end && n && n <= maximum ? (uint64_t)n : fallback;
}
static inline uint64_t ln_limit(const char *name, uint64_t maximum) {
    return ln_limit_default(name, maximum, maximum);
}
/* Use the same hard ceilings for configuration, selection and publication. */
static inline uint64_t ln_file_byte_limit(void) {
    return ln_limit("FILE", VAULT_MAX_BYTES);
}
static inline uint64_t ln_batch_file_limit(void) {
    return ln_limit("BATCH_FILES", BATCH_CAPACITY);
}
static inline uint64_t ln_batch_byte_limit(void) {
    return ln_limit("BATCH_BYTES", VAULT_BATCH_BYTES);
}
#endif
