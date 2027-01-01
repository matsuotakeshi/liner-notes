#ifndef TELNET_H
#define TELNET_H
#include <stddef.h>

/** @file
 * @brief Incremental Telnet negotiation, terminal events and data framing.
 */

/** Consume all borrowed bytes before returning nonzero. Zero signals write failure. */
typedef int (*ByteSink)(void *context, const unsigned char *data, size_t size);

/** Results other than protocol or output failure. */
enum {
    TN_NONE = 0,  /**< No application event yet. */
    TN_DATA = 1,  /**< One decoded byte is available. */
    TN_ERASE = 2, /**< Erase character request. */
    TN_KILL = 3   /**< Erase line request. */
};

/** @brief Per-connection decoder state retained across packet boundaries. */
typedef struct {
    unsigned char local[256], /**< Options provided by this server. */
        remote[256];          /**< Options provided by the peer. */
    int state,                /**< Current decoder step. */
        verb,                 /**< Negotiation command awaiting an option. */
        option;               /**< Option under subnegotiation. */
    unsigned char sub[4];     /**< First four unescaped payload bytes for NAWS. */
    size_t sub_size;          /**< Full payload length, including bytes beyond sub. */
    unsigned width,           /**< Latest negotiated column count or zero. */
        height;               /**< Latest negotiated row count or zero. */
    ByteSink write;           /**< Destination for control replies and framed bytes. */
    void *context;            /**< Borrowed callback context. */
} Telnet;

/** @brief Reset state and request the initial options, including server ECHO and peer NAWS.
 * @param t Storage for a new connection.
 * @param write Output callback, also used during initialization.
 * @param context Callback context valid for the connection lifetime.
 * @return Nonzero if all requests were queued. Negotiation still requires peer responses.
 */
int telnet_init(Telnet *t, ByteSink write, void *context);

/** @brief Decode one wire byte and reply to option changes as needed.
 * @param t Connection state. A complete, negotiated NAWS updates both dimensions together.
 * @param byte Next input byte.
 * @param[out] data Written only on TN_DATA. May alias the caller's input byte.
 * @return TN_NONE for control or incomplete input, TN_DATA, TN_ERASE or TN_KILL for an event,
 *         or -1 on protocol, subnegotiation length or output failure.
 */
int telnet_receive(Telnet *t, unsigned char byte, unsigned char *data);

/** @brief Double IAC bytes and apply line framing unless local BINARY is active.
 * @param t Connection with an initialized sink.
 * @param data Application bytes. Keep a CR/LF pair in one call for line framing.
 * @param size Number of bytes to encode.
 * @return Nonzero on success. Earlier chunks may have reached the sink on failure.
 */
int telnet_write(Telnet *t, const unsigned char *data, size_t size);

/** @brief Check whether the peer accepted server echo.
 * @param t Negotiation state.
 * @return Nonzero only after affirmative negotiation while ECHO remains enabled.
 */
int telnet_echo(const Telnet *t);

/** @brief Check readiness for bidirectional binary data.
 * @param t Negotiation state.
 * @return Nonzero only when both local and remote BINARY are active.
 */
int telnet_binary(const Telnet *t);
#endif
