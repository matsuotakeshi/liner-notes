#ifndef USERLOG_H
#define USERLOG_H
#include "userlog_types.h"
#include <stddef.h>
/* Runtime-owned connection ledger; no passwords, IP addresses or member DB. */
int userlog_open(const char *base);
int userlog_open_file(const char *path);
void userlog_close(void);
int userlog_connect(int slot, const char *transport, uint64_t now);
int userlog_update(int slot, uint32_t user, uint64_t now);
int userlog_disconnect(int slot, uint64_t now);
extern unsigned userlog_keep;
extern int userlog_public;
int userlog_maintain(void);
uint64_t userlog_last_login(uint32_t user);
/* Runtime only, after Activity Core authorizes the requested account/scope. */
const char *userlog_snapshot(uint32_t user, uint32_t cursor, int all, int stats, uint64_t now,
                             UserlogReport *);
const char *userlog_session_page(uint32_t user, uint32_t cursor, int all, uint64_t now,
                                 UserlogSessionPage *);
/* Successful paged queries produce complete RAW frames. If the page cannot fit
 * including the trailing NUL, return an empty string when size is nonzero.
 * Statistics and diagnostic messages are single, non-paged responses. */
void userlog_table(uint32_t, uint32_t, int, uint64_t, char *, size_t);
void userlog_report(uint32_t user, uint32_t cursor, int all, int stats, uint64_t now, char *out,
                    size_t size);
#endif
