#define _POSIX_C_SOURCE 200809L
#include "session_mmm_internal.h"
#include "batch_protocol.h"
#include "transfer_mode.h"
#include "zmodem_host.h"
#include <stdio.h>
#include <string.h>

int mmm_ui_select_protocol(Session *s, unsigned protocol) {
    const DisplayTransferView selection = {.protocol =
                                               transfer_protocol_name(protocol, TRANSFER_LOWER)};
    if (!selection.protocol) {
        return 0;
    }
    s->connection.transfer_protocol = protocol;
    session_display_menu_or_notice(s, DISPLAY_MMM_PROTOCOL_SELECTED,
                                   &(DisplayMenuView){.transfer = &selection});
    return 1;
}

int mmm_ui_transfer_protocol(Session *s, const char *name) {
    unsigned selected = s->connection.transfer_protocol;
    if (*name && !transfer_protocol_parse(name, TRANSFER_LOWER, &selected)) {
        return 0;
    }
    return mmm_ui_select_protocol(s, selected);
}

/* Try the transfer resource first. Keep the original dialog for each error. */
static void transfer_hint(Session *s, DisplayScreen screen, DisplayScreen fallback) {
    if (!session_display_emit_transfer(s, screen, NULL)) {
        session_display_menu_or_notice(s, fallback, NULL);
    }
}

void mmm_ui_transfer(Session *s, TransferMode mode, uint32_t id, const char *text) {
    unsigned protocol = s->connection.transfer_protocol;
    switch (transfer_check_selection(mode, protocol)) {
    case TRANSFER_NEEDS_ZMODEM:
        transfer_hint(s, DISPLAY_TRANSFER_RESUME_PROTOCOL, DISPLAY_DIALOG_RESUME_PROTOCOL);
        return;
    case TRANSFER_NEEDS_BATCH:
        transfer_hint(s, DISPLAY_TRANSFER_SINGLE_ONLY, DISPLAY_DIALOG_SINGLE_FILE_PROTOCOL);
        return;
    case TRANSFER_SELECTION_OK:
        break;
    }
    if (!session_helper_transfer_available(s)) {
        if (!session_display_emit_transfer(s, DISPLAY_TRANSFER_UNAVAILABLE, NULL)) {
            session_display_unavailable(s);
        }
        return;
    }
    OperationRequest *q = mmm_request(s, '@');
    if (!q) {
        return;
    }
    q->action = session_transfer_action(mode);
    if (!mmm_submit(s, q, JOB_TRANSFER)) {
        return;
    }
    s->connection.zmodem_protocol = protocol;
    s->connection.zmodem_receive = mode;
    s->connection.zmodem_id = id;
    snprintf(s->connection.zmodem_text, sizeof(s->connection.zmodem_text), "%s", text);
    s->connection.zmodem_start = 1;
}

void mmm_pfile_receive(Session *s, const char *bytes) {
    PersonalTextMode mode = transfer_personal_text_mode(s->connection.transfer_protocol);
    if (mode == PERSONAL_TEXT_EXACT_SIZE) {
        uint32_t length;
        MmmPfileSize result = mmm_pfile_size(bytes, &length);
        if (result == MMM_PFILE_SIZE_INVALID) {
            mmm_bad_service_command(s);
            return;
        }
        if (result == MMM_PFILE_SIZE_REQUIRED) {
            transfer_hint(s, DISPLAY_TRANSFER_PERSONAL_SIZE, DISPLAY_DIALOG_PERSONAL_XMODEM_SIZE);
            return;
        }
        char count[16];
        snprintf(count, sizeof(count), "%u", (unsigned)length);
        mmm_ui_transfer(s, ZHOST_RECEIVE_PERSONAL, 0, count);
        return;
    }
    if (mode == PERSONAL_TEXT_UNSUPPORTED) {
        transfer_hint(s, DISPLAY_TRANSFER_PERSONAL_PROTOCOL, DISPLAY_DIALOG_PERSONAL_PROTOCOL);
        return;
    }
    if (*bytes) {
        mmm_bad_service_command(s);
        return;
    }
    mmm_ui_transfer(s, ZHOST_RECEIVE_PERSONAL, 0, "");
}

void mmm_mail_batch_result(Session *s, const OperationFeedback *feedback) {
    if (feedback->mail_batch && feedback->count && feedback->count <= BATCH_CAPACITY) {
        BatchIds files = {.count = feedback->count};
        char text[180];
        memcpy(files.ids, feedback->ids, files.count * sizeof(files.ids[0]));
        if (batch_format_ids(&files, text, sizeof(text))) {
            mmm_ui_transfer(s, MAIL_SEND_BATCH, 0, text);
            return;
        }
    }
    transfer_hint(s, DISPLAY_TRANSFER_NO_ATTACHMENTS, DISPLAY_GUIDE_MAIL_NO_ATTACHMENTS);
}

/* Binary personal files use a guide rather than the numbered transfer receipt.
 * Text personal files have their own notice and no file ID or size fields. */
static void show_transfer_outcome(Session *s, int mode, int ok, unsigned id, uint64_t size,
                                  int recovery) {
    if (mode == ZHOST_RECEIVE_BINARY || mode == ZHOST_SEND_BINARY) {
        DisplayScreen screen = DISPLAY_GUIDE_PERSONAL_BINARY_FAILED;
        if (ok) {
            screen = mode == ZHOST_SEND_BINARY ? DISPLAY_GUIDE_PERSONAL_SENT
                                               : DISPLAY_GUIDE_PERSONAL_BINARY;
        }
        session_display_menu_or_notice(s, screen, NULL);
        return;
    }

    const DisplayTransferView receipt = {.number = id, .bytes = size};
    const DisplayTransferView *view = &receipt;
    DisplayScreen screen;
    if (mode == ZHOST_RECEIVE_PERSONAL) {
        screen = ok ? DISPLAY_TRANSFER_PERSONAL_RECEIVED : DISPLAY_TRANSFER_PERSONAL_FAILED;
        view = NULL;
    } else {
        screen = ok ? DISPLAY_TRANSFER_COMPLETE : session_display_transfer_error(recovery);
    }
    if (!session_display_emit_transfer(s, screen, view)) {
        session_display_unavailable(s);
    }
}

void mmm_transfer_finish(Session *s, int ok, unsigned id, uint64_t size, int recovery) {
    int mode = s->connection.zmodem_receive;
    show_transfer_outcome(s, mode, ok, id, size, recovery);
    if (!zhost_personal_transfer(mode)) {
        MmmUi *m = mmm_state(s);
        int close = m->close_after_batch;
        m->close_after_batch = 0;
        if (close && batch_download_complete(&m->files, ok)) {
            session_core_close(&s->core);
        }
    }
    mmm_prompt(s);
}
