/**
 * @file group_bits.h
 * @brief Map one-based group numbers to the four words shared by members and ACLs.
 */
#ifndef LINER_GROUP_BITS_H
#define LINER_GROUP_BITS_H

#include <stdint.h>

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

/**
 * @brief Add a distinct group to a parsed set without imposing any ACL syntax.
 * @param[in,out] words Four words in ascending group order.
 * @param number Parsed group number.
 * @return One on insertion, zero without modification for duplicates or invalid numbers.
 */
static inline int group_bits_insert(uint32_t words[4], unsigned number) {
    if (!number || number > 100) {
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
