#ifndef LINER_TRANSFER_PAYLOAD_H
#define LINER_TRANSFER_PAYLOAD_H

#include <openssl/evp.h>
#include <stdio.h>

/** @file
 * @brief Bounded line-v1 data replies shared by file and download commands.
 */

/** @brief Append Base64 and CRLF, using a dash for an empty block.
 * @param[in,out] out Caller-owned buffer containing the formatted header.
 * @param[in] capacity Total output bytes including the terminator. Short buffers
 *                     retain the snprintf prefix even within a Base64 quartet.
 * @param[in] header Return value of the header snprintf. A negative result or
 *                   a header that did not fit leaves the buffer untouched.
 * @param[in] bytes Borrowed source block separate from out. Unused when empty.
 * @param[in] count Valid source bytes, at most VAULT_BLOCK.
 */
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
