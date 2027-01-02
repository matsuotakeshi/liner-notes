/** @file
 * @brief Ordered IDs in a mail attachment list.
 */
#ifndef MAIL_ATTACHMENTS_H
#define MAIL_ATTACHMENTS_H
#include <stdint.h>
#define MAIL_ATTACH_MAX 16 /**< Maximum number of private files per message. */

/** @brief Inline file numbers. Callers must validate count before lookups. */
typedef struct {
    uint32_t count;                /**< Number of populated entries, at most MAIL_ATTACH_MAX. */
    uint32_t ids[MAIL_ATTACH_MAX]; /**< First count file numbers in message order. */
} MailAttachments;

/** @brief Test membership without granting access to the file.
 * @param[in] a Borrowed list with validated count.
 * @param[in] id Private file number.
 * @return Nonzero if id is nonzero and present in the list.
 */
static inline int mail_has(const MailAttachments *a, uint32_t id) {
    if (!id) {
        return 0;
    }
    for (uint32_t i = 0; i < a->count; i++) {
        if (a->ids[i] == id) {
            return 1;
        }
    }
    return 0;
}
#endif
