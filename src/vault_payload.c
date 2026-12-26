#define _POSIX_C_SOURCE 200809L
#include "vault_payload.h"
#include "journal_io.h"
#include <openssl/evp.h>
#include <string.h>

typedef enum { STREAM_IMPORT, STREAM_COPY, STREAM_RESTORE, STREAM_UPLOAD } StreamMode;

/** Stream the expected bytes through SHA-256 under the vault lock. Only a copy
 * or restore rechecks the operation guard per block. Import and copy write to
 * a newly opened target. Upload completion relies on its prior file size check.
 * Descriptors are borrowed. The caller checks the result before syncing or
 * publishing anything and closes the descriptors on every exit.
 */
static int payload_digest(const VaultPayloadGuard *guard, StreamMode operation, int source,
                          int target, uint32_t remaining, unsigned char sum[32]) {
    int guarded = operation == STREAM_COPY || operation == STREAM_RESTORE;
    int writing = operation == STREAM_IMPORT || operation == STREAM_COPY;
    EVP_MD_CTX *hash = EVP_MD_CTX_new();
    int ok = hash && EVP_DigestInit_ex(hash, EVP_sha256(), NULL) == 1;
    unsigned char bytes[8192];
    while (ok && remaining) {
        size_t n = remaining > sizeof(bytes) ? sizeof(bytes) : remaining;
        ok = (!guarded || vault_guard_allows(guard)) && journal_read_exact(source, bytes, n) &&
             (!writing || journal_write_exact(target, bytes, n)) &&
             EVP_DigestUpdate(hash, bytes, n) == 1;
        remaining -= (uint32_t)n;
    }
    if (ok && operation != STREAM_UPLOAD) {
        ok = journal_read_bytes(source, bytes, 1) == 0;
    }
    if (ok) {
        unsigned length = 0;
        ok = EVP_DigestFinal_ex(hash, sum, &length) == 1 && length == 32;
    }
    EVP_MD_CTX_free(hash);
    return ok;
}

/** Copy and restore check stored data. Only an upload can reject a mismatch
 * as bad input. An I/O or digest failure is always a storage error. */
static VaultResult check_payload(const VaultPayloadGuard *guard, StreamMode operation, int source,
                                 int target, uint32_t size, const unsigned char expected[32]) {
    unsigned char actual[32];
    if (!payload_digest(guard, operation, source, target, size, actual)) {
        return VAULT_STORAGE;
    }
    if (memcmp(actual, expected, sizeof(actual))) {
        return operation == STREAM_UPLOAD ? VAULT_INVALID : VAULT_STORAGE;
    }
    return VAULT_OK;
}

int vault_payload_import(int source, int target, uint32_t size, unsigned char sum[32]) {
    return payload_digest(NULL, STREAM_IMPORT, source, target, size, sum);
}

int vault_payload_copy(const VaultPayloadGuard *guard, int source, int target,
                       const VaultEntry *entry) {
    return check_payload(guard, STREAM_COPY, source, target, entry->size, entry->sha256) ==
           VAULT_OK;
}

VaultResult vault_payload_restore(const VaultPayloadGuard *guard, int source, uint32_t size,
                                  const unsigned char expected[32]) {
    return check_payload(guard, STREAM_RESTORE, source, -1, size, expected);
}

VaultResult vault_payload_upload(int source, const VaultEntry *upload) {
    return check_payload(NULL, STREAM_UPLOAD, source, -1, upload->size, upload->sha256);
}
