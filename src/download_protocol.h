#ifndef LINER_DOWNLOAD_PROTOCOL_H
#define LINER_DOWNLOAD_PROTOCOL_H

#include "transfer_protocol.h"
#include <string.h>

/** @file
 * Download history and worker labels.
 */

/** Index zero is LINE. Session protocol indexes are shifted up by one. */
typedef enum {
    DOWNLOAD_LINE = 0,
    DOWNLOAD_ZMODEM = PROTOCOL_ZMODEM + 1,
    DOWNLOAD_XMODEM = PROTOCOL_XMODEM + 1,
    DOWNLOAD_YMODEM = PROTOCOL_YMODEM + 1,
    DOWNLOAD_YMODEM_G = PROTOCOL_YMODEM_G + 1,
    DOWNLOAD_MLINK = PROTOCOL_MLINK + 1,
    DOWNLOAD_TEXT = PROTOCOL_TEXT + 1,
    DOWNLOAD_XMODEM_SUM = PROTOCOL_XMODEM_SUM + 1,
    DOWNLOAD_XMODEM_1K = PROTOCOL_XMODEM_1K + 1,
    DOWNLOAD_PROTOCOL_COUNT = TRANSFER_PROTOCOL_COUNT + 1
} DownloadProtocol;

/**
 * @brief Look up the protocol name written to a download receipt.
 * @param[in] protocol Worker value including DOWNLOAD_LINE.
 * @return Borrowed receipt label, or NULL for an invalid worker value.
 */
static inline const char *download_protocol_name(unsigned protocol) {
    if (protocol == DOWNLOAD_LINE) {
        return "LINE";
    }
    const TransferProtocolLabels *labels = transfer_protocol_labels(protocol - 1);
    return labels ? labels->upper : NULL;
}

/**
 * @brief Parse a case-sensitive worker label. UNKNOWN is history-only.
 * @param[in] name Non-null, NUL-terminated protocol label.
 * @return Exact worker protocol or DOWNLOAD_PROTOCOL_COUNT on mismatch.
 */
static inline DownloadProtocol download_protocol_parse(const char *name) {
    for (unsigned i = 0; i < DOWNLOAD_PROTOCOL_COUNT; i++) {
        if (!strcmp(name, download_protocol_name(i))) {
            return (DownloadProtocol)i;
        }
    }
    return DOWNLOAD_PROTOCOL_COUNT;
}

#endif
