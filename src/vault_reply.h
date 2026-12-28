#ifndef LINER_VAULT_REPLY_H
#define LINER_VAULT_REPLY_H

/** @file
 * @brief Legacy replies shared by vault, transfer and private mail adapters.
 */
#include "vault_types.h"
#include <inttypes.h>
#include <stdio.h>

typedef enum {
    VAULT_REPLY_COMMAND,
    VAULT_REPLY_TRANSFER,
    VAULT_REPLY_MAIL_CONTROL,
    VAULT_REPLY_BINARY
} VaultReplyPath;

/** Stable label shared by line-v1, Web and vaultctl status output.
 * Preserve the legacy CANCELLED fallback without changing the stored state. */
static inline const char *vault_upload_label(int state) {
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

/** Acknowledge a successful cancellation. The caller owns the output buffer.
 * Preserve the legacy snprintf prefix for short line-v1 destinations. */
static inline void vault_reply_cancelled(char *out, size_t capacity, uint32_t id) {
    snprintf(out, capacity, "UPLOAD CANCELLED %" PRIu32 "\r\n", id);
}

/** Both connectors acknowledge the backend's cumulative byte count. */
static inline void vault_reply_received(char *out, size_t capacity, uint32_t id,
                                        uint32_t received) {
    snprintf(out, capacity, "RECEIVED %" PRIu32 " %" PRIu32 "\r\n", id, received);
}

/**
 * @brief Format a failed vault operation after the caller has decided what to disclose.
 * @param[in] result Backend failure. Success is handled by the caller.
 * @param[in] path Reply contract for this operation, independent of the backend.
 * @return Borrowed, immutable protocol line including its final CRLF.
 * @note Private mail file lookups conceal every failure as a missing file before this step.
 */
static inline const char *vault_error_line(VaultResult result, VaultReplyPath path) {
    switch (result) {
    case VAULT_DENIED:
        return "ERR vault denied\r\n";
    case VAULT_NOT_FOUND:
        return "ERR no file\r\n";
    case VAULT_INVALID:
        return "ERR vault syntax\r\n";
    case VAULT_BUSY:
        return "ERR vault busy\r\n";
    case VAULT_LIMIT:
        if (path == VAULT_REPLY_MAIL_CONTROL || path == VAULT_REPLY_BINARY) {
            return "ERR vault storage\r\n";
        }
        return "ERR vault limit\r\n";
    case VAULT_STORAGE:
        return "ERR vault storage\r\n";
    default:
        return path == VAULT_REPLY_TRANSFER ? "ERR vault syntax\r\n" : "ERR vault storage\r\n";
    }
}

#endif
