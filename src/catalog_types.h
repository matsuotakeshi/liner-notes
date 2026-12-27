#ifndef LINER_CATALOG_TYPES_H
#define LINER_CATALOG_TYPES_H

#include <stdint.h>
#include "app_limits.h"

/* Maximum board information bytes, excluding the terminating NUL. */
#define BOARD_INFO_MAX 8192

/* Byte capacity of an online board specification, including its terminator. */
#define CATALOG_SPEC_CAPACITY 1024

typedef struct {
    uint32_t board, user;
} CatalogRole;
typedef struct {
    unsigned count;
    CatalogRole rows[CATALOG_MAX];
} CatalogRoles;

/* Public policy values only; never expose password salt/hash/revision. */
typedef struct {
    int menu, password_set;
    uint32_t order, max_articles, log_keep;
    uint64_t max_bytes;
} BoardPolicySettings;

/* Owned settings returned through the authorized catalog operation. */
typedef struct {
    uint32_t id, parent;
    char read_acl[256], write_acl[256], title[81], description[321];
} CatalogConfig;

/* Owned, bounded journal rows returned after catalog authorization. */
typedef struct {
    uint32_t sequence, actor, board;
    uint64_t time;
    char specification[CATALOG_SPEC_CAPACITY];
} CatalogChange;
typedef struct {
    unsigned count;
    uint32_t next;
    CatalogChange rows[8];
} CatalogHistory;
typedef struct {
    uint32_t sequence, board, article, user;
    uint64_t time;
    char kind;
} BoardAccessRecord;
typedef struct {
    unsigned count;
    uint32_t board, next;
    BoardAccessRecord rows[8];
} BoardAccessPage;

#endif
