#ifndef LINER_VAULT_CHECKSUM_H
#define LINER_VAULT_CHECKSUM_H

/** @file
 * @brief Check LNVLT001 record integrity without opening a vault or linking its repository.
 * Only the codecs include this header. The public record types do not depend on OpenSSL.
 */
#include "vault_frame.h"
#include <openssl/evp.h>
#include <string.h>

/** Read the payload and write its digest to a separate buffer or the checksum slot.
 * Return zero on failure. The caller must then discard the output.
 */
static inline int vault_frame_checksum(const unsigned char *row,
                                       unsigned char out[VAULT_CHECKSUM_BYTES]) {
    unsigned length = 0;
    return EVP_Digest(row, VAULT_PAYLOAD_BYTES, out, &length, EVP_sha256(), NULL) == 1 &&
           length == VAULT_CHECKSUM_BYTES;
}

/** Verify one complete borrowed record without modifying it. */
static inline int vault_frame_checksum_valid(const unsigned char row[VAULT_RECORD_BYTES]) {
    unsigned char sum[VAULT_CHECKSUM_BYTES];
    return vault_frame_checksum(row, sum) &&
           !memcmp(sum, row + VAULT_PAYLOAD_BYTES, VAULT_CHECKSUM_BYTES);
}

#endif
