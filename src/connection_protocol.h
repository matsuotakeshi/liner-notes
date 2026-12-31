#ifndef LINER_CONNECTION_PROTOCOL_H
#define LINER_CONNECTION_PROTOCOL_H
#include "connection_core.h"

/** @file
 * @brief Format authorized administrative results for RAW clients.
 *
 * Supply trusted, NUL-terminated row strings and separate output storage.
 * On a failed write the formatter clears the entire supplied buffer. Do not
 * publish the response until the final operation reports success.
 */

/** A single report under construction. Subsequent rows are ignored on failure. */
typedef struct {
    char *out;       /**< Borrowed destination, NULL for an invalidated report. */
    size_t capacity; /**< Destination size including room for the NUL. */
    size_t used;     /**< Bytes written, excluding the NUL. */
} ConnectionReport;

/**
 * @brief Write the header for a streaming connection listing.
 * @param[out] out Caller-owned buffer retained through finish.
 * @param[in] size Writable bytes in out.
 * @return Initialized writer, or an empty writer on missing or insufficient storage.
 */
ConnectionReport connection_protocol_begin(char *out, size_t size);

/**
 * @brief Append a row or invalidate the report on an unknown mode or write failure.
 * @param[in,out] report Writer returned by connection_protocol_begin.
 * @param[in] row Authorized snapshot borrowed only during this call.
 */
void connection_protocol_append(ConnectionReport *report, const ConnectionSummary *row);

/**
 * @brief Append the footer once, even for a listing with no rows.
 * @param[in,out] report Writer after all rows have been supplied.
 * @return One for a complete response, zero if any step failed.
 */
int connection_protocol_finish(ConnectionReport *report);

/**
 * @brief Format a materialized page with the same framing as the streaming writer.
 * @param[in] rows Borrowed array of authorized snapshots, optionally NULL when empty.
 * @param[in] count Number of rows in the array.
 * @param[out] out Caller-owned destination.
 * @param[in] size Writable bytes including room for the NUL.
 * @return One for a complete listing, zero on error.
 */
int connection_protocol_list(const ConnectionSummary *rows, size_t count, char *out, size_t size);

/** Completed runtime effects, never commands or authorization decisions. */
typedef enum {
    CONNECTION_ANNOUNCED,
    CONNECTION_DISCONNECTED,
    CONNECTION_MISSING,
    CONNECTION_CANCELLED,
    CONNECTION_SCHEDULED
} ConnectionReply;

/**
 * @brief Format a single control reply without performing the action.
 * @param[in] reply Completed runtime effect.
 * @param[in] number Connection ID for a disconnect, delay in seconds for a schedule.
 * @param[out] out Caller-owned destination.
 * @param[in] size Writable bytes including room for the NUL.
 * @return One for a complete line, zero for missing space or an unknown effect.
 */
int connection_protocol_reply(ConnectionReply reply, uint32_t number, char *out, size_t size);
#endif
