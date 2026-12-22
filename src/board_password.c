#include "board_password.h"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <string.h>

enum { MIN_PASSWORD_BYTES = 8 };

static int derive(const char *password, size_t length, const unsigned char *salt,
                  unsigned char *hash) {
    enum { ITERATIONS = 600000 };
    return PKCS5_PBKDF2_HMAC(password, (int)length, salt, BOARD_PASSWORD_SALT, ITERATIONS,
                             EVP_sha256(), BOARD_PASSWORD_HASH, hash) == 1;
}

static void encode_hex(char *out, const unsigned char *bytes, size_t count) {
    for (size_t i = 0; i < count; i++) {
        snprintf(out + 2 * i, 3, "%02x", (unsigned)bytes[i]);
    }
}

BoardPasswordResult board_password_create(const char *password,
                                          char text[BOARD_PASSWORD_TEXT + 1]) {
    size_t length = strlen(password);
    if (length < MIN_PASSWORD_BYTES || length > BOARD_PASSWORD_MAX_BYTES) {
        return BOARD_PASSWORD_INVALID;
    }
    unsigned char salt[BOARD_PASSWORD_SALT], hash[BOARD_PASSWORD_HASH];
    if (RAND_bytes(salt, sizeof(salt)) != 1 || !derive(password, length, salt, hash)) {
        OPENSSL_cleanse(hash, sizeof(hash));
        return BOARD_PASSWORD_ERROR;
    }
    encode_hex(text, salt, sizeof(salt));
    text[2 * sizeof(salt)] = ' ';
    encode_hex(text + 2 * sizeof(salt) + 1, hash, sizeof(hash));
    text[BOARD_PASSWORD_TEXT] = '\0';
    OPENSSL_cleanse(hash, sizeof(hash));
    return BOARD_PASSWORD_OK;
}

BoardPasswordResult board_password_check(const char *password,
                                         const unsigned char salt[BOARD_PASSWORD_SALT],
                                         const unsigned char expected[BOARD_PASSWORD_HASH]) {
    size_t length = strlen(password);
    if (length > BOARD_PASSWORD_MAX_BYTES) {
        return BOARD_PASSWORD_INVALID;
    }
    unsigned char hash[BOARD_PASSWORD_HASH];
    BoardPasswordResult result = BOARD_PASSWORD_ERROR;
    if (derive(password, length, salt, hash)) {
        result = CRYPTO_memcmp(hash, expected, sizeof(hash)) ? BOARD_PASSWORD_INVALID
                                                             : BOARD_PASSWORD_OK;
    }
    OPENSSL_cleanse(hash, sizeof(hash));
    return result;
}
