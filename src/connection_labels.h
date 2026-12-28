/** @file
 * @brief Stable names for authorized connection snapshots in RAW, Web and terminal reports.
 */
#ifndef LINER_CONNECTION_LABELS_H
#define LINER_CONNECTION_LABELS_H

#include "connection_core.h"

/** An absent or unrecognized mode has no label. Each output format owns its fallback. */
static inline const char *connection_mode_label(const ConnectionSummary *row) {
    static const char *const labels[] = {
        [CONNECTION_BBS] = "BBS",       [CONNECTION_EDITOR] = "EDITOR",
        [CONNECTION_CHAT] = "CHAT",     [CONNECTION_AUTH] = "AUTH",
        [CONNECTION_BINARY] = "BINARY", [CONNECTION_ZMODEM] = "ZMODEM",
        [CONNECTION_DOOR] = "DOOR",
    };
    return row && (unsigned)row->mode < sizeof(labels) / sizeof(*labels) ? labels[row->mode] : NULL;
}

static inline const char *connection_transport_label(const ConnectionSummary *row) {
    if (!row) {
        return NULL;
    }
    return row->telnet == 2 ? "SSH" : (row->telnet ? "TELNET" : "RAW");
}

static inline const char *connection_peer_label(const ConnectionSummary *row) {
    return row ? (*row->peer ? row->peer : "unknown") : NULL;
}

#endif
