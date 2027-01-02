/**
 * @file
 * @brief Byte layout shared by the binary-v1 connector and vault replies.
 */
#ifndef LINER_BINARY_V1_H
#define LINER_BINARY_V1_H
#include <stdint.h>
#include <string.h>

/* The frame length excludes the prefix. R, W and D each start their
 * payload with a kind, an ID and an offset, even for a zero-byte read. */
enum {
    BINARY_V1_PREFIX_BYTES = 5,
    BINARY_V1_ID_AT = 1,
    BINARY_V1_OFFSET_AT = 5,
    BINARY_V1_FILE_HEADER = 9,
    BINARY_V1_FILE_BYTES = 768
};

/**
 * @brief Read four bytes in network order without requiring alignment.
 * @param[in] p Start of four readable bytes.
 * @return Decoded unsigned integer.
 */
static inline uint32_t binary_v1_read_u32(const unsigned char *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/**
 * @brief Write an unsigned integer in network order.
 * @param[out] p Start of four writable bytes. The caller checks capacity.
 * @param[in] value Integer to encode.
 */
static inline void binary_v1_write_u32(unsigned char *p, uint32_t value) {
    p[0] = (unsigned char)(value >> 24);
    p[1] = (unsigned char)(value >> 16);
    p[2] = (unsigned char)(value >> 8);
    p[3] = (unsigned char)value;
}

/**
 * @brief Validate the data span of a decoded file request without adding the header.
 * @param[in] kind Request tag.
 * @param[in] count Data bytes only, excluding both the frame prefix and file header.
 * @return One for an empty R or a W with 1 to 768 bytes, zero otherwise.
 */
static inline int binary_v1_request_data_valid(unsigned char kind, size_t count) {
    if (kind == 'R') {
        return count == 0;
    }
    return kind == 'W' && count > 0 && count <= BINARY_V1_FILE_BYTES;
}

/**
 * @brief Check the file request shape before reading either integer.
 * @param[in] kind Request tag from the first byte of the payload.
 * @param[in] length Payload bytes including the file header, excluding the frame prefix.
 * @return One for a header-only R or a W with 1 to 768 data bytes, zero otherwise.
 */
static inline int binary_v1_file_request(unsigned char kind, size_t length) {
    return length >= BINARY_V1_FILE_HEADER &&
           binary_v1_request_data_valid(kind, length - BINARY_V1_FILE_HEADER);
}

/**
 * @brief Build a D payload. Even an empty read carries the full file header.
 * @param[out] out Destination, unchanged on failure.
 * @param[in] capacity Writable bytes in out.
 * @param[in] id File identifier supplied by the caller.
 * @param[in] offset Byte offset of the read.
 * @param[in] bytes Borrowed source disjoint from out, nullable for an empty read.
 * @param[in] count Number of bytes to copy.
 * @return Payload size including the header, or zero for a large chunk or short destination.
 */
static inline size_t binary_v1_data_payload(unsigned char *out, size_t capacity, uint32_t id,
                                            uint32_t offset, const unsigned char *bytes,
                                            size_t count) {
    if (count > BINARY_V1_FILE_BYTES || capacity < BINARY_V1_FILE_HEADER + count) {
        return 0;
    }
    out[0] = 'D';
    binary_v1_write_u32(out + BINARY_V1_ID_AT, id);
    binary_v1_write_u32(out + BINARY_V1_OFFSET_AT, offset);
    if (count) {
        memcpy(out + BINARY_V1_FILE_HEADER, bytes, count);
    }
    return BINARY_V1_FILE_HEADER + count;
}
#endif
