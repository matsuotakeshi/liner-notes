/** @file
 * @brief Shared password format for message boards and vault boards.
 */
#ifndef LINER_BOARD_PASSWORD_H
#define LINER_BOARD_PASSWORD_H

enum {
    BOARD_PASSWORD_MAX_BYTES = 128,
    BOARD_PASSWORD_SALT = 16,
    BOARD_PASSWORD_HASH = 32,
    BOARD_PASSWORD_TEXT = 2 * (BOARD_PASSWORD_SALT + BOARD_PASSWORD_HASH) + 1
};

typedef enum {
    BOARD_PASSWORD_OK,
    BOARD_PASSWORD_INVALID,
    BOARD_PASSWORD_ERROR
} BoardPasswordResult;

/** Encode a new nonempty password as lowercase salt and hash separated by a space.
 * The caller handles removal, persists only on success and clears the output.
 * Invalid length is distinct from failure of the random source or derivation.
 */
BoardPasswordResult board_password_create(const char *password,
                                          char text[BOARD_PASSWORD_TEXT + 1]);

/** Compare against decoded bytes. A mismatch grants nothing. An internal error
 * is reported separately so each store can preserve its existing error mapping.
 */
BoardPasswordResult board_password_check(const char *password,
                                         const unsigned char salt[BOARD_PASSWORD_SALT],
                                         const unsigned char expected[BOARD_PASSWORD_HASH]);
#endif
