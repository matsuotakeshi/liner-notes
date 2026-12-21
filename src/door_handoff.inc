/* Receive the isolation supervisor's fixed reply and its single PTY master.
 * Preserve receive diagnostics and close every installed right on rejection.
 */
typedef struct {
    char reply[3];
    ssize_t received;
    int count, flags, error;
    const char *failure;
} DoorHandoff;

/* Keep at most the first descriptor until the reply is validated. A rejected
 * or short reply can still have installed rights in the receiving process. */
static int collect_rights(struct msghdr *message, DoorHandoff *report) {
    int master = -1;
    for (struct cmsghdr *header = CMSG_FIRSTHDR(message); header;
         header = CMSG_NXTHDR(message, header)) {
        if (header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS ||
            header->cmsg_len < CMSG_LEN(0)) {
            continue;
        }
        size_t count = (header->cmsg_len - CMSG_LEN(0)) / sizeof(int);
        for (size_t i = 0; i < count; i++) {
            int right;
            memcpy(&right, CMSG_DATA(header) + i * sizeof(right), sizeof(right));
            if (report->count++ == 0) {
                master = right;
            } else {
                close(right);
            }
        }
    }
    return master;
}

static const char *handoff_failure(const DoorHandoff *report, int master) {
    if (report->received != (ssize_t)sizeof(report->reply)) {
        return "isolation-receive";
    }
    if (memcmp(report->reply, "OK\n", 3)) {
        return "isolation-rejected";
    }
    if (report->count != 1) {
        return "isolation-fd-count";
    }
    if (report->flags) {
        return "isolation-truncated";
    }
    if (!isatty(master)) {
        return "isolation-pty";
    }
    return NULL;
}

static int door_receive_pty(int socket_fd, DoorHandoff *report) {
    *report = (DoorHandoff){0};
    struct iovec data = {report->reply, sizeof(report->reply)};
    union {
        struct cmsghdr align;
        char bytes[CMSG_SPACE(sizeof(int) * 4)];
    } control = {0};
    struct msghdr message = {0};
    message.msg_iov = &data;
    message.msg_iovlen = 1;
    message.msg_control = control.bytes;
    message.msg_controllen = sizeof(control.bytes);
    report->received = recvmsg(socket_fd, &message, MSG_CMSG_CLOEXEC | MSG_WAITALL);
    report->error = report->received < 0 ? errno : 0;
    report->flags = message.msg_flags & (MSG_CTRUNC | MSG_TRUNC);

    int master = report->received < 0 ? -1 : collect_rights(&message, report);
    report->failure = handoff_failure(report, master);
    if (report->failure && master >= 0) {
        close(master);
    }
    return report->failure ? -1 : master;
}
