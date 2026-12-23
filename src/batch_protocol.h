#ifndef LINER_BATCH_PROTOCOL_H
#define LINER_BATCH_PROTOCOL_H
#include "batch_core.h"
/* Parses trusted worker response suffixes (space-prefixed IDs), preserving the
 * existing valid-prefix semantics and 16-ID cap. Not user command validation. */
BatchIds batch_response_ids(const char *);
/* Empty ID list produces empty text; no partial text on capacity failure. */
int batch_format_ids(const BatchIds *, char *, size_t);
/**
 * @brief Format borrowed mail attachment IDs in transfer order without copying the array.
 * @param ids Worker feedback with at most BATCH_CAPACITY readable IDs.
 * @param count Reported number of attachments. Excess counts are rejected before reading IDs.
 * @param out Text buffer. Empty receipts leave it alone. Formatting errors clear it if possible.
 * @param size Capacity of out in bytes, including the terminator.
 * @return 1 only for a nonempty, complete list.
 */
int batch_format_attachments(const uint32_t *ids, unsigned count, char *out, size_t size);
/* Existing helper receipt syntax; caller MUST validate connection/generation. */
int batch_download_receipt(const char *, uint32_t *);
#endif
