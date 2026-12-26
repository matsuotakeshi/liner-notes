#ifndef LINER_RECORD_BYTES_H
#define LINER_RECORD_BYTES_H

#include <stddef.h>
#include <stdint.h>

/* Private on-disk primitives. Fields can start at an unaligned offset,
 * including after a variable-length article body. The format owner checks
 * the available span and chooses the exact bytes covered by each checksum.
 */
static inline uint32_t record_get32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void record_put32(unsigned char *p, uint32_t value) {
    for (unsigned i = 0; i < 4; i++) {
        p[i] = (unsigned char)(value >> (8 * i));
    }
}

static inline uint64_t record_get64(const unsigned char *p) {
    return record_get32(p) | ((uint64_t)record_get32(p + 4) << 32);
}

static inline void record_put64(unsigned char *p, uint64_t value) {
    record_put32(p, (uint32_t)value);
    record_put32(p + 4, (uint32_t)(value >> 32));
}

/** Check reserved bytes and field padding over a half-open range. */
static inline int record_zero_range(const unsigned char *row, size_t first, size_t end) {
    for (size_t i = first; i < end; i++) {
        if (row[i]) {
            return 0;
        }
    }
    return 1;
}

/* Legacy FNV-1a for accidental corruption, never for authentication. */
static inline uint32_t record_fnv1a(const unsigned char *p, size_t bytes) {
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < bytes; i++) {
        hash = (hash ^ p[i]) * 16777619u;
    }
    return hash;
}

#endif
