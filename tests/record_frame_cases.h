#ifndef LINER_TEST_RECORD_FRAME_CASES_H
#define LINER_TEST_RECORD_FRAME_CASES_H

#include <stddef.h>
#include <stdint.h>

/* Wire sizes, including checksum. Zero denotes rejection by the framing layer,
 * before content validation. Both readers must satisfy these independent values. */
static const struct {
    uint32_t body;
    size_t article_fixed;
    size_t article_compact;
    size_t draft_fixed;
    size_t draft_compact;
} frame_cases[] = {
    {0, 1168, 144, 1152, 128},
    {1, 1168, 145, 1152, 128},
    /* Small drafts pad up to 128 bytes. */
    {12, 1168, 156, 1152, 128},
    {13, 1168, 157, 1152, 129},
    /* End of the fixed body area. */
    {1024, 1168, 1168, 1152, 1140},
    {1025, 0, 1169, 0, 1141},
    /* Compact limit and corrupt lengths. */
    {262144, 0, 262288, 0, 262260},
    {262145, 0, 0, 0, 0},
    {UINT32_MAX, 0, 0, 0, 0},
};

#endif
