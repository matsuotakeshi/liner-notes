#ifndef LINER_VAULT_TYPES_H
#define LINER_VAULT_TYPES_H
#include "app_limits.h"
#include "principal.h"
#include <stddef.h>
#include <stdint.h>
#define VAULT_ID_MAX 0x7ffffffeu
#define VAULT_MAX_FILES 2000
#define VAULT_TOTAL_BYTES (16ULL * 1024 * 1024 * 1024)
#define VAULT_CHUNK 768
#define VAULT_BLOCK 65536
#define VAULT_MAX_EVENTS 10000
/* One storage page of files, categories or boards. Audit pages have a separate limit. */
enum { VAULT_PAGE_ENTRIES = 8, VAULT_AUDIT_PAGE_ENTRIES = 4 };
/* Child queries finish the last storage page even after collecting seven rows.
 * The legacy navigation slot count is independent of this result capacity. */
enum { VAULT_CHILD_PAGE_ENTRIES = 2 * VAULT_PAGE_ENTRIES - 1 };
enum { VAULT_BOARD_DISPLAY_BYTES = 80, VAULT_GUIDE_BYTES = 8192 };
#define VAULT_PROTOCOL_BYTES 11
#define VAULT_UPLOADS 24
#define VAULT_UPLOADS_PER_SUBJECT 2
typedef enum {
    VAULT_OK,
    VAULT_DENIED,
    VAULT_NOT_FOUND,
    VAULT_INVALID,
    VAULT_BUSY,
    VAULT_STORAGE,
    VAULT_LIMIT
} VaultResult;
typedef struct {
    uint32_t id, size;
    uint64_t created;
    int ascii;
    unsigned char sha256[32];
    char name[128], description[256], publisher[80], category[VAULT_CATEGORY_BYTES + 1];
} VaultEntry;
/** Maximum text bytes in a vault event, excluding its NUL terminator. */
enum { VAULT_EVENT_TEXT_BYTES = 240 };
typedef struct {
    uint32_t sequence, file;
    uint64_t at;
    char action;
    char actor[80];
    char before[VAULT_EVENT_TEXT_BYTES + 1];
    char after[VAULT_EVENT_TEXT_BYTES + 1];
} VaultEvent;
typedef struct {
    char name[VAULT_CATEGORY_BYTES + 1];
    uint32_t count;
} VaultCategory;
typedef struct {
    char name[VAULT_CATEGORY_BYTES + 1], read[65], upload[65],
        display[VAULT_BOARD_DISPLAY_BYTES + 1], info[VAULT_GUIDE_BYTES + 1], sigop[80];
    int can_upload, can_manage, menu, locked;
    unsigned order, keep;
} VaultBoard;
enum { VAULT_UPLOAD_ACTIVE = 1, VAULT_UPLOAD_COMMITTED = 2, VAULT_UPLOAD_CANCELLED = 3 };
typedef struct {
    uint32_t id, size, received;
    int state;
    unsigned char sha256[32];
} VaultUpload;
typedef struct Vault Vault;
typedef enum { VAULT_SEARCH_ALL, VAULT_SEARCH_NAME, VAULT_SEARCH_DESCRIPTION } VaultSearchField;
void vault_hex(const unsigned char hash[32], char text[65]);
#endif
