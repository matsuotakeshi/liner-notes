#ifndef DOWNLOAD_H
#define DOWNLOAD_H
#include "vault.h"
/* Public-vault receipts. No account database or private-mail access. */
uint64_t downloads_count(uint32_t);
int downloads_open(const char *directory);
void downloads_close(void);
int downloads_prune(Vault *);
void downloads_guard(int (*guard)(void *), void *context);
int downloads_command(Vault *, const Principal *, const char *, const char *, char *, size_t);
void downloads_report(Vault *, const Principal *, int history, uint32_t file, uint32_t cursor,
                      char *, size_t);
/* Only a complete RAW page publishes a continuation cursor. If the page does
 * not fit, return zero, clear next and leave an empty string when size permits.
 * Core errors retain their existing diagnostic replies. */
int downloads_report_page(Vault *, const Principal *, int history, uint32_t file, uint32_t cursor,
                          char *, size_t, uint32_t *next);
int downloads_command_result(Vault *, const Principal *, const char *, const char *, char *, size_t,
                             int *failed, uint32_t *downloaded_file);
#endif
