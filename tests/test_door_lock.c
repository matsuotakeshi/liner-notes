#define _POSIX_C_SOURCE 200809L
#include "door_lock.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifdef LINER_TEST_LARGE_OWNER
/* Deliberately model runtime's huge zero-filled static reservations. */
static volatile unsigned char reservation[1024U * 1024U * 1024U];
#endif

static void pause_short(void) {
    struct timespec t = {0, 10000000};
    nanosleep(&t, NULL);
}
static int acquire(const char *path) {
    int fd = open(path, O_RDWR | O_CREAT, 0600);
    assert(fd >= 0);
    int lease = door_lock_acquire(fd);
    int error = errno;
    if (lease != fd) {
        close(fd);
    }
    errno = error;
    return lease;
}
static void blocked(const char *path) {
    int lease = acquire(path);
    assert(lease < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
}
static int eventual(const char *path) {
    for (int i = 0; i < 300; ++i) {
        int lease = acquire(path);
        if (lease >= 0) {
            return lease;
        }
        pause_short();
    }
    assert(!"lock did not release");
    return -1;
}

static void reap_holders(void) {
    for (int i = 0; i < 100; ++i) {
        door_lock_reap();
        pause_short();
    }
}

static void assert_no_children(void) {
    int status;
    assert(waitpid(-1, &status, WNOHANG) == -1 && errno == ECHILD);
}

static void exec_holder(const char *program, int lease, int control, int ready) {
    char lease_fd[32], control_fd[32], ready_fd[32];
    snprintf(lease_fd, sizeof(lease_fd), "%d", lease);
    snprintf(control_fd, sizeof(control_fd), "%d", control);
    snprintf(ready_fd, sizeof(ready_fd), "%d", ready);
    execl(program, program, "hold", lease_fd, control_fd, ready_fd, (char *)NULL);
    _exit(2);
}

static void wait_for_holder(int control[2], int ready[2]) {
    close(control[0]);
    close(ready[1]);
    char value;
    assert(read(ready[0], &value, 1) == 1);
    close(ready[0]);
}

static void stop_holder(int control) {
    assert(write(control, "X", 1) == 1);
    close(control);
}

/* Return the still-held first slot for the fork/exec check. */
static int check_independent_slots(const char *path) {
    int lease = acquire(path);
    assert(lease >= 0);
    /* Normal completion must permit immediate menu re-entry. */
    for (int i = 0; i < 10; ++i) {
        door_lock_release(lease);
        lease = acquire(path);
        assert(lease >= 0);
    }
    blocked(path); /* Different open in the same BBS must conflict. */
    /* A failed first-slot attempt must not block a distinct working directory
     * or another slot. Multiple record holders must retain only their lease. */
    char second[4096], third[4096];
    assert(snprintf(second, sizeof(second), "%s.second", path) < (int)sizeof(second));
    assert(snprintf(third, sizeof(third), "%s.third", path) < (int)sizeof(third));
    int second_lease = acquire(second);
    assert(second_lease >= 0);
    blocked(path);
    blocked(second);
    int third_lease = acquire(third);
    assert(third_lease >= 0);
    blocked(third);
    blocked(second);
    blocked(path);
    door_lock_release(second_lease);
    second_lease = acquire(second);
    assert(second_lease >= 0);
    blocked(third);
    blocked(path);
    door_lock_release(second_lease);
    door_lock_release(third_lease);
    assert(!unlink(second) && !unlink(third));
    return lease;
}

static void check_inherited_lease(const char *program, const char *path, int lease) {
    int control[2], ready[2];
    assert(!pipe(control) && !pipe(ready));
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        close(control[1]);
        close(ready[0]);
        exec_holder(program, lease, control[0], ready[1]);
    }
    wait_for_holder(control, ready);
    close(lease);
    blocked(path); /* Survives close by the BBS and exec by the Door. */
    stop_holder(control[1]);
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    lease = eventual(path);
    close(lease);
    reap_holders();
    assert_no_children();
}

static void check_owner_exit(const char *program, const char *path) {
    int control[2], ready[2];
    /* If the BBS crashes, an exec'd Door still retains the same slot. */
    assert(!pipe(control) && !pipe(ready));
    pid_t owner = fork();
    assert(owner >= 0);
    if (!owner) {
        int lease = acquire(path);
        assert(lease >= 0);
        pid_t game = fork();
        assert(game >= 0);
        if (!game) {
            close(control[1]);
            close(ready[0]);
            exec_holder(program, lease, control[0], ready[1]);
        }
        _exit(0); /* No cleanup: emulate sudden owner termination. */
    }
    wait_for_holder(control, ready);
    int status;
    assert(waitpid(owner, &status, 0) == owner && WIFEXITED(status) && !WEXITSTATUS(status));
    blocked(path);
    stop_holder(control[1]);
    int lease = eventual(path);
    close(lease);
    reap_holders();
    assert_no_children();
}

static void check_owner_group_kill(const char *program, const char *path) {
    int control[2], ready[2];
    /* The Door uses a separate session, as door_start does. Killing the BBS
     * process group must not kill the record-lock holder before that Door. */
    assert(!pipe(control) && !pipe(ready));
    pid_t owner = fork();
    assert(owner >= 0);
    if (!owner) {
        assert(setsid() >= 0);
        int lease = acquire(path);
        assert(lease >= 0);
        pid_t game = fork();
        assert(game >= 0);
        if (!game) {
            close(control[1]);
            close(ready[0]);
            assert(setsid() >= 0);
            exec_holder(program, lease, control[0], ready[1]);
        }
        for (;;) {
            pause();
        }
    }
    wait_for_holder(control, ready);
    int status;
    assert(!kill(-owner, SIGKILL));
    assert(waitpid(owner, &status, 0) == owner && WIFSIGNALED(status) &&
           WTERMSIG(status) == SIGKILL);
    /* Recheck after other group members have had time to observe SIGKILL. */
    for (int i = 0; i < 10; ++i) {
        blocked(path);
        pause_short();
    }
    stop_holder(control[1]);
    int lease = eventual(path);
    door_lock_release(lease);
    reap_holders();
    assert_no_children();
}

int main(int argc, char **argv) {
    if (!door_lock_init(argv[0])) {
        perror("door_lock_init");
        return 2;
    }
#ifdef LINER_TEST_LARGE_OWNER
    if (argc == 4 && !strcmp(argv[1], "exec-fail")) {
        assert(!unlink(argv[2]));
        assert(acquire(argv[3]) < 0);
        reap_holders();
        assert_no_children();
        puts("EXEC FAILURE REAPED");
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "large-owner")) {
        reservation[0] = 1;
        reservation[sizeof(reservation) - 1] = 1;
        int lease = acquire(argv[2]);
        assert(lease >= 0);
        puts("READY");
        fflush(stdout);
        while (getchar() != EOF) {
            /* Keep the lease until the test driver closes the input pipe. */
        }
        door_lock_release(lease);
        reap_holders();
        return 0;
    }
#endif
    if (argc == 5 && !strcmp(argv[1], "hold")) {
        int lease = atoi(argv[2]), control = atoi(argv[3]), ready = atoi(argv[4]);
        char c = 'R';
        assert(write(ready, &c, 1) == 1);
        close(ready);
        assert(read(control, &c, 1) == 1);
        close(lease);
        return 0;
    }
    assert(argc == 2);
    const char *path = argv[1];
    int lease = check_independent_slots(path);
    check_inherited_lease(argv[0], path, lease);
    check_owner_exit(argv[0], path);
    check_owner_group_kill(argv[0], path);
    puts(
        "PASS Door leases: same-process exclusion, fork/exec, owner/group death, release and holder reaping");
    return 0;
}
