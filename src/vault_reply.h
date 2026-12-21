#ifndef LINER_VAULT_REPLY_H
#define LINER_VAULT_REPLY_H

/** @file
 * @brief Legacy error lines shared by the vault and transfer adapters.
 */
#include "vault_types.h"

typedef enum { VAULT_REPLY_COMMAND, VAULT_REPLY_TRANSFER, VAULT_REPLY_MAIL_CONTROL } VaultReplyPath;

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
        return path == VAULT_REPLY_MAIL_CONTROL ? "ERR vault storage\r\n" : "ERR vault limit\r\n";
    case VAULT_STORAGE:
        return "ERR vault storage\r\n";
    default:
        return path == VAULT_REPLY_TRANSFER ? "ERR vault syntax\r\n" : "ERR vault storage\r\n";
    }
}

#endif
