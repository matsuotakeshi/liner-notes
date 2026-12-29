/**
 * @file session_web_frame.h
 * @brief Wire fields of CONNECTOR VIEW and UPDATE. No session, permissions or queue.
 */
#ifndef LINER_SESSION_WEB_FRAME_H
#define LINER_SESSION_WEB_FRAME_H

#include "operation.h"

typedef struct {
    char nonce[33];
    char kind[16];
    char number[11];
    char start[11];
    const char *argument;
} WebViewFrame;

/** Split a NUL-terminated VIEW without modifying it. The argument borrows
 * the remainder after one space. Keep the decimal spellings for conversion
 * after the session availability check. Discard the frame on failure. */
int session_web_view_frame(WebViewFrame *frame, const char *payload);

typedef enum { WEB_FRAME_BAD_NONCE, WEB_FRAME_INCOMPLETE, WEB_FRAME_READY } WebFrameStatus;

enum { WEB_BOARD, WEB_ID, WEB_ARG, WEB_FLAG, WEB_ITEMS, WEB_NAME, WEB_TITLE, WEB_BODY, WEB_FIELDS };

typedef struct {
    const char *nonce;
    const char *kind;
    const char *encoded[WEB_FIELDS];
    uint32_t board;
    uint32_t id;
    uint32_t arg;
    uint32_t flag;
} WebUpdateFrame;

/** Split a writable NUL-terminated payload in place. All pointers borrow it.
 * A bad nonce cannot be echoed. An incomplete frame supplies only a valid nonce.
 * Check session availability on a ready frame before decoding its values. */
WebFrameStatus session_web_frame_split(WebUpdateFrame *frame, char *payload);

/** Decode a ready frame into its numeric fields and the caller's zeroed request.
 * Preserve the current board and grants. Discard both outputs on failure. */
int session_web_frame_decode(WebUpdateFrame *frame, OperationRequest *q);

/** Decimal UPDATE argument. Only zero requires the exact spelling "0". */
int session_web_frame_number(const char *value, uint32_t *out);

#endif
