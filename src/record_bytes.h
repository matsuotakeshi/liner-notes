#ifndef LINER_RECORD_BYTES_H
#define LINER_RECORD_BYTES_H

#include <stddef.h>
#include <stdint.h>

/** @file
 * @brief Little-endian record fields and the legacy corruption check.
 *
 * Fields can start at an unaligned offset,
 * including after a variable-length article body. The format owner checks
 * the available span and chooses the exact bytes covered by each checksum.
 */
/** @brief Decode a 32-bit unsigned field without moving the cursor.
 * @param[in] p Start of at least 4 readable bytes.
 * @return The decoded value in host byte order.
 */
static inline uint32_t record_get32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/** @brief Encode a 32-bit unsigned field in little-endian order.
 * @param[out] p Start of at least 4 writable bytes.
 * @param value Unsigned value in host byte order.
 */
static inline void record_put32(unsigned char *p, uint32_t value) {
    for (unsigned i = 0; i < 4; i++) {
        p[i] = (unsigned char)(value >> (8 * i));
    }
}

/** @brief Decode a 64-bit unsigned field without moving the cursor.
 * @param[in] p Start of at least 8 readable bytes.
 * @return The decoded value in host byte order.
 */
static inline uint64_t record_get64(const unsigned char *p) {
    return record_get32(p) | ((uint64_t)record_get32(p + 4) << 32);
}

/** @brief Encode a 64-bit unsigned field in little-endian order.
 * @param[out] p Start of at least 8 writable bytes.
 * @param value Unsigned value in host byte order.
 */
static inline void record_put64(unsigned char *p, uint64_t value) {
    record_put32(p, (uint32_t)value);
    record_put32(p + 4, (uint32_t)(value >> 32));
}

/** @brief Check reserved bytes or padding in a half-open range.
 * @param[in] row Record containing at least end bytes.
 * @param first Offset of the first byte to check, no greater than end.
 * @param end Exclusive upper bound.
 * @return Nonzero if the range is empty or all its bytes are zero.
 */
static inline int record_zero_range(const unsigned char *row, size_t first, size_t end) {
    for (size_t i = first; i < end; i++) {
        if (row[i]) {
            return 0;
        }
    }
    return 1;
}

/** @brief Compute the legacy corruption check. Never use it for authentication.
 * @param[in] p Start of the bytes selected by the format owner.
 * @param bytes Number of bytes to read.
 * @return FNV-1a checksum, or the offset basis for an empty span.
 */
static inline uint32_t record_fnv1a(const unsigned char *p, size_t bytes) {
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < bytes; i++) {
        hash = (hash ^ p[i]) * 16777619u;
    }
    return hash;
}

#endif
