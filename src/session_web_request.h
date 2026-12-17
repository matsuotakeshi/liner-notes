/**
 * @file session_web_request.h
 * @brief Decode the operation fields of an ordinary CONNECTOR VIEW request.
 */
#ifndef LINER_SESSION_WEB_REQUEST_H
#define LINER_SESSION_WEB_REQUEST_H

#include "operation.h"

/**
 * @brief Map one validated envelope to a worker request without submitting it.
 * @param[out] q Caller-owned, zero-initialized request. Discard it on failure.
 * @param[in] kind Borrowed, non-NULL view name. CHECK and batch lists are session operations.
 * @param[in] id Object or board ID, already bounded by CONTENT_ID_MAX.
 * @param[in] cursor Start position, already bounded by CONTENT_ID_MAX.
 * @param[in] arg Borrowed NUL-terminated argument, empty if omitted.
 * @return 1 for a recognized form, 0 for an unknown name or invalid arguments.
 * @note Never retains inputs or supplies credentials. Session and Core still validate access.
 */
int session_web_request(OperationRequest *q, const char *kind, uint32_t id, uint32_t cursor,
                        const char *arg);

#endif
