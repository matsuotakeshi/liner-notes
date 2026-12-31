#ifndef LINER_BATCH_PROTOCOL_H
#define LINER_BATCH_PROTOCOL_H

/** @file
 * @brief Bounded batch formatting and legacy worker response parsing.
 */
#include "batch_core.h"

/**
 * @brief Parse the valid prefix of a trusted worker response, without validating user commands.
 * @param[in] p Borrowed NUL-terminated suffix with one space before each positive decimal ID.
 * @return Up to BATCH_CAPACITY IDs in input order. Stop at the first invalid entry or separator.
 */
BatchIds batch_response_ids(const char *p);

/**
 * @brief Format selected IDs as a comma-separated string.
 * @param[in] ids Borrowed list, including an empty selection.
 * @param[out] out Caller buffer, cleared on failure if size is nonzero.
 * @param[in] size Capacity in bytes including the terminator. Zero leaves the buffer untouched.
 * @return 1 for complete output, 0 for an excessive count or formatting failure.
 */
int batch_format_ids(const BatchIds *ids, char *out, size_t size);

/**
 * @brief Build a download request list from pending IDs in selection order.
 * @param batch Read-only vault selection with separate copy and download receipts.
 * @param out Caller-owned buffer for the comma-separated IDs.
 * @param size Capacity including the terminator.
 * @param count Number of pending IDs on success, zero on failure.
 * @return 1 for a complete list, including an empty one, or 0 on formatting failure.
 */
int batch_format_pending(const BatchSelection *batch, char *out, size_t size, unsigned *count);
/**
 * @brief Format borrowed mail attachment IDs in transfer order without copying the array.
 * @param ids Worker feedback with at most BATCH_CAPACITY readable IDs.
 * @param count Reported number of attachments. Excess counts are rejected before reading IDs.
 * @param out Text buffer. Empty receipts leave it alone. Formatting errors clear it if possible.
 * @param size Capacity of out in bytes, including the terminator.
 * @return 1 only for a nonempty, complete list.
 */
int batch_format_attachments(const uint32_t *ids, unsigned count, char *out, size_t size);

/**
 * @brief Read a legacy helper receipt without checking the connection or its generation.
 * @param[in] text Borrowed NUL-terminated helper response. Trailing text is accepted.
 * @param[out] id Parsed value, or zero on failure. The caller must verify the session and ID.
 * @return 1 if a number was parsed after DOWNLOADED, otherwise 0.
 */
int batch_download_receipt(const char *text, uint32_t *id);
#endif
