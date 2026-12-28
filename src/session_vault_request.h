#ifndef LINER_SESSION_VAULT_REQUEST_H
#define LINER_SESSION_VAULT_REQUEST_H

/**
 * @file session_vault_request.h
 * @brief Pack scoped arguments for vault workers without touching session state.
 */
#include "operation.h"
#include "session_vault_input.h"
#include "bounded_text.h"
#include "vault_types.h"
#include <stdio.h>
#include <string.h>

/**
 * @brief Prepare an ordinary RTBBS file, options or metadata request without submitting it.
 * @param q Fresh zeroed request owned by the caller. Discard on failure.
 * @param input Borrowed match from the corresponding session_vault_input route.
 * @return One for valid command syntax, zero otherwise. The worker checks permissions.
 */
int session_vault_prepare_request(OperationRequest *q, const RtbbsVaultInput *input);

/** Two decimal uint64_t values, '@', ':' and the terminating NUL. */
enum { SESSION_VAULT_WINDOW_BYTES = 2 * 20 + 3 };

/** Format the worker's news filter only. CHECK can omit the scope while
 * WWIV delegates the directory prefix (including the root marker) to MMM. */
static inline void session_vault_news_window(char window[SESSION_VAULT_WINDOW_BYTES],
                                             uint64_t since, uint64_t until) {
    snprintf(window, SESSION_VAULT_WINDOW_BYTES, "@%llu:%llu", (unsigned long long)since,
             (unsigned long long)until);
}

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

/**
 * @brief Prepare an editor guide without consuming or submitting the draft.
 * @param out Caller-owned request. Web edits pack in place, RTBBS uses a copy.
 * @param source Request with unprefixed guide text and the selected editor target.
 * @param path Board name from the saved editor state, disjoint from out->body.
 * @param path_limit RTBBS uses the category width, Web keeps the saved title width.
 * @return Zero without changing out for invalid bounds or missing path, one on success.
 */
static inline int session_vault_pack_guide(OperationRequest *out, const OperationRequest *source,
                                           const char *path, size_t path_limit) {
    size_t size = bounded_text_length(source->body, VAULT_GUIDE_BYTES + 1);
    if (!path || size > VAULT_GUIDE_BYTES || path_limit > sizeof(out->body) - 2 - size) {
        return 0;
    }
    size_t prefix = bounded_text_length(path, path_limit);
    if (out != source) {
        *out = *source;
    }
    return session_vault_pair(out, path, prefix, source->body, size);
}

#endif
