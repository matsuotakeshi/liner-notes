/**
 * @file terminal_limits.h
 * @brief Shared limits for screen reports, preferences and Door PTYs.
 */
#ifndef LN_TERMINAL_LIMITS_H
#define LN_TERMINAL_LIMITS_H

/** Return whether a reported column count can be used unchanged. */
static inline int terminal_columns_valid(unsigned columns) {
    return columns >= 20 && columns <= 240;
}

/** Return whether a reported row count can be used unchanged. */
static inline int terminal_rows_valid(unsigned rows) {
    return rows >= 5 && rows <= 100;
}

/** Reject an invalid pair before applying or persisting either value. */
static inline int terminal_size_valid(unsigned columns, unsigned rows) {
    return terminal_columns_valid(columns) && terminal_rows_valid(rows);
}

#endif
