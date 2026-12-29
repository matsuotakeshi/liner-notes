#ifndef APP_LIMITS_H
#define APP_LIMITS_H
#define MEMBER_MAX 999999
#define CATALOG_MAX 1024
#define CONNECTION_DEFAULT 128
#define CONNECTION_MAX 320
#define AREA_DOOR_SLOTS_MAX 256
#define INPUT_LINE_MAX 4096
#define ZMODEM_MAX 24
#define VAULT_MAX_BYTES (1024u * 1024u * 1024u)
#define VAULT_BATCH_BYTES (16ULL * 1024 * 1024 * 1024)
#define VAULT_CATEGORY_BYTES 48
/* Decoded vault file metadata, excluding the terminator. */
enum { VAULT_NAME_BYTES = 100, VAULT_DESCRIPTION_BYTES = 240 };
/* Legacy navigation accepts a sixteenth slot even though a query returns at most 15. */
enum { VAULT_CHILD_SLOTS = 16 };
enum { BATCH_CAPACITY = 16 };
/** Service request limits shared by terminal commands and Web forms. */
enum {
    BOARD_SETTING_BYTES = 1023,     /**< BOARDSET payload, excluding the terminator. */
    FILE_BOARD_SETTING_BYTES = 255, /**< FILEBOARDSET payload, excluding the terminator. */
    SHUTDOWN_MAX_SECONDS = 86400    /**< Longest scheduled shutdown notice. */
};
/** GATHER limits for both draft input and stored messages. */
enum {
    GATHER_MAX_LINES = 10,                    /**< The last line triggers submission. */
    GATHER_LINE_CHARS = 70,                   /**< Unicode code points, excluding CRLF. */
    GATHER_LINE_BYTES = 4 * GATHER_LINE_CHARS /**< UTF-8 bytes, excluding CRLF and NUL. */
};
#endif
