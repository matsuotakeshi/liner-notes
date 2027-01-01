#ifndef SSH_TRANSPORT_H
#define SSH_TRANSPORT_H
#include <stddef.h>
#include <stdint.h>

/** @file
 * @brief Event-loop transport for the BBS over SSH.
 *
 * A password or a verified key proof still requires a Core decision.
 * Keep the submission context alive for the connection. Only the original
 * connection may receive its result. Without SSH support, creation fails
 * and the channel operations cannot provide a plain transport.
 */

/** Opaque listener state. */
typedef struct LnSshServer LnSshServer;
/** Opaque transport for one connection. */
typedef struct LnSsh LnSsh;

/** @brief Listener settings used during server creation. */
typedef struct {
    const char *bind, /**< Local address. */
        *host_key;    /**< Private key file path. */
    unsigned port,    /**< TCP port. */
        attempts,     /**< Authentication attempt limit. */
        timeout;      /**< Time allowed to open the shell, in seconds. */
    /** Allow public keys alongside password authentication when nonzero. */
    int public_keys;
} LnSshConfig;

/** @brief Submit credentials to the serialized Core worker on the event loop.
 *
 * Copy the borrowed user and proof before returning. For a verified signature
 * key is one and proof is a SHA256 fingerprint in hex. Otherwise key is zero
 * and proof is the password. A nonzero return means submission succeeded.
 */
typedef int (*LnSshAuth)(void *, const char *user, const char *proof, int key);

/** @brief Start a nonblocking listener after validating the host key file and limits.
 * @param c Listener settings, including the authentication timeout in seconds.
 * @return Owned server, or NULL on failure or when SSH is disabled at build time.
 */
LnSshServer *ln_ssh_server(const LnSshConfig *c);

/** @brief Release the listener.
 * @param s Owned server or NULL.
 */
void ln_ssh_server_free(LnSshServer *s);

/** @brief Obtain the descriptor for polling the listener.
 * @param s Server that owns the descriptor.
 * @return Borrowed descriptor or -1 when unavailable.
 */
int ln_ssh_listener(const LnSshServer *s);

/** @brief Attach a nonblocking SSH session to a duplicate of an accepted socket.
 * @param server Listener supplying the transport and authentication policy.
 * @param fd Connected socket retained by the caller even on failure.
 * @param now Start time in monotonic milliseconds.
 * @param auth Submission callback that copies borrowed credentials before returning.
 * @param context Borrowed connection context passed to the callback.
 * @return Owned connection or NULL on failure. Authentication has not yet succeeded.
 */
LnSsh *ln_ssh_accept(LnSshServer *server, int fd, uint64_t now, LnSshAuth auth, void *context);

/** @brief Release the pending message, channel and session. The caller owns the original socket.
 * @param s Owned connection or NULL.
 */
void ln_ssh_free(LnSsh *s);

/** Disposition of one control pass in the event loop. */
typedef enum {
    LN_SSH_CLOSED,       /**< Stop this connection. */
    LN_SSH_DRAINED,      /**< No immediate retry. */
    LN_SSH_MORE_MESSAGES /**< Retry before consuming channel input. */
} LnSshPumpResult;

/** @brief Advance key exchange and process a bounded number of control messages.
 * @param s Live connection.
 * @param now Monotonic milliseconds on the same clock used at acceptance.
 * @retval LN_SSH_CLOSED Stop using this connection.
 * @retval LN_SSH_DRAINED No immediate control retry required. Check readiness separately.
 * @retval LN_SSH_MORE_MESSAGES Hold application input and pump again before consuming it.
 */
LnSshPumpResult ln_ssh_pump(LnSsh *s, uint64_t now);

/** @brief Check the authenticated BBS shell state before channel I/O.
 * @param s Connection to inspect.
 * @return Nonzero for a live authenticated shell. The caller also observes any input hold.
 */
int ln_ssh_ready(const LnSsh *s);

/** @brief Check whether the transport has retained an authentication message.
 * @param s Connection to inspect.
 * @return Nonzero while a submitted request awaits its result.
 */
int ln_ssh_auth_pending(const LnSsh *s);

/** @brief Reply to the pending message and consume it on a live connection.
 * @param s Original connection after the runtime checks the completion identity.
 * @param accepted Nonzero for a Core grant, zero for rejection.
 * @return Nonzero if processing can continue, including after a retryable rejection.
 *         Zero for no pending request, a failed reply or a dead connection.
 */
int ln_ssh_auth_result(LnSsh *s, int accepted);

/** @brief Read available channel data without waiting.
 * @param s Connection with no outstanding input hold.
 * @param buf Destination for up to n bytes.
 * @param n Destination capacity representable as a 32-bit unsigned length.
 * @return Bytes received, zero for no progress, or a negative value for EOF or error.
 */
int ln_ssh_read(LnSsh *s, void *buf, size_t n);

/** @brief Queue a bounded prefix subject to transport and channel backpressure.
 * @param s Connection to write to.
 * @param buf Source bytes. The caller keeps the unsent suffix.
 * @param n Available byte count.
 * @return Bytes accepted, zero for no progress, or a negative value on error.
 */
int ln_ssh_write(LnSsh *s, const void *buf, size_t n);

/** @brief Check for transport output waiting on the socket.
 * @param s Connection to inspect.
 * @return Nonzero if polling should include write readiness.
 */
int ln_ssh_wants_write(const LnSsh *s);

/** @brief Consume the latest pending terminal size.
 * @param s Connection to inspect.
 * @param[out] w Column count on success.
 * @param[out] h Row count on success.
 * @return One when both outputs were written, zero when both remain unchanged.
 */
int ln_ssh_dimensions(LnSsh *s, unsigned *w, unsigned *h);
#endif
