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

/** Read four available bytes in network order without requiring alignment. */
static inline uint32_t binary_v1_read_u32(const unsigned char *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/** Write four bytes in network order. The caller checks capacity first. */
static inline void binary_v1_write_u32(unsigned char *p, uint32_t value) {
    p[0] = (unsigned char)(value >> 24);
    p[1] = (unsigned char)(value >> 16);
    p[2] = (unsigned char)(value >> 8);
    p[3] = (unsigned char)value;
}
/** Validate the whole R or W payload before reading either integer.
 * The length includes the file header but excludes the frame prefix. */
static inline int binary_v1_file_request(unsigned char kind, size_t length) {
    if (kind == 'R') {
        return length == BINARY_V1_FILE_HEADER;
    }
    return kind == 'W' && length > BINARY_V1_FILE_HEADER &&
           length <= BINARY_V1_FILE_HEADER + BINARY_V1_FILE_BYTES;
}

/** Build a D payload from a borrowed, non-overlapping read buffer.
 * EOF still carries the file header. Return zero without publishing a
 * partial header if the chunk or destination violates the wire bounds. */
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
