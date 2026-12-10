#ifndef LINER_CATALOG_TYPES_H
#define LINER_CATALOG_TYPES_H

#include <stdint.h>

/* Owned settings returned through the authorized catalog operation. */
typedef struct {
    uint32_t id,parent;
    char read_acl[256],write_acl[256],title[81],description[321];
} CatalogConfig;

#endif
