#ifndef LINER_SESSION_TRANSFER_KEYS_H
#define LINER_SESSION_TRANSFER_KEYS_H
#include "session_policy_core.h"

typedef enum {
    TRANSFER_KEYS_CLASSIC,
    TRANSFER_KEYS_VS,
    TRANSFER_KEYS_WWIV,
    TRANSFER_KEYS_KTBBS,
    TRANSFER_KEYS_NET_COCK,
    TRANSFER_KEYS_COUNT
} TransferKeySet;

/**
 * @brief Decode an uppercase file shortcut after the adapter checks its syntax.
 * @param keys Key set of the current screen, independent of helper action codes.
 * @param key Single protocol letter, excluding any upload/download suffix.
 * @param selected Receives the session protocol index only on success.
 * @return Nonzero if this screen accepts the letter.
 */
static inline int session_transfer_key(TransferKeySet keys, char key, unsigned *selected) {
    /* Columns follow TransferKeySet. Only the classic X selects 1K. */
    static const struct {
        unsigned protocol;
        char letter[TRANSFER_KEYS_COUNT];
    } bindings[] = {
        {PROTOCOL_ZMODEM, {'Z', 'Z', 'Z', 'Z', 'Z'}}, {PROTOCOL_XMODEM, {'C', 'X', 'X', 'X', 'X'}},
        {PROTOCOL_YMODEM, {'Y', 'Y', 'Y', 'Y', 'Y'}}, {PROTOCOL_YMODEM_G, {'G', 'G', 'G', 0, 0}},
        {PROTOCOL_MLINK, {'M', 'M', 0, 'M', 0}},      {PROTOCOL_XMODEM_SUM, {'S', 0, 0, 0, 0}},
        {PROTOCOL_XMODEM_1K, {'X', 0, 0, 0, 0}},
    };
    if (!key || (unsigned)keys >= TRANSFER_KEYS_COUNT) {
        return 0;
    }
    for (size_t i = 0; i < sizeof(bindings) / sizeof(*bindings); i++) {
        if (bindings[i].letter[keys] == key) {
            *selected = bindings[i].protocol;
            return 1;
        }
    }
    return 0;
}

#endif
