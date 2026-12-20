#ifndef LINER_BOARD_ACCESS_H
#define LINER_BOARD_ACCESS_H

/** @file
 * @brief Private access journal operations on the single board worker.
 */
#include <stdint.h>

/** Record a completed read or post using a validated article ID.
 * Return zero on persistence failure. A post is already durable at this point. */
int board_access_record(char kind, uint32_t article, uint32_t user);

/** Consume a pending refresh once, including after a failed operation. */
int board_access_take_refresh(void);

#endif
