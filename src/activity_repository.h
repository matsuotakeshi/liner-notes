#ifndef ACTIVITY_REPOSITORY_H
#define ACTIVITY_REPOSITORY_H
#include "activity_core.h"

/**
 * @file
 * @brief Serialized journal and retained GATHER history.
 *
 * Only the Core admits live operations. Open, replay and close run without
 * live worker requests. Retention is fixed between open and close.
 */

/** @brief One retained GATHER entry without profile data. */
typedef struct {
    uint32_t sequence;            /**< Journal sequence including intervening audit entries. */
    uint32_t actor;               /**< Author's member ID. */
    uint64_t time;                /**< Timestamp from the journal. */
    char body[ACTIVITY_BODY + 1]; /**< Owned message, including line endings. */
} ActivityRecord;

/**
 * @brief Check whether the journal can serve live requests.
 * @return Nonzero if the journal is open and has no recorded failure.
 */
int activity_repository_ready(void);

/**
 * @brief Read the configured GATHER retention limit.
 * @return Maximum retained rows, zero when GATHER is disabled.
 */
unsigned activity_repository_limit(void);

/**
 * @brief Count the GATHER rows in the current window.
 * @return Retained messages, excluding administrative audit entries.
 */
unsigned activity_repository_count(void);

/**
 * @brief Copy a single retained row in chronological order.
 * @param[in] cursor Zero-based offset from the oldest retained message.
 * @param[out] out Required destination, cleared if the read fails.
 * @return 1 on success or 0 for a missing destination, an unavailable journal
 *         or an offset at or beyond the retained count.
 */
int activity_repository_read(unsigned cursor, ActivityRecord *out);

/**
 * @brief Append an authorized entry and apply a GATHER row to the live window.
 * @param[in] kind G for GATHER or A, K, S or C for an audit entry.
 * @param[in] actor Authenticated member ID.
 * @param[in] target Numeric operand for an audit entry, zero for GATHER.
 * @param[in] text Borrowed, validated, terminated text within the journal limit.
 * @return 1 after append and any required application, otherwise 0. A failed
 *         application can leave the appended row on disk. Do not retry blindly.
 */
int activity_repository_append(char kind, uint32_t actor, uint32_t target, const char *text);
#endif
