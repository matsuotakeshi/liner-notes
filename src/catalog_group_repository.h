#ifndef CATALOG_GROUP_REPOSITORY_H
#define CATALOG_GROUP_REPOSITORY_H

/** @file
 * @brief Group persistence on the single board worker.
 * Core validates identity, ACL and group values before mutation.
 */
#include <stdint.h>

/** Return 1 if the worker's settings store is available. */
int catalog_group_repository_ready(void);

/** Record a delegation or clear the board's records for group zero.
 * Return 1 on success, including an existing association. */
int catalog_group_repository_delegate(uint32_t actor, uint32_t board, unsigned group);

/** Persist the intent before applying ACL and member changes. A zero result
 * can follow durable changes. Replay completes the operation on restart. */
int catalog_group_repository_move(uint32_t actor, uint32_t board, unsigned from, unsigned to);

/** Replay pending intents at startup or after saving a move. Return 1 after
 * all intents are complete. The live caller alone notifies sessions. */
int catalog_group_repository_recover(void);
#endif
