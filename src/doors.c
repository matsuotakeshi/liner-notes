#define _DEFAULT_SOURCE
#define _XOPEN_SOURCE 700
#if defined(__OpenBSD__) && !defined(_BSD_SOURCE)
#define _BSD_SOURCE 1
#endif
#ifdef __FreeBSD__
#define __BSD_VISIBLE 1
#endif
#ifdef __sun
#define __EXTENSIONS__ 1
#endif
#include "doors.h"
#include "terminal_limits.h"
#include "door_lock.h"
#include "door_core.h"
#include "door_config.h"
#include "door_protocol.h"
#include "door_diagnostics.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#ifndef _WIN32
#include <unistd.h>
#include <strings.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#ifdef __FreeBSD__
#include <libutil.h>
#elif defined(__OpenBSD__)
#include <util.h>
#elif !defined(__sun)
#include <pty.h>
#endif
/* Solaris 11.4 declares openpty/login_tty in <termios.h>, in libc. */
static DoorCatalog catalog;
struct Door {
    pid_t pid;
    int fd, exited, after_cr, lock, remote;
    char run[1200];
    uint64_t until, stop_until;
    unsigned char input[8192];
    size_t used;
    size_t selector_matched;
    int terminal_select;
    struct Door *next;
};
#include "door_isolation.inc"
static uint64_t door_clock(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}
/* Keep the slot until the leader AND its process group have gone. */
static Door *reaping;
static void door_clean(Door *d) {
    if (*d->run) {
        char path[1240];
        snprintf(path, sizeof(path), "%s/DORINFO1.DEF", d->run);
        unlink(path);
        rmdir(d->run);
    }
    if (d->lock >= 0)
        door_lock_release(d->lock);
    if (d->remote >= 0)
        close(d->remote);
    free(d);
}
int doors_pending(void) {
    return reaping != NULL;
}
void doors_reap(void) {
    door_lock_reap();
    Door **link = &reaping;
    while (*link) {
        Door *d = *link;
        int status;
        if (d->remote >= 0) {
            if (isolated_done(d)) {
                *link = d->next;
                door_clean(d);
            } else
                link = &d->next;
            continue;
        }
        if (door_clock() >= d->stop_until) {
            kill(-d->pid, SIGKILL);
            if (!d->exited)
                kill(d->pid, SIGKILL);
        }
        if (!d->exited) {
            pid_t p = waitpid(d->pid, &status, WNOHANG);
            if (p == d->pid || (p < 0 && errno == ECHILD))
                d->exited = 1;
        }
        if (d->exited && kill(-d->pid, 0) < 0 && errno == ESRCH) {
            *link = d->next;
            door_clean(d);
        } else
            link = &d->next;
    }
}
/* Slot locks are shared by all runtimes using this same working directory.
 * Never unlink a lock inode: another process may already have opened it. */
static int door_slot(Door *d, const DoorSpec *g, unsigned *node) {
    for (unsigned n = 1; n <= g->slots; n++) {
        char path[1100];
        struct stat st;
        snprintf(path, sizeof(path), "%s/.liner-door-slot-%u", g->dir, n);
        int fd = open(path, O_RDWR | O_CREAT | O_NOFOLLOW, 0600);
        if (fd < 0)
            return 0;
        if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_uid != geteuid() ||
            (st.st_mode & 077) || st.st_nlink != 1) {
            close(fd);
            errno = EPERM;
            return 0;
        }
        int lease = door_lock_acquire(fd);
        if (lease >= 0) {
            if (lease != fd)
                close(fd);
            d->lock = lease;
            *node = n;
            return 1;
        }
        int e = errno;
        close(fd);
        if (e != EWOULDBLOCK && e != EAGAIN)
            return 0;
    }
    errno = EBUSY;
    return 0;
}
static int door_drop(Door *d, const DoorSpec *g, uint32_t user, unsigned level) {
    snprintf(d->run, sizeof(d->run), "%s/.liner-door-run-XXXXXX", g->dir);
    if (!mkdtemp(d->run)) {
        d->run[0] = 0;
        return 0;
    }
    char path[1240];
    snprintf(path, sizeof(path), "%s/DORINFO1.DEF", d->run);
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0)
        return 0;
    FILE *f = fdopen(fd, "w");
    if (!f) {
        close(fd);
        return 0;
    }
    /* ASCII permanent identity, not a truncated handle or private real name.
     * COM0 selects local stdio for native OpenDoors; no modem is emulated. */
    int ok =
        fprintf(
            f,
            "Liner notes\r\nSYSOP\r\n\r\nCOM0\r\n0 BAUD,N,8,1\r\n0\r\nLN%09u\r\n\r\n\r\n1\r\n%u\r\n%u\r\n",
            user, level, (g->seconds + 59) / 60) > 0;
    if (fclose(f))
        ok = 0;
    return ok;
}
/* A Door may tighten the limits the service inherited, never raise them. */
static int door_limit(int resource, rlim_t soft, rlim_t hard) {
    struct rlimit limit;
    if (getrlimit(resource, &limit) < 0)
        return 0;
    if (limit.rlim_cur == RLIM_INFINITY || limit.rlim_cur > soft)
        limit.rlim_cur = soft;
    if (limit.rlim_max == RLIM_INFINITY || limit.rlim_max > hard)
        limit.rlim_max = hard;
    return setrlimit(resource, &limit) == 0;
}
static int door_paths_valid(void *context, const DoorSpec *game) {
    struct stat st;
    (void)context;
    if (game->route == DOOR_ROUTE_AREAPC88 || isolation_enabled())
        return 1; /* The launcher validates private game paths. */
    return !stat(game->exe, &st) && S_ISREG(st.st_mode) && !access(game->exe, X_OK) &&
           !stat(game->dir, &st) && S_ISDIR(st.st_mode);
}
int doors_config(const char *path) {
    return door_config_load(&catalog, path, door_paths_valid, NULL);
}
void doors_listing(unsigned level, DoorListing *listing) {
    door_core_list(&catalog, level, listing);
}
void doors_list(unsigned level, char *out, size_t size) {
    DoorListing listing;
    doors_listing(level, &listing);
    door_protocol_list(&listing, out, size);
}
/* Prepare the environment before fork. The child inherits only the PTY
 * and the slot lock across exec. It must never return to the session loop. */
static pid_t spawn_local_door(const DoorSpec *g, int slave, int lock, char **env) {
    char *argv[] = {(char *)g->exe, NULL};
    long maxfd = sysconf(_SC_OPEN_MAX);
    if (maxfd < 0) {
        maxfd = 65536;
    }
    pid_t pid = fork();
    if (pid != 0) {
        return pid;
    }
#ifdef __sun
    /* login_tty establishes the controlling STREAMS terminal and stdio. */
    if (login_tty(slave)) {
        _exit(126);
    }
#else
    if (setsid() < 0 || ioctl(slave, TIOCSCTTY, 0) < 0 || dup2(slave, STDIN_FILENO) < 0 ||
        dup2(slave, STDOUT_FILENO) < 0 || dup2(slave, STDERR_FILENO) < 0) {
        _exit(126);
    }
#endif
    /* Inherit only the slot lock, so a surviving child still owns its slot. */
    for (int fd = 3; fd < maxfd; fd++) {
        if (fd != lock) {
            close(fd);
        }
    }
    signal(SIGTERM, SIG_DFL);
    signal(SIGINT, SIG_DFL);
    signal(SIGHUP, SIG_DFL);
    signal(SIGPIPE, SIG_DFL);
    if (!door_limit(RLIMIT_CPU, g->seconds, g->seconds + 1) || !door_limit(RLIMIT_NOFILE, 64, 64) ||
        !door_limit(RLIMIT_CORE, 0, 0)) {
        _exit(126);
    }
    if (chdir(g->dir)) {
        _exit(126);
    }
    execve(g->exe, argv, env);
    _exit(127);
}

static Door *start_local_door(const DoorSpec *g, unsigned level, uint32_t user, const char *name,
                              unsigned columns, unsigned rows, uint64_t now, int select_terminal,
                              DoorRequestError *error) {
    Door *d = calloc(1, sizeof(*d));
    if (!d) {
        return NULL;
    }
    d->terminal_select = select_terminal;
    d->lock = -1;
    d->fd = -1;
    d->remote = -1;
    unsigned node = 0;
    if (g->slots && !door_slot(d, g, &node)) {
        if (errno == EBUSY) {
            *error = DOOR_REQUEST_FULL;
        }
        door_clean(d);
        return NULL;
    }
    if (g->drop && !door_drop(d, g, user, level)) {
        door_clean(d);
        return NULL;
    }
    int master, slave;
    struct winsize ws = {0};
    ws.ws_col = (unsigned short)columns;
    ws.ws_row = (unsigned short)rows;
    if (openpty(&master, &slave, NULL, NULL, &ws)) {
        door_clean(d);
        return NULL;
    }
    char idenv[64], nameenv[96], cols[32], lines[32], home[1100], nodeenv[48], dropenv[1240],
        gameenv[48];
    snprintf(idenv, sizeof(idenv), "LINER_USER_ID=%u", user);
    snprintf(nameenv, sizeof(nameenv), "LINER_USER=%s", name);
    snprintf(cols, sizeof(cols), "COLUMNS=%u", columns);
    snprintf(lines, sizeof(lines), "LINES=%u", rows);
    snprintf(home, sizeof(home), "HOME=%s", g->dir);
    snprintf(nodeenv, sizeof(nodeenv), "LINER_DOOR_NODE=%u", node);
    snprintf(dropenv, sizeof(dropenv), "LINER_DOOR_DROP_DIR=%s", d->run);
    snprintf(gameenv, sizeof(gameenv), "LINER_DOOR_ID=%u", g->id);
    char *env[] = {"PATH=/usr/local/bin:/usr/bin:/bin",
                   "TERM=xterm",
                   "LANG=C.UTF-8",
                   idenv,
                   nameenv,
                   cols,
                   lines,
                   home,
                   nodeenv,
                   dropenv,
                   gameenv,
                   NULL};
    pid_t pid = spawn_local_door(g, slave, d->lock, env);
    close(slave);
    if (pid < 0) {
        close(master);
        door_clean(d);
        return NULL;
    }
    d->pid = pid;
    d->fd = master;
    d->until = now + (uint64_t)g->seconds * 1000;
    if (fcntl(master, F_SETFL, O_NONBLOCK)) {
        door_stop(d);
        return NULL;
    }
    return d;
}

Door *door_start(unsigned id, unsigned level, uint32_t user, const char *name, unsigned columns,
                 unsigned rows, uint64_t now, unsigned long session, uint32_t epoch,
                 int terminal_select, DoorRequestError *error) {
    *error = DOOR_REQUEST_START_FAILED;
    if (!user || geteuid() == 0) {
        door_launch_diagnostic("identity", 0);
        *error = DOOR_REQUEST_DENIED;
        return NULL;
    }
    doors_reap();
    errno = 0;
    const DoorSpec *g = door_core_find(&catalog, id);
    if (!g || level < g->level) {
        door_launch_diagnostic("catalog-permission", 0);
        *error = g ? DOOR_REQUEST_DENIED : DOOR_REQUEST_UNKNOWN;
        return NULL;
    }
    if (g->route == DOOR_ROUTE_AREAPC88 && (!area_enabled() || !strcasecmp(name, "guest"))) {
        *error = DOOR_REQUEST_DENIED;
        return NULL;
    }
    int select_terminal = terminal_select && id == DOOR_AREAPC88_ID;
    if (g->route == DOOR_ROUTE_AREAPC88 || isolation_enabled()) {
        Door *door = isolated_start(g, level, user, name, columns, rows, now, session, epoch);
        if (!door && errno == EBUSY) {
            *error = DOOR_REQUEST_FULL;
        }
        if (door) {
            door->terminal_select = select_terminal;
        }
        return door;
    }
    return start_local_door(g, level, user, name, columns, rows, now, select_terminal, error);
}

int door_room(Door *d) {
    return d->used < sizeof(d->input);
}
int door_resize(Door *d, unsigned columns, unsigned rows) {
    /* Match session_dimensions(); do not introduce a game-specific limit. */
    if (!d || !terminal_size_valid(columns, rows)) {
        return 0;
    }
    struct winsize current = {0};
    if (ioctl(d->fd, TIOCGWINSZ, &current))
        return 0;
    if (current.ws_col == columns && current.ws_row == rows)
        return 1;
    current.ws_col = (unsigned short)columns;
    current.ws_row = (unsigned short)rows;
    return ioctl(d->fd, TIOCSWINSZ, &current) == 0;
}
int door_input(Door *d, unsigned char c) {
    if (d->after_cr) {
        d->after_cr = 0;
        if (c == '\n' || c == 0)
            return 1;
    }
    if (!door_room(d))
        return 0;
    d->terminal_select = 0;
    d->after_cr = c == '\r';
    d->input[d->used++] = c;
    return 1;
}
int door_pump(Door *d, int (*write_bytes)(void *, const unsigned char *, size_t), void *context,
              uint64_t now) {
    if (now >= d->until)
        return -1;
    if (d->used) {
        ssize_t n = write(d->fd, d->input, d->used);
        if (n > 0) {
            memmove(d->input, d->input + n, d->used - (size_t)n);
            d->used -= (size_t)n;
        } else if (n < 0 && errno != EAGAIN && errno != EINTR && errno != EIO)
            return -1;
    }
    unsigned char buffer[4096];
    ssize_t n = read(d->fd, buffer, sizeof(buffer));
    if (n > 0) {
        if (d->terminal_select) {
            int selector = door_protocol_area_selector(buffer, (size_t)n, &d->selector_matched);
            if (selector) {
                d->terminal_select = 0;
            }
            if (selector > 0) {
                /* The selector has enabled raw input. Queue the choice without
                 * changing CR/LF handling for the caller's next keystroke. */
                d->input[d->used++] = '\r';
            }
        }
        if (!write_bytes(context, buffer, (size_t)n))
            return -1;
        return 0;
    }
    if (n < 0 && errno != EAGAIN && errno != EINTR && errno != EIO)
        return -1;
    if (d->remote >= 0)
        return isolated_done(d) ? 1 : 0;
    int status;
    pid_t p = waitpid(d->pid, &status, WNOHANG);
    if (p == d->pid || (p < 0 && errno == ECHILD)) {
        d->exited = 1;
        return 1;
    }
    return 0;
}
void door_stop(Door *d) {
    if (!d)
        return;
    if (d->remote >= 0) {
#if defined(__linux__) || defined(__FreeBSD__)
        shutdown(d->remote, SHUT_WR);
#endif
        close(d->fd);
        d->fd = -1;
        d->next = reaping;
        reaping = d;
        doors_reap();
        return;
    }
    /* Let terminal-aware games save/clear their own semaphores on hangup.
     * The main event loop never blocks; ignored hangups get a bounded grace. */
    d->stop_until = door_clock() + 250;
    kill(-d->pid, SIGHUP);
    if (!d->exited)
        kill(d->pid, SIGHUP);
    close(d->fd);
    d->fd = -1;
    d->next = reaping;
    reaping = d;
    doors_reap();
}
#else
int doors_isolation_config(const char *p) {
    (void)p;
    return 0;
}
int doors_areapc88_config(const char *p) {
    (void)p;
    return 0;
}
int doors_config(const char *p) {
    return !p;
}
void doors_list(unsigned l, char *s, size_t n) {
    (void)l;
    snprintf(s, n, "GAMES\r\nEND GAMES\r\n");
}
void doors_listing(unsigned level, DoorListing *listing) {
    (void)level;
    listing->count = 0;
}
Door *door_start(unsigned i, unsigned l, uint32_t u, const char *s, unsigned c, unsigned r,
                 uint64_t t, unsigned long session, uint32_t epoch, int terminal_select,
                 DoorRequestError *error) {
    *error = DOOR_REQUEST_START_FAILED;
    (void)session;
    (void)epoch;
    (void)terminal_select;
    (void)i;
    (void)l;
    (void)u;
    (void)s;
    (void)c;
    (void)r;
    (void)t;
    return NULL;
}
int door_input(Door *d, unsigned char b) {
    (void)d;
    (void)b;
    return 0;
}
int door_room(Door *d) {
    (void)d;
    return 0;
}
int door_resize(Door *d, unsigned c, unsigned r) {
    (void)d;
    (void)c;
    (void)r;
    return 0;
}
int door_pump(Door *d, int (*w)(void *, const unsigned char *, size_t), void *c, uint64_t t) {
    (void)d;
    (void)w;
    (void)c;
    (void)t;
    return -1;
}
void door_stop(Door *d) {
    (void)d;
}
void doors_reap(void) {
}
int doors_pending(void) {
    return 0;
}
#endif
