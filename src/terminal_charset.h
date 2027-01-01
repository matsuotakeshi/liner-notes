#ifndef TERMINAL_CHARSET_H
#define TERMINAL_CHARSET_H
#include <stddef.h>

#include "terminal_encoding.h"

/** @file
 * @brief Streaming conversion at the terminal text boundary.
 *
 * Start with zeroed storage for UTF-8. Use the byte and print operations
 * only with a selected legacy codec. The terminal handles UTF-8 directly.
 */

/** @brief Owned converter pair and input state for one connection. */
typedef struct {
    TerminalEncoding encoding; /**< Current codec. */
    void *input,               /**< Legacy to UTF-8 converter when active. */
        *output;               /**< UTF-8 to legacy converter when active. */
    unsigned char pending[3];  /**< Unfinished input character. */
    unsigned used,             /**< Pending bytes collected. */
        needed;                /**< Total bytes expected for this character. */
    int rejected;              /**< Discard the remainder of a rejected input line. */
} TerminalCharset;

/** @brief Look up a configured encoding name independently of local codec support.
 * @param encoding Encoding identifier.
 * @return Static name or NULL for an invalid identifier.
 */
const char *terminal_encoding_name(TerminalEncoding encoding);

/** @brief Match a complete name without opening converters.
 * @param name NUL-terminated setting.
 * @param[out] encoding Selected identifier on success.
 * @return One for a match, zero with the destination unchanged otherwise.
 */
int terminal_encoding_parse(const char *name, TerminalEncoding *encoding);

/** @brief Switch both conversion directions together.
 * @param charset Initialized state. Selecting the current codec keeps pending input.
 * @param encoding Requested identifier.
 * @return One on success. Zero leaves the current codec and partial input intact.
 */
int terminal_charset_set(TerminalCharset *charset, TerminalEncoding encoding);

/** @brief Probe available codecs in setting order using independent converters.
 * @param[out] out Space-separated names or an empty string on failure if capacity permits.
 * @param capacity Output size in bytes including the terminator.
 * @return One for a complete list, zero for insufficient space.
 */
int terminal_charset_list(char *out, size_t capacity);

/** @brief Clear pending bytes and rejection state while retaining the current codec.
 * @param charset Connection state to reset.
 */
void terminal_charset_reset(TerminalCharset *charset);

/** @brief Close active converters and reset to UTF-8.
 * @param charset Connection state to release.
 */
void terminal_charset_close(TerminalCharset *charset);

/** @brief Feed one legacy input byte without substituting invalid input.
 * @param charset Active decoder. Reset it on error before accepting a new line.
 * @param byte Next data byte.
 * @param[out] out Eight-byte buffer. Only a positive return supplies usable bytes.
 * @return UTF-8 byte count, zero for a partial character, or -1 on invalid input.
 */
int terminal_charset_byte(TerminalCharset *charset, unsigned char byte, unsigned char out[8]);

/** @brief Convert one non-ASCII UTF-8 character, substituting a question mark on failure.
 * @param charset Active legacy encoder.
 * @param[in,out] data Cursor advanced past the consumed bytes.
 * @param[in,out] size Remaining byte count, initially positive.
 * @param[out] out Eight-byte buffer for the encoded character.
 * @return Number of output bytes without a terminator.
 */
size_t terminal_charset_print(TerminalCharset *charset, const unsigned char **data, size_t *size,
                              unsigned char out[8]);
#endif
