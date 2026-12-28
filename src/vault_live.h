#ifndef LINER_VAULT_LIVE_H
#define LINER_VAULT_LIVE_H

/** @file
 * @brief Timestamps and borrowed actor names for live vault operations.
 *
 * Capture the clock only at the original record creation point. Replaying
 * records and projecting snapshots must preserve their own time and actor.
 */
#include "vault_index.h"
#include <time.h>

static inline uint64_t vault_live_time(void) {
    time_t now = time(NULL);
    return now > 0 ? (uint64_t)now : 0;
}

static inline VaultEventOrigin vault_live_origin(const Principal *p) {
    return (VaultEventOrigin){.actor = p->subject, .at = vault_live_time()};
}

#endif
