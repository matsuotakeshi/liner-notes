/**
 * @file group_bits.h
 * @brief Map one-based group numbers to the four words shared by members and ACLs.
 */
#ifndef LINER_GROUP_BITS_H
#define LINER_GROUP_BITS_H

#include <stdint.h>

/** Highest one-based group shared by board ACLs and member records. */
enum { GROUP_NUMBER_MAX = 100 };

/** Return true only for an addressable group. Zero can separately mean clear delegation. */
static inline int group_number_valid(unsigned number) {
    return number && number <= GROUP_NUMBER_MAX;
}

/** Check only the endpoints. The caller checks authority, scope and storage capacity. */
static inline int group_move_valid(unsigned from, unsigned to) {
    return group_number_valid(from) && group_number_valid(to) && from != to;
}

typedef struct {
    unsigned word;
    uint32_t mask;
} GroupBit;

/**
 * @brief Locate a group after the caller has validated its range (1..100).
 * @param number Group number, limited to 1..32 for legacy level records.
 * @return Zero-based word index and a single bit in that word.
 */
static inline GroupBit group_bit(unsigned number) {
    unsigned index = number - 1;
    return (GroupBit){index / 32, UINT32_C(1) << (index % 32)};
}

/** Copy the legacy low word and three extension words without assuming adjacent storage. */
static inline void group_bits_copy(uint32_t words[4], uint32_t low, const uint32_t high[3]) {
    words[0] = low;
    for (unsigned i = 0; i < 3; i++) {
        words[i + 1] = high[i];
    }
}

/** Check only group inclusion. Board and vault level and account rules differ. */
static inline int group_bits_include(const uint32_t held[4], const uint32_t required[4]) {
    for (unsigned i = 0; i < 4; i++) {
        if ((held[i] & required[i]) != required[i]) {
            return 0;
        }
    }
    return 1;
}

/**
 * @brief Add a distinct group to a parsed set without imposing any ACL syntax.
 * @param[in,out] words Four words in ascending group order.
 * @param number Parsed group number.
 * @return One on insertion, zero without modification for duplicates or invalid numbers.
 */
static inline int group_bits_insert(uint32_t words[4], unsigned number) {
    if (!group_number_valid(number)) {
        return 0;
    }
    GroupBit bit = group_bit(number);
    if (words[bit.word] & bit.mask) {
        return 0;
    }
    words[bit.word] |= bit.mask;
    return 1;
}

#endif
