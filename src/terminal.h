#ifndef TERMINAL_H
#define TERMINAL_H
#include "telnet.h"
#include "terminal_charset.h"
#include "app_limits.h"

/** @file
 * @brief Terminal framing and interactive editing on the event loop.
 */

/** Input and output framing selected for one connection. */
typedef enum {
    TERMINAL_RAW,    /**< LF-framed commands without local line editing. */
    TERMINAL_TELNET, /**< Negotiate Telnet options and decode wire controls. */
    TERMINAL_PLAIN   /**< Plain stream, including SSH channel data. No COM driver. */
} TerminalMode;

/** @brief Decoder and output state owned by a single connection. */
typedef struct {
    TerminalMode mode;             /**< Transport framing. */
    Telnet telnet;                 /**< Negotiation state in Telnet mode. */
    ByteSink write;                /**< Output callback. */
    void *context;                 /**< Borrowed sink context. */
    char line[INPUT_LINE_MAX + 2]; /**< Data, optional raw CR and space for a terminator. */
    size_t size;                   /**< Number of buffered bytes. */
    int after_cr,                  /**< Check the next byte for a CR suffix. */
        escape,                    /**< Input escape sequence state. */
        binary,                    /**< Binary transfer mode. */
        uppercase,                 /**< Fold command letters outside secret input. */
        keys;                      /**< Accept individual keys. */
    unsigned char key;             /**< Last key reported. */
    unsigned escape_size;          /**< Length tracked while parsing escape input. */
    int text_encoding;             /**< Enable the selected text codec when applicable. */
    TerminalCharset charset;       /**< Converter state for this connection. */
} Terminal;

/** @brief Initialize a fresh terminal and start negotiation for Telnet.
 * @param t New storage. Dispose a previously active terminal before reuse.
 * @param mode Transport framing.
 * @param write Sink that consumes borrowed bytes during the callback.
 * @param context Borrowed context retained for subsequent writes.
 * @return Nonzero on success or zero if negotiation output failed.
 */
int terminal_init(Terminal *t, TerminalMode mode, ByteSink write, void *context);

/** @brief Apply transport framing without text conversion.
 * @param t Terminal whose binary readiness is checked during transfers.
 * @param data Bytes to frame.
 * @param size Byte count.
 * @return Nonzero on success or zero on a readiness or output failure.
 */
int terminal_write(Terminal *t, const unsigned char *data, size_t size);

/** @brief Convert display text before framing when a legacy codec is active.
 * @param t Terminal. Binary mode bypasses conversion.
 * @param data UTF-8 text with complete characters, or opaque bytes when bypassed.
 * @param size Input byte count.
 * @return Nonzero on success. A failed write may follow successful chunks.
 */
int terminal_write_text(Terminal *t, const unsigned char *data, size_t size);

/** @brief Enable or bypass conversion, clearing the current line on a change.
 * @param t Terminal retaining its selected codec.
 * @param enabled One to enable conversion, zero to bypass it.
 */
void terminal_set_text_encoding(Terminal *t, int enabled);

/** @brief Unnormalized dimensions from Telnet NAWS. SSH sizes arrive through the PTY channel. */
typedef struct {
    unsigned columns, /**< Raw column count. */
        rows;         /**< Raw row count. */
} TerminalWindow;

/** @brief Snapshot dimensions for comparison before and after decoding a byte.
 * @param t Connection terminal.
 * @return Current raw NAWS values or zeros outside Telnet mode.
 */
static inline TerminalWindow terminal_window(const Terminal *t) {
    if (t->mode != TERMINAL_TELNET) {
        return (TerminalWindow){0};
    }
    return (TerminalWindow){t->telnet.width, t->telnet.height};
}

/** @brief Check echo negotiation after decoding and when entering a secret prompt.
 * @param t Connection terminal.
 * @return Nonzero outside Telnet or after the peer accepts server echo.
 */
int terminal_secret_ready(const Terminal *t);

/** @brief Check transport readiness independently of the current application mode.
 * @param t Connection terminal.
 * @return Nonzero outside Telnet or when both directions have negotiated BINARY.
 */
int terminal_binary_ready(const Terminal *t);

/** @brief Clear line and escape state on a transfer mode change.
 * @param t Terminal retaining a pending CR suffix on entry only.
 * @param enabled One to enter binary mode, zero to leave it.
 */
void terminal_set_binary(Terminal *t, int enabled);

/** @brief Decode a transfer byte without echo or editing.
 * @param t Terminal in binary mode.
 * @param byte Next wire byte.
 * @param[out] out Payload byte only on a return of one.
 * @return One for data, zero for controls or a pending CR suffix, -1 on failure.
 */
int terminal_binary_receive(Terminal *t, unsigned char byte, unsigned char *out);

/** @brief Decode one byte. Process each positive result and clear the line before further input.
 * @param t Terminal holding line, key and negotiation state across reads.
 * @param byte Next wire byte.
 * @param secret Secret prompt state sampled for every byte, including within one packet.
 * @return TERMINAL_LINE, TERMINAL_KEY or TERMINAL_ENCODING_ERROR for a completed event,
 *         zero for no event or -1 on fatal input or output failure.
 */
int terminal_receive(Terminal *t, unsigned char byte, int secret);

/** @brief Stop at the first character or event in non-secret input.
 *
 * Discard the entire buffer after a nonnegative return and clear the line on interruption.
 * Never use this operation for command parsing or password input.
 * @param t Terminal monitoring an interruptible operation.
 * @param data Buffered input.
 * @param size Number of available bytes.
 * @return One on interruption, zero for control or incomplete input, -1 on failure.
 */
int terminal_receive_interrupt(Terminal *t, const unsigned char *data, size_t size);

/** Positive results from interactive input. */
enum {
    TERMINAL_LINE = 1,          /**< A complete line is available. */
    TERMINAL_KEY = 2,           /**< A single key is available. */
    TERMINAL_ENCODING_ERROR = 3 /**< Discarded line. Ask for fresh input. */
};

/** @brief Wipe line storage and reset the partial character and rejection state.
 * @param t Terminal retaining its codec and transport state.
 */
void terminal_clear(Terminal *t);

/** @brief Close the converters and wipe terminal storage.
 * @param t Initialized terminal. The caller still owns the sink context.
 */
void terminal_dispose(Terminal *t);
#endif
