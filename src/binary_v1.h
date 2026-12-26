/**
 * @file
 * @brief Byte layout shared by the binary-v1 connector and vault replies.
 */
#ifndef LINER_BINARY_V1_H
#define LINER_BINARY_V1_H
#include <stdint.h>

/* The frame length excludes the prefix. R, W and D each start their
 * payload with a kind, an ID and an offset, even for a zero-byte read. */
enum {
    BINARY_V1_PREFIX_BYTES = 5,
    BINARY_V1_ID_AT = 1,
    BINARY_V1_OFFSET_AT = 5,
    BINARY_V1_FILE_HEADER = 9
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
#endif
