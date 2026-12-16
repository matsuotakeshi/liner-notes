#ifndef DOWNLOAD_REPOSITORY_H
#define DOWNLOAD_REPOSITORY_H
#include "vault.h"
#include <string.h>
/* Internal persistence seam, not an authorization API. Serialized worker only. */
typedef struct {
    char token[33], subject[80], protocol[12];
    uint32_t file, size;
    uint64_t at;
} DownloadReceipt;
static inline int download_token_valid(const char *p) {
    if (!p || strlen(p) != 32)
        return 0;
    for (; *p; p++)
        if (!(*p >= '0' && *p <= '9') && !(*p >= 'a' && *p <= 'f'))
            return 0;
    return 1;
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
