#ifndef LINER_RUNTIME_SOCKET_H
#define LINER_RUNTIME_SOCKET_H

/** @file
 * @brief IPv4 listener setup and nonblocking socket I/O for the runtime.
 *
 * The event loop owns the slots and decides when a descriptor is ready.
 * SSH uses the peer setup but handles channel data through its own transport.
 * RuntimeSocket holds a native handle. Use RUNTIME_SOCKET_INVALID for an
 * empty slot and runtime_socket_close to release a descriptor exactly once.
 */
#include <stddef.h>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET RuntimeSocket; /**< Native Winsock handle. */
/** Invalid Winsock handle. */
#define RUNTIME_SOCKET_INVALID INVALID_SOCKET
/** Release an owned Winsock handle. */
#define runtime_socket_close closesocket
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
typedef int RuntimeSocket; /**< POSIX socket descriptor. */
/** Invalid POSIX descriptor. */
#define RUNTIME_SOCKET_INVALID (-1)
/** Release an owned POSIX descriptor. */
#define runtime_socket_close close
#endif

/** @brief Prepare the runtime process for socket I/O before parsing endpoints.
 * Start Winsock on Windows. On POSIX ignore SIGPIPE for the process lifetime.
 * @return Zero on Winsock startup failure, nonzero otherwise.
 */
int runtime_socket_startup(void);

/** @brief Balance Winsock startup after releasing all sockets. No action on POSIX.
 * @return Nonzero on success.
 */
int runtime_socket_cleanup(void);

/** @brief Parse a numeric IPv4 address and a previously checked host-order port.
 * @param address Numeric IPv4 string, without a port or host name lookup.
 * @param port Host-order port. Zero requests an ephemeral port when binding.
 * @param out Destination, or NULL to validate only. Unchanged on failure.
 * @return Nonzero on success.
 */
int runtime_socket_endpoint(const char *address, unsigned short port, struct sockaddr_in *out);

/** @brief Open a nonblocking listener. Report errors and release partial listeners.
 * @param addr Validated endpoint to bind.
 * @param address Printable address for diagnostics only.
 * @param backlog Queue length passed to listen.
 * @param out Receives the caller-owned socket on success only.
 * @param bound_port Receives the actual host-order port on success only.
 * @retval 0 Both outputs are ready.
 * @retval 1 Setup failed. Neither output was changed.
 */
int runtime_socket_listen(struct sockaddr_in addr, const char *address, int backlog,
                          RuntimeSocket *out, unsigned *bound_port);

/** @brief Accept one peer without changing ownership of the listener.
 * @param listener Borrowed listening socket.
 * @param peer Address storage. Ignore its contents on failure.
 * @return A new caller-owned socket or RUNTIME_SOCKET_INVALID on error.
 * Check runtime_socket_retryable immediately after failure.
 */
RuntimeSocket runtime_socket_accept(RuntimeSocket listener, struct sockaddr_in *peer);

/** @brief Write a numeric IPv4:port label, truncating to the supplied capacity.
 * @param peer Borrowed address from a successful accept.
 * @param out Caller-owned storage, unchanged on address conversion failure.
 * @param capacity Bytes available, including the terminating NUL.
 */
void runtime_socket_format_peer(const struct sockaddr_in *peer, char *out, size_t capacity);

/** @brief Enable nonblocking I/O and disable Nagle's algorithm.
 * @param fd Borrowed socket. The caller closes it even after partial setup.
 * @return Nonzero when both settings succeeded.
 */
int runtime_socket_prepare_peer(RuntimeSocket fd);

/** @brief Inspect the last socket error before any intervening system call.
 * @return Nonzero for interruption or a would-block condition.
 */
int runtime_socket_retryable(void);

/** @brief Attempt one write. The caller advances its queue only by positive progress.
 * @param fd Borrowed socket.
 * @param data Borrowed bytes to send.
 * @param size Requested byte count, from 1 through INT_MAX.
 * @return Bytes sent, zero to retry, or -1 on zero progress or permanent error.
 */
int runtime_socket_write(RuntimeSocket fd, const unsigned char *data, size_t size);
/** @brief Attempt one read without retaining the buffer.
 * @param fd Borrowed socket.
 * @param data Caller-owned receive window.
 * @param size Available bytes, from 1 through INT_MAX.
 * @return Bytes received, zero to retry, or -1 on EOF or permanent error.
 */
int runtime_socket_read(RuntimeSocket fd, unsigned char *data, size_t size);

#endif
