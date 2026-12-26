#ifndef DOWNLOAD_REPOSITORY_H
#define DOWNLOAD_REPOSITORY_H
#include "vault.h"
#include "hex_lower.h"
#include <string.h>
/* Internal persistence seam, not an authorization API. Serialized worker only. */
typedef struct {
    char token[33], subject[80], protocol[12];
    uint32_t file, size;
    uint64_t at;
} DownloadReceipt;
static inline int download_token_valid(const char *p) {
    return hex_lower_valid_field(p, 32);
}
int download_repository_open(const char *);
void download_repository_close(void);
int download_repository_ready(void);
size_t download_repository_count(void);
int download_repository_get(size_t, DownloadReceipt *);
/* The serialized worker marks its ticket recorded as soon as append succeeds.
 * Retention is a separate operation and cannot roll back the receipt. */
int download_repository_append(const DownloadReceipt *);
#endif
