/**
 * @file terminal_cells.h
 * @brief Locale-independent cell estimates for editing and display.
 */
#ifndef LN_TERMINAL_CELLS_H
#define LN_TERMINAL_CELLS_H

/** Approximate the erase width of one code point, never an entire grapheme. */
static inline unsigned terminal_erase_width(unsigned cp) {
    if (cp < 0x1100) {
        return 1;
    }
    if (cp <= 0x115f || (cp >= 0x2e80 && cp <= 0xa4cf) || (cp >= 0xac00 && cp <= 0xd7a3) ||
        (cp >= 0xf900 && cp <= 0xfaff) || (cp >= 0xfe10 && cp <= 0xfe6f) ||
        (cp >= 0xff01 && cp <= 0xff60) || (cp >= 0x1f300 && cp <= 0x1faff) || cp >= 0x20000) {
        return 2;
    }
    return 1;
}

/** Layout additionally handles zero-width marks and a broader set of wide symbols. */
static inline unsigned terminal_layout_width(unsigned cp) {
    if ((cp >= 0x300 && cp <= 0x36f) || cp == 0x3099 || cp == 0x309a ||
        (cp >= 0xfe00 && cp <= 0xfe0f) || cp == 0x200d) {
        return 0;
    }
    if (cp == 0x2329 || cp == 0x232a || (cp >= 0xffe0 && cp <= 0xffe6) || cp >= 0x1f300) {
        return 2;
    }
    return terminal_erase_width(cp);
}

#endif
