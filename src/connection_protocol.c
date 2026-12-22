#include "connection_protocol.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static int accept_write(ConnectionReport *report, int length) {
    if (length < 0 || (size_t)length >= report->capacity - report->used) {
        memset(report->out, 0, report->capacity);
        *report = (ConnectionReport){0};
        return 0;
    }
    report->used += (size_t)length;
    return 1;
}

ConnectionReport connection_protocol_begin(char *out, size_t size) {
    if (!out || !size) {
        return (ConnectionReport){0};
    }
    ConnectionReport report = {.out = out, .capacity = size};
    accept_write(&report, snprintf(out, size, "CONNECTIONS\r\n"));
    return report;
}

void connection_protocol_append(ConnectionReport *report, const ConnectionSummary *row) {
    static const char *const modes[] = {"BBS",    "EDITOR", "CHAT", "AUTH",
                                        "BINARY", "ZMODEM", "DOOR"};
    if (!report->out) {
        return;
    }
    if ((unsigned)row->mode >= sizeof(modes) / sizeof(*modes)) {
        accept_write(report, -1);
        return;
    }
    const char *transport = row->telnet ? "TELNET" : "RAW";
    if (row->telnet == 2) {
        transport = "SSH";
    }
    int length = snprintf(report->out + report->used, report->capacity - report->used,
                          "CONNECTION %lu %s %s %s %s %llu %llu %llu %llu %zu %u %u\r\n", row->id,
                          row->login, modes[row->mode], transport,
                          *row->peer ? row->peer : "unknown", (unsigned long long)row->elapsed,
                          (unsigned long long)row->idle, (unsigned long long)row->rx,
                          (unsigned long long)row->tx, row->queued, row->columns, row->rows);
    accept_write(report, length);
}

int connection_protocol_finish(ConnectionReport *report) {
    if (!report->out) {
        return 0;
    }
    int length = snprintf(report->out + report->used, report->capacity - report->used,
                          "END CONNECTIONS\r\n");
    return accept_write(report, length);
}

int connection_protocol_list(const ConnectionSummary *rows, size_t count, char *out, size_t size) {
    ConnectionReport report = connection_protocol_begin(out, size);
    for (size_t i = 0; report.out && i < count; i++) {
        connection_protocol_append(&report, &rows[i]);
    }
    return connection_protocol_finish(&report);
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
