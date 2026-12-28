#define _POSIX_C_SOURCE 200809L
/** @file
 * @brief OS-specific IPv4 socket operations without connection or session state.
 */
#include "runtime_socket.h"
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
typedef int RuntimeAddressLength;
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/tcp.h>
#include <signal.h>
typedef socklen_t RuntimeAddressLength;
#endif

int runtime_socket_startup(void) {
#ifdef _WIN32
    WSADATA data;
    return WSAStartup(MAKEWORD(2, 2), &data) == 0;
#else
    signal(SIGPIPE, SIG_IGN);
    return 1;
#endif
}

int runtime_socket_cleanup(void) {
#ifdef _WIN32
    return WSACleanup() == 0;
#else
    return 1;
#endif
}

int runtime_socket_endpoint(const char *address, unsigned short port, struct sockaddr_in *out) {
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    if (inet_pton(AF_INET, address, &addr.sin_addr) != 1) {
        return 0;
    }
    if (out) {
        addr.sin_port = htons(port);
        *out = addr;
    }
    return 1;
}

int runtime_socket_retryable(void) {
#ifdef _WIN32
    int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINTR;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
#endif
}

static int nonblock(RuntimeSocket s) {
#ifdef _WIN32
    u_long one = 1;
    return ioctlsocket(s, FIONBIO, &one);
#else
    int flags = fcntl(s, F_GETFL);
    if (flags < 0 || fcntl(s, F_SETFD, FD_CLOEXEC) < 0) {
        return -1;
    }
    return fcntl(s, F_SETFL, flags | O_NONBLOCK);
#endif
}

/** Capture the OS error before closing a partially configured listener. */
static int listener_error(RuntimeSocket listener, const char *operation, const char *address,
                          unsigned port) {
#ifdef _WIN32
    int error = WSAGetLastError();
    fprintf(stderr, "listen setup failed: %s %s:%u: Winsock error %d\n", operation, address, port,
            error);
#else
    int error = errno;
    fprintf(stderr, "listen setup failed: %s %s:%u: %s (errno=%d)\n", operation, address, port,
            strerror(error), error);
#endif
    if (listener != RUNTIME_SOCKET_INVALID) {
        runtime_socket_close(listener);
    }
    return 1;
}

int runtime_socket_listen(struct sockaddr_in addr, const char *bind_address, int backlog,
                          RuntimeSocket *out, unsigned *bound_port) {
    RuntimeSocket listener = socket(AF_INET, SOCK_STREAM, 0);
    unsigned requested_port = (unsigned)ntohs(addr.sin_port);
    if (listener == RUNTIME_SOCKET_INVALID) {
        return listener_error(listener, "socket", bind_address, requested_port);
    }
#ifndef _WIN32
    /* Rebind after our closed connections enter TIME_WAIT. Do not use
     * SO_REUSEPORT: a second live server must still fail to bind. Winsock's
     * SO_REUSEADDR has different exclusivity semantics, so leave it unchanged. */
    int reuse_address = 1;
    if (setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuse_address, sizeof(reuse_address))) {
        return listener_error(listener, "setsockopt(SO_REUSEADDR)", bind_address, requested_port);
    }
#endif
    if (nonblock(listener)) {
        return listener_error(listener, "nonblock", bind_address, requested_port);
    }
    if (bind(listener, (struct sockaddr *)&addr, sizeof(addr))) {
        return listener_error(listener, "bind", bind_address, requested_port);
    }
    if (listen(listener, backlog)) {
        return listener_error(listener, "listen", bind_address, requested_port);
    }
    RuntimeAddressLength addrlen = sizeof(addr);
    if (getsockname(listener, (struct sockaddr *)&addr, &addrlen)) {
        return listener_error(listener, "getsockname", bind_address, requested_port);
    }
    *bound_port = (unsigned)ntohs(addr.sin_port);
    *out = listener;
    return 0;
}

RuntimeSocket runtime_socket_accept(RuntimeSocket listener, struct sockaddr_in *peer) {
    RuntimeAddressLength size = sizeof(*peer);
    return accept(listener, (struct sockaddr *)peer, &size);
}

void runtime_socket_format_peer(const struct sockaddr_in *peer, char *out, size_t capacity) {
    char address[48];
    if (inet_ntop(AF_INET, &peer->sin_addr, address, sizeof(address))) {
        snprintf(out, capacity, "%s:%u", address, (unsigned)ntohs(peer->sin_port));
    }
}

int runtime_socket_prepare_peer(RuntimeSocket fd) {
    if (nonblock(fd)) {
        return 0;
    }
    /* Interactive commands and connector receipts must not wait for a delayed ACK. */
    int no_delay = 1;
    return !setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&no_delay, sizeof(no_delay));
}

/* Match the SSH channel contract: zero means try later, negative means
 * disconnect. A zero from the socket itself means EOF, never a retry. */
static int plain_progress(int count) {
    if (count > 0) {
        return count;
    }
    return count < 0 && runtime_socket_retryable() ? 0 : -1;
}

int runtime_socket_write(RuntimeSocket fd, const unsigned char *data, size_t size) {
    return plain_progress((int)send(fd, (const char *)data, (int)size, 0));
}

int runtime_socket_read(RuntimeSocket fd, unsigned char *data, size_t size) {
    return plain_progress((int)recv(fd, (char *)data, (int)size, 0));
}
