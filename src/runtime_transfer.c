#define _POSIX_C_SOURCE 200809L
#include "runtime_transfer.h"
#include <limits.h>
#include <stdio.h>
#include <string.h>

void runtime_transfer_stop(RuntimeTransfer *transfer) {
    zhost_stop(transfer->host);
    transfer->host = NULL;
}

/* Snapshot before teardown. A failed launch also replaces any old receipt. */
static void begin_drain(RuntimeTransfer *transfer, int done, uint64_t now) {
    transfer->receipt = zhost_receipt(transfer->host);
    transfer->success = done > 0;
    connection_transfer_end(&transfer->drain, now);
}

RuntimeTransferStep runtime_transfer_ensure(RuntimeTransfer *transfer, const Session *session,
                                            const char *helper, unsigned port, int *next_generation,
                                            uint64_t now) {
    if (transfer->host) {
        return RUNTIME_TRANSFER_READY;
    }
    if (*next_generation == INT_MAX) {
        return RUNTIME_TRANSFER_DISCONNECT;
    }
    transfer->generation = (*next_generation)++;
    transfer->owner = session_transfer_owner(session);
    int mode = session->connection.zmodem_receive;
    unsigned ident = session->connection.zmodem_id;
    const char *argument = session->connection.zmodem_text;
    char personal[64];
    if (zhost_personal_transfer(mode)) {
        ident = (unsigned)transfer->generation;
        snprintf(personal, sizeof(personal), "%lu:%.5s", transfer->owner.session, argument);
        argument = personal;
    }
    transfer->host = zhost_start(helper, mode, ident, session->core.username, argument, port, now,
                                 session->connection.zmodem_protocol);
    if (transfer->host && mode == ZHOST_SEND_BINARY) {
        size_t size;
        const char *data = session_personal_source(session, transfer->owner, &size);
        if (!zhost_personal_source(transfer->host, data, size)) {
            runtime_transfer_stop(transfer);
        }
    }
    if (!transfer->host) {
        begin_drain(transfer, -1, now);
        return RUNTIME_TRANSFER_DRAINING;
    }
    return RUNTIME_TRANSFER_READY;
}

/* Preserve the final progress notice before recording completion. */
static int queue_progress(ZHost *host, const Session *session, ByteSink write, void *context) {
    uint64_t bytes, total;
    if (!zhost_progress(host, &bytes, &total)) {
        return 1;
    }
    char text[192];
    unsigned percent = total ? (unsigned)(bytes * 100 / total) : 100;
    return session_notice(session, SESSION_NOTICE_PROGRESS, percent, bytes, total, text,
                          sizeof(text)) &&
           write(context, (const unsigned char *)text, strlen(text));
}

RuntimeTransferStep runtime_transfer_pump(RuntimeTransfer *transfer, const Session *session,
                                          ByteSink write, void *context, uint64_t now) {
    int done = zhost_pump(transfer->host, write, context, now);
    if (!queue_progress(transfer->host, session, write, context)) {
        return RUNTIME_TRANSFER_DISCONNECT;
    }
    if (!done) {
        return RUNTIME_TRANSFER_READY;
    }
    begin_drain(transfer, done, now);
    if (done < 0 || !zhost_personal_receive(session->connection.zmodem_receive)) {
        runtime_transfer_stop(transfer);
    }
    return RUNTIME_TRANSFER_DRAINING;
}

int runtime_transfer_drain(RuntimeTransfer *transfer, Session *session, Terminal *terminal,
                           uint64_t now, int discarded) {
    TransferDrainDecision decision = connection_transfer_step(&transfer->drain, now, discarded);
    if (decision != TRANSFER_DRAIN_RESUME) {
        return decision == TRANSFER_DRAIN_WAIT;
    }
    terminal_set_binary(terminal, 0);
    if (transfer->host) {
        size_t size;
        const char *payload = zhost_personal_payload(transfer->host, &size);
        transfer->success =
            payload && session_personal_received(session, transfer->owner, payload, size);
        runtime_transfer_stop(transfer);
    }
    session_zmodem_finish(session, transfer->success, transfer->receipt.id, transfer->receipt.size,
                          transfer->receipt.recovery);
    return 1;
}

int runtime_transfer_reply(RuntimeTransfer *transfer, Session *session, const BoardResult *reply) {
    if (!transfer->host || transfer->generation != reply->zcontrol) {
        return 1;
    }
    if (!reply->revoked && !reply->feedback.failed) {
        session_transfer_receipt(session, reply->feedback.downloaded_file);
    }
    return !reply->revoked && zhost_answer(transfer->host, reply->text);
}
