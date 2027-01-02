#include "session_io.h"
#include "transfer_line.h"
#include "command_word.h"
#include <stdio.h>
#include <string.h>

/* Shared line-v1 routing. Neither the runtime nor a connector needs
 * a terminal UI binding to prepare these requests. */
SessionTransferLine session_transfer_line(const char *line) {
    if (!strncmp(line, "MFILE", 5)) {
        return (SessionTransferLine){BOARD_MAIL_TRANSFER, line + 1};
    }
    if (transfer_line_command(line)) {
        return (SessionTransferLine){'$', line};
    }
    return (SessionTransferLine){0};
}

SessionTransferLine session_transfer_mail_line(const char *line) {
    SessionTransferLine transfer = session_transfer_line(line);
    if (transfer.op != BOARD_MAIL_TRANSFER || !transfer_line_command(transfer.body)) {
        return (SessionTransferLine){0};
    }
    return transfer;
}

SessionTransferLine session_transfer_block_line(const char *line, int mail_only) {
    SessionTransferLine transfer = session_transfer_line(line);
    const char *argument;
    if (!transfer.op || (mail_only && transfer.op != BOARD_MAIL_TRANSFER) ||
        !command_exact_argument(transfer.body, "FILEPUTBLOCK", &argument) || !argument) {
        return (SessionTransferLine){0};
    }
    return transfer;
}

void session_transfer_assign(BoardRequest *request, SessionTransferLine line) {
    request->op = line.op;
    snprintf(request->body, sizeof(request->body), "%s", line.body);
}

int session_transfer_frame_request(const ConnectorFrame *frame, BoardRequest *request) {
    _Static_assert(CONNECTOR_FRAME_MAX <= sizeof(request->body), "frame must fit worker request");
    if (frame->kind == 'L') {
        /* L has no trailing NUL and does not accept the legacy mail prefix. */
        if (!frame->size || frame->size >= CONNECTOR_FRAME_MAX) {
            return 0;
        }
        memcpy(request->body, frame->data, frame->size);
        request->body[frame->size] = 0;
        if (!transfer_line_command(request->body)) {
            return 0;
        }
        request->op = '$';
        return 1;
    }
    _Static_assert(BINARY_V1_FILE_BYTES <= sizeof(request->body), "write must fit worker request");
    if (!binary_v1_request_data_valid(frame->kind, frame->size)) {
        return 0;
    }
    request->op = '^';
    request->action = frame->kind;
    request->number = frame->id;
    request->cursor = frame->offset;
    request->scope = (int)frame->size;
    if (frame->size) {
        memcpy(request->body, frame->data, frame->size);
    }
    return 1;
}

/** Decode the helper's control line. Only the helper also accepts ADMIN
 * and FILE queries. Caller supplies the session identity and transfer scope.
 */
static int helper_command(BoardRequest *q, const char *line) {
    if (!strcmp(line, "ADMIN")) {
        q->op = 'z';
        return 1;
    }
    SessionTransferLine transfer = session_transfer_line(line);
    if (transfer.op) {
        if (transfer.op != BOARD_MAIL_TRANSFER && strlen(transfer.body) >= sizeof(q->body)) {
            return 0;
        }
        session_transfer_assign(q, transfer);
        return 1;
    }
    if (strncmp(line, "FILE ", 5)) {
        return 0;
    }
    uint32_t id = transfer_line_file_id(line + 5);
    if (!id) {
        return 0;
    }
    q->op = 'Y';
    q->action = VAULT_CMD_INFO;
    q->number = id;
    return 1;
}

int session_transfer_helper_request(const Session *s, int generation, const char *line,
                                    BoardRequest *request) {
    session_core_init_transfer(&s->core, request);
    request->zcontrol = generation;
    request->scope = (int)s->connection.zmodem_protocol + 1;
    return helper_command(request, line);
}
