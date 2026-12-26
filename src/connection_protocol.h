#ifndef LINER_CONNECTION_PROTOCOL_H
#define LINER_CONNECTION_PROTOCOL_H
#include "connection_core.h"

/** Borrow out until finish. A failed write clears the entire buffer and
 * subsequent rows are ignored. Only publish the text if finish succeeds. */
typedef struct {
    char *out;
    size_t capacity;
    size_t used;
} ConnectionReport;

ConnectionReport connection_protocol_begin(char *out, size_t size);
/** Borrow one snapshot only for this call. */
void connection_protocol_append(ConnectionReport *report, const ConnectionSummary *row);
int connection_protocol_finish(ConnectionReport *report);
/** Same RAW response for an existing page. rows may be NULL for an empty list. */
int connection_protocol_list(const ConnectionSummary *rows, size_t count, char *out, size_t size);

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
