#ifndef LINER_DOWNLOAD_PROTOCOL_H
#define LINER_DOWNLOAD_PROTOCOL_H

#include <string.h>

/** @file Download history and worker labels. Index zero is LINE, unlike session settings. */
typedef enum {
    DOWNLOAD_LINE,
    DOWNLOAD_ZMODEM,
    DOWNLOAD_XMODEM,
    DOWNLOAD_YMODEM,
    DOWNLOAD_YMODEM_G,
    DOWNLOAD_MLINK,
    DOWNLOAD_TEXT,
    DOWNLOAD_XMODEM_SUM,
    DOWNLOAD_XMODEM_1K,
    DOWNLOAD_PROTOCOL_COUNT
} DownloadProtocol;

/** @return Borrowed receipt label, or NULL for an invalid worker value. */
static inline const char *download_protocol_name(unsigned protocol) {
    static const char *const names[DOWNLOAD_PROTOCOL_COUNT] = {
        [DOWNLOAD_LINE] = "LINE",
        [DOWNLOAD_ZMODEM] = "ZMODEM",
        [DOWNLOAD_XMODEM] = "XMODEM",
        [DOWNLOAD_YMODEM] = "YMODEM",
        [DOWNLOAD_YMODEM_G] = "YMODEM-G",
        [DOWNLOAD_MLINK] = "MLINK",
        [DOWNLOAD_TEXT] = "TEXT",
        [DOWNLOAD_XMODEM_SUM] = "XMODEM-SUM",
        [DOWNLOAD_XMODEM_1K] = "XMODEM-1K",
    };
    return protocol < DOWNLOAD_PROTOCOL_COUNT ? names[protocol] : NULL;
}

/** @return Exact worker protocol or DOWNLOAD_PROTOCOL_COUNT. UNKNOWN is history-only. */
static inline DownloadProtocol download_protocol_parse(const char *name) {
    for (unsigned i = 0; i < DOWNLOAD_PROTOCOL_COUNT; i++) {
        if (!strcmp(name, download_protocol_name(i))) {
            return (DownloadProtocol)i;
        }
    }
    return DOWNLOAD_PROTOCOL_COUNT;
}

#endif
