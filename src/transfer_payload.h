#ifndef LINER_TRANSFER_PAYLOAD_H
#define LINER_TRANSFER_PAYLOAD_H

#include <openssl/evp.h>
#include <stdio.h>

/** Finish a line-v1 data frame after snprintf wrote its header. The caller
 * supplies at most VAULT_BLOCK bytes, separate from the destination. Preserve
 * the legacy snprintf prefix even when capacity ends within a Base64 quartet. */
static inline void transfer_payload_end(char *out, size_t capacity, int header,
                                        const unsigned char *bytes, size_t count) {
    if (header < 0 || (size_t)header >= capacity) {
        return;
    }
    char *body = out + header;
    size_t space = capacity - (size_t)header;
    if (!count) {
        snprintf(body, space, "-\r\n");
        return;
    }

    /* Every three input bytes yield four characters. Reserve the final NUL
     * that EVP_EncodeBlock writes and encode complete groups in place. */
    size_t limit = (space - 1) / 4 * 3;
    size_t take = count < limit ? count : limit;
    int written = EVP_EncodeBlock((unsigned char *)body, bytes, (int)take);
    if (take == count) {
        snprintf(body + written, space - (size_t)written, "\r\n");
        return;
    }
    /* Fewer than four characters fit. Only the next group can contribute. */
    unsigned char tail[5];
    size_t left = count - take;
    EVP_EncodeBlock(tail, bytes + take, left < 3 ? (int)left : 3);
    snprintf(body + written, space - (size_t)written, "%s", (char *)tail);
}

#endif
