#ifndef LINER_CONNECTOR_CORE_H
#define LINER_CONNECTOR_CORE_H
#include <stddef.h>
#include <stdint.h>
#include "content_limits.h"
#include "binary_v1.h"

/** @file
 * @brief Per-session block assembly and binary-v1 framing.
 *
 * Callers supply monotonic milliseconds and enforce expiration before accepting more input.
 * Framing grants neither authentication nor store access. Command checks remain in the adapter.
 */

/** Per-connection wire limits in bytes. */
enum {
    CONNECTOR_FILE_BLOCK_MAX = 90000,                    /**< File request byte limit. */
    CONNECTOR_LINK_BLOCK_MAX = 360000,                   /**< Link request byte limit. */
    CONNECTOR_UPDATE_BLOCK_MAX = 2 * CONTENT_BODY + 512, /**< Web update byte limit. */
    CONNECTOR_FRAME_MAX = 1024,                          /**< Input frame bytes after the prefix. */
    CONNECTOR_WRITE_MAX = BINARY_V1_FILE_BYTES /**< Write data bytes without the header. */
};

/** Determines the size limit and whether buffered data must be wiped. */
typedef enum {
    CONNECTOR_FILE_BLOCK,  /**< File operation. */
    CONNECTOR_LINK_BLOCK,  /**< Linked article operation. */
    CONNECTOR_UPDATE_BLOCK /**< Web update that may contain private mail. */
} ConnectorBlockKind;

/** Zero-initialize before first use. Do not copy an active block. */
typedef struct {
    char *data;              /**< Owned allocation or NULL when empty. */
    size_t size;             /**< Declared payload size without the trailing NUL. */
    size_t used;             /**< Received bytes in the owned buffer. */
    uint64_t deadline;       /**< Absolute assembly deadline in milliseconds. */
    ConnectorBlockKind kind; /**< Limit and cleanup policy for the active block. */
} ConnectorBlock;

/**
 * @brief Wipe received update bytes, free any owned buffer and reset the block.
 * @param[in,out] block Initialized block, including an already empty one.
 */
void connector_block_clear(ConnectorBlock *block);

/**
 * @brief Replace the previous block even if the new request fails.
 * @param[in,out] block Initialized block to clear before validating the request.
 * @param[in] kind Requested block type.
 * @param[in] size Nonzero byte count within the limit for kind.
 * @param[in] now Start of the fixed 60-second assembly period in milliseconds.
 * @return One on allocation, zero on invalid kind or size, minus one on allocation failure.
 */
int connector_block_begin(ConnectorBlock *block, ConnectorBlockKind kind, size_t size,
                          uint64_t now);

/**
 * @brief Append without extending the block deadline.
 * @param[in,out] block Active block, cleared on a missing buffer or an overrun.
 * @param[in] data Non-overlapping input borrowed for this call, nullable for zero bytes.
 * @param[in] size Bytes to append. Zero only queries completion of an active block.
 * @return Minus one on error, zero while incomplete, one when full.
 */
int connector_block_append(ConnectorBlock *block, const char *data, size_t size);

/**
 * @brief Detach a complete payload and reset the block without freeing the payload.
 * @param[in,out] block Initialized block, unchanged if absent or incomplete.
 * @param[out] kind Receives the block type on success only.
 * @return NUL-terminated allocation or NULL. The caller must wipe sensitive data before free.
 */
char *connector_block_take(ConnectorBlock *block, ConnectorBlockKind *kind);

/**
 * @brief Test a block deadline without clearing the buffer.
 * @param[in] block Initialized block.
 * @param[in] now Current time in milliseconds.
 * @return Nonzero only for an owned block at or past its deadline.
 */
int connector_block_expired(const ConnectorBlock *block, uint64_t now);

/** Per-connection input buffer. Initialize with connector_reader_enter before feeding bytes. */
typedef struct {
    size_t used;       /**< Buffered bytes including the frame prefix. */
    size_t length;     /**< Declared payload size once the prefix has arrived. */
    uint64_t deadline; /**< Absolute idle or assembly deadline in milliseconds. */
    unsigned char bytes[CONNECTOR_FRAME_MAX + BINARY_V1_PREFIX_BYTES]; /**< Prefix and payload. */
} ConnectorReader;

/** Decoded request. Only file operations supply an ID and offset. */
typedef struct {
    unsigned char kind;        /**< Decoded request tag, zero until successful. */
    uint32_t id;               /**< File ID for read and write requests. */
    uint32_t offset;           /**< Byte position for read and write requests. */
    const unsigned char *data; /**< Borrowed from the reader until the next feed or enter. */
    size_t size;               /**< Bytes in data, excluding the command or file header. */
} ConnectorFrame;

/**
 * @brief Clear any partial frame and start a 60-second idle period.
 * @param[out] reader State owned by this connection.
 * @param[in] now Current time in milliseconds.
 */
void connector_reader_enter(ConnectorReader *reader, uint64_t now);

/**
 * @brief Restore the idle deadline without clearing buffered bytes.
 * @param[in,out] reader Reader between frames.
 * @param[in] now Current time in milliseconds.
 */
void connector_reader_touch(ConnectorReader *reader, uint64_t now);

/**
 * @brief Test the active frame or idle deadline.
 * @param[in] reader Initialized reader.
 * @param[in] now Current time in milliseconds.
 * @return Nonzero at or past the deadline.
 */
int connector_reader_expired(const ConnectorReader *reader, uint64_t now);

/**
 * @brief Accept one byte. The first prefix byte starts a fixed 15-second frame deadline.
 * @param[in,out] reader Active reader. Completion restores the 60-second idle deadline.
 * @param[in] byte Next wire byte.
 * @param[in] now Current time in milliseconds.
 * @param[out] frame Cleared on every call. A decoded L line still requires command validation.
 * @return One for a decoded request, zero for more input, minus one to abort the connection.
 */
int connector_reader_feed(ConnectorReader *reader, unsigned char byte, uint64_t now,
                          ConnectorFrame *frame);

/**
 * @brief Encode one binary-v1 frame without partial writes.
 * @param[in] kind Optional tag. Zero means data already contains the whole payload.
 * @param[in] data Borrowed payload, disjoint from out, nullable for zero bytes.
 * @param[in] size Bytes in data.
 * @param[in] maximum Logical body limit including any tag but excluding the prefix.
 * @param[out] out Destination, unchanged on failure.
 * @param[in] capacity Writable bytes including room for the prefix.
 * @param[out] written Total encoded bytes on success, zero on failure.
 * @return One for complete output, zero for an empty body or an exceeded limit.
 */
int connector_frame_encode(unsigned char kind, const void *data, size_t size, size_t maximum,
                           unsigned char *out, size_t capacity, size_t *written);
#endif
