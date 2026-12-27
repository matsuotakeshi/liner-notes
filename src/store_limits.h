#ifndef STORE_LIMITS_H
#define STORE_LIMITS_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "content_limits.h"
extern uint32_t limit_articles, limit_mail, limit_user_posts;

/** Reserve one entry for an append-only array before committing a journal row.
 * Unlike sparse indexes, every new slot is fully assigned before it is read.
 * @param entries Owned allocation, or NULL when empty.
 * @param count Number of initialized entries.
 * @param capacity Allocated slots. Updated only on successful growth.
 * @param initial First allocation in slots.
 * @param width Bytes per entry.
 * @return Current or resized array. On NULL the caller still owns the original.
 */
static inline void *store_reserve_append(void *entries, size_t count, size_t *capacity,
                                         size_t initial, size_t width) {
    if (count < *capacity) {
        return entries;
    }
    if (count != *capacity || *capacity > SIZE_MAX / 2) {
        return NULL;
    }
    size_t next = *capacity ? *capacity * 2 : initial;
    if (!next || !width || next > SIZE_MAX / width) {
        return NULL;
    }
    void *grown = realloc(entries, next * width);
    if (grown) {
        *capacity = next;
    }
    return grown;
}

/** Grow an owned sparse index before writing its journal.
 * @param data Address of a void pointer to the allocation, initially NULL.
 * @param capacity Allocated slots, initially zero.
 * @param need Required slots, including any reserved slot at index zero.
 * @param width Nonzero byte size of a slot, constant for this allocation.
 * @return One with new slots zeroed, or zero with both outputs unchanged.
 */
static inline int store_reserve(void **data, size_t *capacity, size_t need, size_t width) {
    if (need <= *capacity) {
        return 1;
    }
    size_t next = *capacity ? *capacity : 64;
    while (next < need) {
        if (next > SIZE_MAX / 2) {
            next = need;
            break;
        }
        next *= 2;
    }
    if (next > SIZE_MAX / width) {
        return 0;
    }
    void *copy = realloc(*data, next * width);
    if (!copy) {
        return 0;
    }
    memset((char *)copy + *capacity * width, 0, (next - *capacity) * width);
    *data = copy;
    *capacity = next;
    return 1;
}

/** Reserve a sparse byte index without writing through an incompatible pointer.
 * @param flags Address of the owned byte array, initially NULL.
 * @param capacity Allocated slots, initially zero.
 * @param need Required slots, including any reserved slot at index zero.
 * @return One on success. On failure the original array and capacity are retained.
 */
static inline int store_reserve_flags(unsigned char **flags, size_t *capacity, size_t need) {
    void *storage = *flags;
    if (!store_reserve(&storage, capacity, need, sizeof(**flags))) {
        return 0;
    }
    *flags = storage;
    return 1;
}
#endif
