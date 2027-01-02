#ifndef LINER_RUNTIME_RECORDS_H
#define LINER_RUNTIME_RECORDS_H

/** @file
 * @brief Record a connection's lifetime without deciding when to release its slot.
 */
#include "runtime_peers.h"

/** Outcome for the event loop after disconnect processing. */
typedef enum {
    RUNTIME_RECORDS_OK,         /**< No immediate error. Deferred writes may still fail. */
    RUNTIME_PREFERENCES_FAILED, /**< Continue serving, report failure on exit. */
    RUNTIME_JOURNAL_FAILED      /**< Stop serving and leave the journal for recovery. */
} RuntimeRecordResult;

/** Points at which the event loop records the current identity. */
typedef enum {
    RUNTIME_RECORDS_BEFORE, /**< Before dispatch, with journal maintenance. */
    RUNTIME_RECORDS_AFTER   /**< After successful dispatch, without maintenance. */
} RuntimeRecordPhase;

/**
 * @brief Register an initialized session once, retaining the RAW label for SSH.
 * @param c Borrowed connection with its assigned slot and registration flag clear.
 *          Set the flag only on success. The caller still owns teardown on failure.
 * @param now Monotonic time in milliseconds.
 * @return Nonzero on success, including disabled logging. Zero on journal failure.
 */
int runtime_records_start(Connection *c, uint64_t now);

/**
 * @brief Record the current identity, attempting maintenance only after a successful
 *        update before dispatch.
 * @param core Borrowed session with the original slot and current user.
 * @param now Monotonic milliseconds shared by both phases of this poll pass.
 * @param phase Whether dispatch has already run.
 * @return Nonzero on success. Zero stops preparation of the current poll batch.
 */
int runtime_records_update(const SessionCore *core, uint64_t now, RuntimeRecordPhase phase);

/**
 * @brief Detach conference state, submit pending preferences and finish registered logs.
 * @param connection Borrowed slot, possibly partially initialized. Call once before
 *                   disposing the session. The worker copies any enqueued request.
 * @param now_ms Monotonic clock sampled separately for each attempted journal operation.
 * @return RUNTIME_JOURNAL_FAILED if the final identity update or disconnect failed,
 *         even if preference submission failed too. Otherwise RUNTIME_PREFERENCES_FAILED
 *         if allocation, request preparation or queuing fails after a positive probe.
 *         RUNTIME_RECORDS_OK means no immediate error.
 */
RuntimeRecordResult runtime_records_finish(const Connection *connection, uint64_t (*now_ms)(void));

#endif
