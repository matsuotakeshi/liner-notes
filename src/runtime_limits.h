#ifndef LN_RUNTIME_LIMITS_H
#define LN_RUNTIME_LIMITS_H

/** @file
 * @brief Read runtime quotas after startup has finalized the environment.
 * Lower quotas restrict new work without invalidating previously saved data.
 */
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "app_limits.h"
#include "content_limits.h"

/** @brief Read a quota with a default that may differ from the hard ceiling.
 * @param[in] name Borrowed short suffix of a known LINER_LIMIT_ variable.
 * @param[in] maximum Inclusive ceiling for this quota.
 * @param[in] fallback Value to use when no usable override exists.
 * @return Nonzero base-ten strtoull result at or below the ceiling when the
 *         whole value was consumed, otherwise fallback. The environment parser
 *         retains its historical treatment of leading whitespace and signs.
 */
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

/** @brief Read a quota whose default is its hard ceiling.
 * @param[in] name Borrowed suffix as for ln_limit_default.
 * @param[in] maximum Inclusive ceiling and fallback.
 * @return Effective quota, or maximum for a missing or invalid override.
 */
static inline uint64_t ln_limit(const char *name, uint64_t maximum) {
    return ln_limit_default(name, maximum, maximum);
}

/** @brief Read the FILE quota shared by file selection and publication.
 * @return Maximum bytes in one file, capped at VAULT_MAX_BYTES.
 */
static inline uint64_t ln_file_byte_limit(void) {
    return ln_limit("FILE", VAULT_MAX_BYTES);
}

/** @brief Read the BATCH_FILES quota.
 * @return Maximum files per batch, capped at BATCH_CAPACITY.
 */
static inline uint64_t ln_batch_file_limit(void) {
    return ln_limit("BATCH_FILES", BATCH_CAPACITY);
}

/** @brief Read the BATCH_BYTES quota.
 * @return Maximum combined bytes per batch, capped at VAULT_BATCH_BYTES.
 *         Keep this value at 64 bits even on 32-bit hosts.
 */
static inline uint64_t ln_batch_byte_limit(void) {
    return ln_limit("BATCH_BYTES", VAULT_BATCH_BYTES);
}
#endif
