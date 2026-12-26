#define _POSIX_C_SOURCE 200809L
#include "board_worker.h"
#include "board.h"
#ifndef _WIN32
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#endif

/* Completion notifications wake the socket loop without busy polling. A full
 * pipe already represents pending work; notifications may safely coalesce. */
#ifndef _WIN32
static int completion_pipe[2] = {-1, -1};

void board_completion_close(void) {
    for (unsigned i = 0; i < 2; i++) {
        if (completion_pipe[i] >= 0) {
            close(completion_pipe[i]);
            completion_pipe[i] = -1;
        }
    }
}

int board_completion_open(void) {
    if (pipe(completion_pipe)) {
        return 0;
    }
    for (unsigned i = 0; i < 2; i++) {
        if (fcntl(completion_pipe[i], F_SETFL, O_NONBLOCK) ||
            fcntl(completion_pipe[i], F_SETFD, FD_CLOEXEC)) {
            board_completion_close();
            return 0;
        }
    }
    return 1;
}

int board_completion_fd(void) {
    return completion_pipe[0];
}

void board_completion_notify(void) {
    if (completion_pipe[1] >= 0) {
        int saved = errno;
        char byte = 1;
        ssize_t n;
        do {
            n = write(completion_pipe[1], &byte, 1);
        } while (n < 0 && errno == EINTR);
        errno = saved;
    }
}

void board_completion_drain(void) {
    if (completion_pipe[0] >= 0) {
        char bytes[128];
        while (read(completion_pipe[0], bytes, sizeof(bytes)) > 0) {
            /* The queue holds the results. Bytes here are only wakeups. */
        }
    }
}
#else
/* Windows uses the existing socket loop timeout without a pipe. */
int board_completion_open(void) {
    return 1;
}

void board_completion_close(void) {
}

int board_completion_fd(void) {
    return -1;
}

void board_completion_notify(void) {
}

void board_completion_drain(void) {
}
#endif
