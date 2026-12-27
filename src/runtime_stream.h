#ifndef LINER_RUNTIME_STREAM_H
#define LINER_RUNTIME_STREAM_H

/** @file
 * @brief Terminal bytes exchanged with a Door or a transfer helper.
 */
#include "runtime_peers.h"

typedef enum { RUNTIME_STREAM_TRANSFER, RUNTIME_STREAM_DOOR } RuntimeStreamTarget;
typedef enum {
    RUNTIME_STREAM_CONTINUE,
    RUNTIME_STREAM_RETURN_TO_BBS,
    RUNTIME_STREAM_DISCONNECT
} RuntimeStreamResult;

/** Discard queued keys and any partial line, preserving output and negotiation. */
void runtime_stream_discard_typeahead(Connection *connection);

/** Enter binary mode only for a live session. Does not check destination readiness. */
int runtime_stream_prepare(Connection *connection);

/** Binary sink for both pumps. Context borrows the Connection for this call. */
int runtime_stream_write(void *context, const unsigned char *bytes, size_t size);

/** Forward input only while permitted and the selected destination has space.
 * @return CONTINUE retains the unconsumed suffix. RETURN_TO_BBS asks the caller
 * to finish the Door. On DISCONNECT teardown owns the entire buffer.
 */
RuntimeStreamResult runtime_stream_forward(Connection *connection, RuntimeStreamTarget target,
                                           uint64_t now, int allow_input);

#endif
