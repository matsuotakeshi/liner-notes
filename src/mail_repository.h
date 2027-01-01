#ifndef MAIL_REPOSITORY_H
#define MAIL_REPOSITORY_H
#include <stdint.h>

/**
 * @file
 * @brief Board worker services used by the mail Core.
 * The UI does not supply these services. The worker still uses mailbox and
 * mail_files for message and attachment storage.
 */

/**
 * @brief Read the board worker's mail feature switch.
 * @return Nonzero if mail is enabled. The Core checks identity, access and
 * mailbox health separately.
 */
int mail_repository_enabled(void);

/**
 * @brief Save a delivered message in the authorized member's common buffer.
 * @param[in] user Member ID checked by the mail Core before the mailbox lookup.
 * @param[in] body Borrowed, NUL-terminated text. Consume it synchronously without
 * retaining the pointer or invalidating the mailbox cache.
 * @return One if the profile store accepted the write, zero otherwise.
 */
int mail_repository_buffer_save(uint32_t user, const char *body);
#endif
