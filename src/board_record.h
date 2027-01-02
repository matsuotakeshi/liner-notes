#ifndef LINER_BOARD_RECORD_H
#define LINER_BOARD_RECORD_H

/** @file
 * @brief Private record layout for article append and replay.
 * RTBOARD5 keeps version 4 records. The journal owns the stream and its header.
 */
#include "board_frame.h"

/** @brief Caller-owned scratch space for a single fixed or compact record. */
typedef struct {
    unsigned char bytes[BOARD_V4_BASE + CONTENT_BODY]; /**< Row bytes including the checksum. */
} BoardRecordBuffer;

/** @brief Borrowed byte spans. Decoded fields need not be NUL-terminated.
 * Copy any needed data before reusing or releasing the input buffer.
 */
typedef struct {
    uint32_t id;        /**< One-based article number without the compact flag. */
    uint32_t parent;    /**< Earlier article number, or zero for a root. */
    uint32_t board;     /**< Board number, decoded as one before version 4. */
    uint64_t created;   /**< Creation time in seconds, zero for version 1. */
    const char *title;  /**< Title span without padding. */
    const char *body;   /**< Body span without padding. */
    const char *author; /**< Author span, NULL on decode before version 3. */
    size_t title_size;  /**< Title length in bytes. */
    size_t body_size;   /**< Body length in bytes. */
    size_t author_size; /**< Author bytes, including the full padded field on decode. */
} BoardRecord;

/** @brief Measure a frame from its prefix without checking its contents.
 * @param[in] version Record layout version, one through four.
 * @param[in] buffer Borrowed storage with at least BOARD_RECORD_PREFIX bytes initialized.
 * @return Total bytes including checksum, or zero for invalid framing.
 */
size_t board_record_size(int version, const BoardRecordBuffer *buffer);

/** @brief Validate a complete record and borrow its spans for replay.
 * @param[in] version Record layout version, one through four.
 * @param[in] buffer Borrowed record storage that must outlive the decoded spans.
 * @param[in] length Number of initialized bytes in the record.
 * @param[in] expected_id Next sequential article number.
 * @param[out] out Caller-owned view. Unchanged on rejection.
 * @return Nonzero on successful decoding. The index owner checks board membership.
 */
int board_record_decode(int version, const BoardRecordBuffer *buffer, size_t length,
                        uint32_t expected_id, BoardRecord *out);

/** @brief Encode a checked post into independent caller-owned storage.
 * @param[in] version Record layout version, one through four.
 * @param[in] record Borrowed validated post with readable spans for all supplied lengths.
 * @param[out] buffer Separate destination. Use only the returned byte count.
 * @return Bytes written, or zero for unsupported framing or field lengths.
 */
size_t board_record_encode(int version, const BoardRecord *record, BoardRecordBuffer *buffer);

#endif
