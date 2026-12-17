/**
 * @file session_web_response.h
 * @brief Synchronous CONNECTOR VIEW responses for the Web session adapter.
 *
 * All pointers are borrowed for this call only. Use the validated request nonce
 * and authorized result of the current session. Each call queues a complete
 * response or aborts the session on allocation, formatting or write failure.
 */
#ifndef LINER_SESSION_WEB_RESPONSE_H
#define LINER_SESSION_WEB_RESPONSE_H

#include "session.h"

/** @brief Render approved content, a page or plain text, with optional traversal state.
 * @param[in,out] session Active session owning the output queue.
 * @param[in] nonce Pending request identifier, already validated by the connector.
 * @param[in] text Fallback text when no content or page is rendered.
 * @param[in] view Result with valid borrowed fields until the call returns.
 * @param[in] check Optional snapshot of the CHECK cursor, or NULL.
 */
void session_web_view_reply(Session *session, const char *nonce, const char *text,
                            SessionResultView view, const CheckTraversal *check);

/** @brief Report the session's current batch selection without changing its order. */
void session_web_batch_report(Session *session, const char *nonce);

/** @brief Report authorized preferences or presence for the completed chat request. */
void session_web_chat_report(Session *session, const char *nonce, const OperationResult *result,
                             int preferences);

/** @brief Report the loaded draft and its attachments without retaining their contents. */
void session_web_draft_report(Session *session, const char *nonce, const OperationResult *result);

#endif
