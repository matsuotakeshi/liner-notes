#ifndef LINER_GROUP_EPOCH_H
#define LINER_GROUP_EPOCH_H

/** @file
 * @brief Account range invalidated by a committed group migration.
 */
#include <stdint.h>

/** GROUPMOVE skips holes. BOARDGROUP also advances vacant slot epochs. */
typedef enum { GROUP_EPOCH_NAMED, GROUP_EPOCH_ALL } GroupEpochScope;

/** Value passed directly to vault publication on the same serialized worker. */
typedef struct {
    uint32_t through;      /**< Inclusive upper bound, at most MEMBER_MAX. */
    uint32_t actor_epoch;  /**< New epoch retained by the issuing session. */
    GroupEpochScope scope; /**< Set by the Core that committed the migration. */
} GroupEpochChange;

#endif
