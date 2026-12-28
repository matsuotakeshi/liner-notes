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
typedef SOCKET RuntimeSocket;
#define RUNTIME_SOCKET_INVALID INVALID_SOCKET
#define runtime_socket_close closesocket
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
typedef int RuntimeSocket;
#define RUNTIME_SOCKET_INVALID (-1)
#define runtime_socket_close close
#endif

/** Prepare the runtime process for socket I/O before parsing endpoints.
 * Start Winsock on Windows. On POSIX ignore SIGPIPE for the process lifetime.
 * @return Zero on Winsock startup failure, nonzero otherwise.
 */
int runtime_socket_startup(void);

/** Balance Winsock startup after releasing all sockets. No action on POSIX.
 * @return Nonzero on success.
 */
int runtime_socket_cleanup(void);

/** Parse a numeric IPv4 address and a previously checked host-order port.
 * Return nonzero on success. Pass NULL for out to validate an SSH bind only.
 */
int runtime_socket_endpoint(const char *address, unsigned short port, struct sockaddr_in *out);

/** Open a listener for an already validated endpoint. On success return zero,
 * transfer ownership to the caller and report the actual port. On failure
 * report the OS error, close any partial listener and leave outputs unchanged.
 */
int runtime_socket_listen(struct sockaddr_in addr, const char *address, int backlog,
                          RuntimeSocket *out, unsigned *bound_port);

/** Accept one peer. The caller owns the returned socket unless it is
 * RUNTIME_SOCKET_INVALID, in which case the peer address must be ignored.
 */
RuntimeSocket runtime_socket_accept(RuntimeSocket listener, struct sockaddr_in *peer);

/** Write the numeric IPv4:port label. Leave out untouched on address conversion failure. */
void runtime_socket_format_peer(const struct sockaddr_in *peer, char *out, size_t capacity);

/** Prepare a borrowed accepted socket. Return nonzero on success.
 * The caller closes it if setup fails, even after partial configuration.
 */
int runtime_socket_prepare_peer(RuntimeSocket fd);

/** Check the last socket error immediately after a failed poll or transfer. */
int runtime_socket_retryable(void);

/** Exchange at most one bounded buffer (size <= INT_MAX). Return positive
 * progress, zero to retry, or -1 for EOF or a permanent error. The caller
 * retains both the descriptor and buffer. Never consume queued bytes here.
 */
int runtime_socket_write(RuntimeSocket fd, const unsigned char *data, size_t size);
/** Same progress contract as runtime_socket_write. Read into the supplied window. */
int runtime_socket_read(RuntimeSocket fd, unsigned char *data, size_t size);

#endif
