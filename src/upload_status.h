/** @file
 * @brief Public upload state labels for display and wire responses.
 */
#ifndef LINER_UPLOAD_STATUS_H
#define LINER_UPLOAD_STATUS_H

#include "vault_types.h"

/** Stable label shared by line-v1, Web and vaultctl status output.
 * Preserve the legacy CANCELLED fallback without changing the stored state. */
static inline const char *upload_status_label(int state) {
    switch (state) {
    case VAULT_UPLOAD_ACTIVE:
        return "ACTIVE";
    case VAULT_UPLOAD_COMMITTED:
        return "COMMITTED";
    case VAULT_UPLOAD_CANCELLED:
    default:
        return "CANCELLED";
    }
}

#endif
