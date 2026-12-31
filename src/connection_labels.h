/** @file
 * @brief Stable names for authorized connection snapshots in RAW, Web and terminal reports.
 */
#ifndef LINER_CONNECTION_LABELS_H
#define LINER_CONNECTION_LABELS_H

#include "connection_core.h"

/**
 * @brief Look up the activity name without choosing an output-specific fallback.
 * @param[in] row Optional administrative snapshot.
 * @return Static label or NULL for an absent row or unknown mode.
 */
static inline const char *connection_mode_label(const ConnectionSummary *row) {
    static const char *const labels[] = {
        [CONNECTION_BBS] = "BBS",   [CONNECTION_EDITOR] = "EDITOR", [CONNECTION_CHAT] = "CHAT",
        [CONNECTION_AUTH] = "AUTH", [CONNECTION_BINARY] = "BINARY", [CONNECTION_ZMODEM] = "ZMODEM",
        [CONNECTION_DOOR] = "DOOR",
    };
    return row && (unsigned)row->mode < sizeof(labels) / sizeof(*labels) ? labels[row->mode] : NULL;
}

/**
 * @brief Identify the transport using the legacy telnet field.
 * @param[in] row Optional administrative snapshot.
 * @return Static SSH, TELNET or RAW label, or NULL without a row.
 */
static inline const char *connection_transport_label(const ConnectionSummary *row) {
    if (!row) {
        return NULL;
    }
    return row->telnet == 2 ? "SSH" : (row->telnet ? "TELNET" : "RAW");
}

/**
 * @brief Select the peer description without copying it.
 * @param[in] row Optional administrative snapshot.
 * @return Pointer into the row for a nonempty peer, a static fallback for an
 *     empty peer, or NULL without a row.
 */
static inline const char *connection_peer_label(const ConnectionSummary *row) {
    return row ? (*row->peer ? row->peer : "unknown") : NULL;
}

#endif
