#ifndef LINER_TRANSFER_PROTOCOL_H
#define LINER_TRANSFER_PROTOCOL_H

#include <stddef.h>

/* Protocol indexes are shared by the session preferences and the transfer worker. */
enum {
    PROTOCOL_ZMODEM = 0,
    PROTOCOL_XMODEM = 1,
    PROTOCOL_YMODEM = 2,
    PROTOCOL_YMODEM_G = 3,
    PROTOCOL_MLINK = 4,
    PROTOCOL_TEXT = 5,
    PROTOCOL_XMODEM_SUM = 6,
    PROTOCOL_XMODEM_1K = 7,
    TRANSFER_PROTOCOL_COUNT
};

/** Wire labels only. Personal file constraints and batch selection belong
 * to the policy core. ZMODEM uses the helper action without a prefix. */
typedef struct {
    const char *upper;
    const char *lower;
    char helper_prefix;
} TransferProtocolLabels;

/** Return immutable labels for a session index, or NULL for an unknown index. */
static inline const TransferProtocolLabels *transfer_protocol_labels(unsigned index) {
    static const TransferProtocolLabels labels[TRANSFER_PROTOCOL_COUNT] = {
        [PROTOCOL_ZMODEM] = {"ZMODEM", "zmodem", 0},
        [PROTOCOL_XMODEM] = {"XMODEM", "xmodem", 'x'},
        [PROTOCOL_YMODEM] = {"YMODEM", "ymodem", 'y'},
        [PROTOCOL_YMODEM_G] = {"YMODEM-G", "ymodem-g", 'g'},
        [PROTOCOL_MLINK] = {"MLINK", "mlink", 'm'},
        [PROTOCOL_TEXT] = {"TEXT", "text", 't'},
        [PROTOCOL_XMODEM_SUM] = {"XMODEM-SUM", "xmodem-sum", 's'},
        [PROTOCOL_XMODEM_1K] = {"XMODEM-1K", "xmodem-1k", 'k'},
    };
    return index < TRANSFER_PROTOCOL_COUNT ? &labels[index] : NULL;
}

#endif
