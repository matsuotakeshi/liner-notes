#ifndef LINER_TRANSFER_PROTOCOL_H
#define LINER_TRANSFER_PROTOCOL_H

#include <stddef.h>

/** @file
 * Transfer settings and helper recovery codes.
 */

/** Stable helper receipt codes. Success is reported separately by the pump.
 * Older callers pass an int, including unknown values for generic recovery. */
enum {
    TRANSFER_RECOVERY_NONE = 0,
    TRANSFER_RECOVERY_PARTIAL = 1,
    TRANSFER_RECOVERY_NO_PENDING = 2,
    TRANSFER_RECOVERY_MISMATCH = 3,
    TRANSFER_RECOVERY_RECEIVER = 4,
    TRANSFER_RECOVERY_TIMEOUT = 5
};

/**
 * @brief Identify the failure codes with a specific recovery explanation.
 * @param[in] code Helper result, possibly unknown.
 * @return Nonzero for NO_PENDING through TIMEOUT. Partial progress alone is not a detail.
 */
static inline int transfer_recovery_detail(int code) {
    return code >= TRANSFER_RECOVERY_NO_PENDING && code <= TRANSFER_RECOVERY_TIMEOUT;
}

/** Protocol indexes are shared by the session preferences and the transfer worker. */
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
    const char *upper;  /**< Uppercase worker name. */
    const char *lower;  /**< Lowercase settings name. */
    char helper_prefix; /**< Action prefix or zero for ZMODEM. */
} TransferProtocolLabels;

/**
 * @brief Look up immutable wire labels without checking transfer policy.
 * @param[in] index Session protocol index, starting at zero for ZMODEM.
 * @return Borrowed labels with static lifetime or NULL for an unknown index.
 */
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
