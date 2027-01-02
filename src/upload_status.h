/** @file
 * @brief Public upload state labels for display and wire responses.
 */
#ifndef LINER_UPLOAD_STATUS_H
#define LINER_UPLOAD_STATUS_H

#include "vault_types.h"

/** @brief Select the stable line-v1, Web and vaultctl upload label.
 * @param[in] state Stored upload state, unchanged by this lookup.
 * @return Static string ACTIVE or COMMITTED for the corresponding states,
 *         otherwise CANCELLED, including for unknown values.
 */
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
