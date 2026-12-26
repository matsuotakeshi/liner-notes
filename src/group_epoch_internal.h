#ifndef LINER_GROUP_EPOCH_INTERNAL_H
#define LINER_GROUP_EPOCH_INTERNAL_H

/** @file
 * @brief Private, synchronous worker operations for a successful group move.
 */
#include "group_epoch.h"

/**
 * @brief Advance the selected accounts after authorization and durable commit.
 * @param[in] scope Membership rule owned by the operation.
 * @param[in] through Member count already checked against MEMBER_MAX before commit.
 * @param[in] actor Account of the authenticated administrator.
 * @return The exact range and updated actor epoch for immediate publication.
 * @note Never call on rejection or storage failure. No vault events are sent here.
 */
GroupEpochChange group_epoch_advance(GroupEpochScope scope, uint32_t through, uint32_t actor);

/**
 * @brief Walk the same slot set during invalidation and subsequent publication.
 * @param[in] change Borrowed worker-local range. Do not retain across jobs.
 * @param[in] previous Zero for the first slot, otherwise the previous return value.
 * @return Next selected account number in ascending order or zero at the end.
 */
uint32_t group_epoch_next(const GroupEpochChange *change, uint32_t previous);

#endif
