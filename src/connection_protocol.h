#ifndef LINER_CONNECTION_PROTOCOL_H
#define LINER_CONNECTION_PROTOCOL_H
#include "connection_core.h"
/* Existing administrative RAW response; all-or-empty on insufficient space. */
int connection_protocol_list(const ConnectionSummary *, size_t, char *, size_t);

/* Completed runtime effects, never commands or authorization decisions. */
typedef enum {
    CONNECTION_ANNOUNCED,
    CONNECTION_DISCONNECTED,
    CONNECTION_MISSING,
    CONNECTION_CANCELLED,
    CONNECTION_SCHEDULED
} ConnectionReply;
/* Emit one complete RAW line or an empty string if the buffer is too small. */
int connection_protocol_reply(ConnectionReply, uint32_t number, char *out, size_t size);
#endif
