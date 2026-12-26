#ifndef LINER_BOARD_ACCESS_H
#define LINER_BOARD_ACCESS_H

/** @file
 * @brief Private access journal operations on the single board worker.
 */
#include <stdint.h>

/** Open before the article index. Validate locations only after move replay. */
int board_access_open(const char *path);
/** Verify all retained article locations against the index. */
int board_access_validate_history(void);
/** Force retention at startup or during deletion recovery. Callers handle failure. */
int board_access_compact(void);
/** Report sticky persistence failures to the worker. */
int board_access_broken(void);
/** Release the access journal and its disposable working index. */
void board_access_close(void);

/** Record a completed read or post using a validated article ID.
 * Return zero on persistence failure. A post is already durable at this point. */
int board_access_record(char kind, uint32_t article, uint32_t user);

/** Consume a pending refresh once, including after a failed operation. */
int board_access_take_refresh(void);

#endif
