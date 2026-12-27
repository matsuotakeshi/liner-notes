#ifndef LINER_USERLOG_READ_H
#define LINER_USERLOG_READ_H

/** @file
 * @brief Query the runtime connection ledger without opening or updating it.
 */
#include "userlog_types.h"
#include <stddef.h>

/** Return the previous login for the session's verified member, or zero if unavailable. */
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
