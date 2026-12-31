#ifndef LINER_TERMINAL_PAGER_H
#define LINER_TERMINAL_PAGER_H

/** @file
 * @brief Cell estimates, line wrapping and paging of authorized terminal output.
 *
 * Inputs are borrowed for one call. Layout is independent of the process locale.
 * Byte counts and cell estimates are distinct. These helpers do not validate
 * user input, grant access, clear secrets or commit a reading position.
 */
#include <stddef.h>

/** Dimensions used after applying per-axis defaults. */
typedef struct {
    unsigned columns; /**< Width in terminal cells. */
    unsigned rows;    /**< Height in terminal rows. */
} TerminalDimensions;

/** @brief Normalize each axis independently.
 * @param[in] columns Reported terminal width.
 * @param[in] rows Reported terminal height.
 * @return Valid axes unchanged, otherwise 80 columns or 24 rows respectively.
 */
TerminalDimensions terminal_dimensions(unsigned columns, unsigned rows);

/** @brief Measure a line, skipping SGR sequences with digits, semicolons and colons.
 * @param[in] text NUL-terminated layout string.
 * @return Estimated cells, counting supported combining marks as zero.
 */
unsigned terminal_text_width(const char *text);

/** @brief Measure the first structurally complete UTF-8 sequence.
 * @param[in] p Bytes of the next character.
 * @param[in] available Number of readable bytes.
 * @param[out] bytes Sequence length, or one for an invalid or short sequence.
 * @return Estimated cells, or one for a broken sequence including an empty span.
 * @warning The fallback length does not imply that a byte is available.
 */
unsigned terminal_cell_width(const unsigned char *p, size_t available, size_t *bytes);

/** @brief Fit a plain field without seeking word breaks or interpreting escapes.
 * @param[in] text Field bytes, no terminator required.
 * @param[in] length Byte count.
 * @param[in] width Maximum cell count.
 * @return Length in bytes of the fitting prefix, including trailing zero-width marks.
 */
size_t terminal_cells_prefix(const char *text, size_t length, unsigned width);

/** @brief Fit a menu line, preferring a break before a run of spaces.
 * @param[in] text Rendered menu bytes, no terminator required.
 * @param[in] length Byte count.
 * @param[in] width Maximum cell count.
 * @return Prefix length in bytes, possibly zero. Complete menu controls ending
 * in m, J, H or K with numeric and semicolon parameters consume no cells.
 */
size_t terminal_wrap_prefix(const char *text, size_t length, unsigned width);

/** @brief Format one page with CRLF line endings, leaving room for the caller's prompts.
 * @param[in] text Already authorized, formatted, NUL-terminated response.
 * @param[in,out] offset Byte position in this response, initially zero or a previous
 * continuation. A soft wrap does not consume the next character.
 * @param[in] columns Reported width. One column is reserved after normalization.
 * @param[in] rows Reported height. Three rows are reserved after normalization.
 * @param[out] out Destination separate from the source.
 * @param[in] capacity Writable bytes including NUL.
 * @return Zero when complete, one when input remains. Below five bytes, returns
 * -1 without advancing the offset and clears the first byte if capacity permits.
 */
int terminal_pager_render(const char *text, size_t *offset, unsigned columns, unsigned rows,
                          char *out, size_t capacity);

/** @brief Classify a legacy RTBBS response for presentation only.
 * @param[in] text NUL-terminated response before display formatting.
 * @return One for a pageable response prefix, zero otherwise.
 */
int terminal_pager_response(const char *text);

#endif
