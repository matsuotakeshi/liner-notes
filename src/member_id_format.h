#ifndef LINER_MEMBER_ID_FORMAT_H
#define LINER_MEMBER_ID_FORMAT_H

/** @file
 * @brief Private station settings for generating login candidates in the journal worker.
 */
#include "member_login.h"

/** Owned copies of station options. No pointers into the option parser are retained. */
typedef struct {
    char first[33];                        /**< Optional first login, empty for normal numbering. */
    char prefix[MEMBER_ID_PREFIX_MAX + 1]; /**< Validated prefix, possibly empty. */
    unsigned digits;                       /**< Minimum decimal width, including leading zeros. */
} MemberIdFormat;

/** @brief Borrow the configured spelling of automatic logins.
 * @return Process-owned settings, read-only after station setup. The caller
 * checks existing reservations and commits the chosen name under the journal lock.
 */
const MemberIdFormat *member_startup_id_format(void);

#endif
