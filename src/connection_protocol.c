#include "connection_protocol.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

int connection_protocol_list(const ConnectionSummary *rows, size_t count, char *out, size_t size) {
    static const char *modes[] = {"BBS", "EDITOR", "CHAT", "AUTH", "BINARY", "ZMODEM", "DOOR"};
    if (!out || !size)
        return 0;
    out[0] = 0;
    int n = snprintf(out, size, "CONNECTIONS\r\n");
    size_t used = 0;
    if (n < 0 || (size_t)n >= size)
        goto full;
    used = (size_t)n;
    for (size_t i = 0; i < count; i++) {
        const ConnectionSummary *r = &rows[i];
        if ((unsigned)r->mode >= sizeof(modes) / sizeof(*modes))
            goto full;
        n = snprintf(out + used, size - used,
                     "CONNECTION %lu %s %s %s %s %llu %llu %llu %llu %zu %u %u\r\n", r->id,
                     r->login, modes[r->mode],
                     r->telnet == 2 ? "SSH"
                     : r->telnet    ? "TELNET"
                                    : "RAW",
                     *r->peer ? r->peer : "unknown", (unsigned long long)r->elapsed,
                     (unsigned long long)r->idle, (unsigned long long)r->rx,
                     (unsigned long long)r->tx, r->queued, r->columns, r->rows);
        if (n < 0 || (size_t)n >= size - used)
            goto full;
        used += (size_t)n;
    }
    n = snprintf(out + used, size - used, "END CONNECTIONS\r\n");
    if (n < 0 || (size_t)n >= size - used)
        goto full;
    return 1;
full:
    memset(out, 0, size);
    return 0;
}

int connection_protocol_reply(ConnectionReply reply, uint32_t number, char *out, size_t size) {
    if (!out || !size) {
        return 0;
    }
    int n;
    switch (reply) {
    case CONNECTION_ANNOUNCED:
        n = snprintf(out, size, "ANNOUNCE SENT\r\n");
        break;
    case CONNECTION_DISCONNECTED:
        n = snprintf(out, size, "DISCONNECTED %" PRIu32 "\r\n", number);
        break;
    case CONNECTION_MISSING:
        n = snprintf(out, size, "ERR no connection\r\n");
        break;
    case CONNECTION_CANCELLED:
        n = snprintf(out, size, "SHUTDOWN CANCELLED\r\n");
        break;
    case CONNECTION_SCHEDULED:
        n = snprintf(out, size, "SHUTDOWN SCHEDULED %" PRIu32 "\r\n", number);
        break;
    default:
        n = -1;
        break;
    }
    if (n < 0 || (size_t)n >= size) {
        memset(out, 0, size);
        return 0;
    }
    return 1;
}
