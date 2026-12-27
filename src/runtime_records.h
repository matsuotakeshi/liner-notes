#ifndef LINER_RUNTIME_RECORDS_H
#define LINER_RUNTIME_RECORDS_H

/** @file
 * @brief Record a connection's lifetime without deciding when to release its slot.
 */
#include "runtime_peers.h"

typedef enum {
    RUNTIME_RECORDS_OK,
    RUNTIME_PREFERENCES_FAILED, /**< Continue serving, report failure on exit. */
    RUNTIME_JOURNAL_FAILED      /**< Stop serving and leave the journal for recovery. */
} RuntimeRecordResult;

typedef enum { RUNTIME_RECORDS_BEFORE, RUNTIME_RECORDS_AFTER } RuntimeRecordPhase;

/** Use the slot assigned by Session Core through the final journal update.
 * Register only after successful initialization. Set the flag only on success.
 * @return Zero on journal failure. The event loop still owns the partial session.
 */
int runtime_records_start(Connection *c, uint64_t now);

/** Record the identity on both sides of dispatch using this pass's timestamp.
 * Run maintenance only before dispatch, after a successful update.
 * @return Zero to stop preparing the current poll batch.
 */
int runtime_records_update(const SessionCore *core, uint64_t now, RuntimeRecordPhase phase);

/** Called once per attached slot, before disposing any of its state.
 * Each final journal operation samples the monotonic clock separately.
 * Journal failure takes precedence over preference queue failure.
 */
RuntimeRecordResult runtime_records_finish(const Connection *connection, uint64_t (*now_ms)(void));

#endif
