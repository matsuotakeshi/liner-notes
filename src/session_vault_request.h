#ifndef LINER_SESSION_VAULT_REQUEST_H
#define LINER_SESSION_VAULT_REQUEST_H

/**
 * @file session_vault_request.h
 * @brief Pack scoped arguments for vault workers without touching session state.
 */
#include "operation.h"
#include <string.h>

/**
 * @brief Write path|value and a terminator, including for empty values.
 * @param request Caller-owned request. Only its body changes.
 * @param path Borrowed path, disjoint from the body.
 * @param prefix Path bytes, excluding the separator.
 * @param value Borrowed bytes, possibly the original request body.
 * @param size Value bytes, excluding the terminator.
 * @return Zero without changes if the pair cannot fit, one on success.
 * @note Callers validate each field and choose how to represent the root board.
 */
static inline int session_vault_pair(OperationRequest *request, const char *path, size_t prefix,
                                     const char *value, size_t size) {
    if (prefix > sizeof(request->body) - 2 || size > sizeof(request->body) - 2 - prefix) {
        return 0;
    }
    /* Move an in-place value before overwriting its first bytes. */
    memmove(request->body + prefix + 1, value, size);
    memcpy(request->body, path, prefix);
    request->body[prefix] = '|';
    request->body[prefix + 1 + size] = 0;
    return 1;
}

#endif
