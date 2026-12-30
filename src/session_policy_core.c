#include "session_policy_core.h"
#include "transfer_mode.h"
#include <string.h>

/* Session decisions use the same indices as the wire labels. */
static const struct {
    int single;
    PersonalTextMode personal;
} protocols[] = {
    [PROTOCOL_ZMODEM] = {0, PERSONAL_TEXT_NO_SIZE},
    [PROTOCOL_XMODEM] = {1, PERSONAL_TEXT_EXACT_SIZE},
    [PROTOCOL_YMODEM] = {0, PERSONAL_TEXT_NO_SIZE},
    [PROTOCOL_YMODEM_G] = {0, PERSONAL_TEXT_UNSUPPORTED},
    [PROTOCOL_MLINK] = {0, PERSONAL_TEXT_UNSUPPORTED},
    [PROTOCOL_TEXT] = {1, PERSONAL_TEXT_UNSUPPORTED},
    [PROTOCOL_XMODEM_SUM] = {1, PERSONAL_TEXT_EXACT_SIZE},
    [PROTOCOL_XMODEM_1K] = {1, PERSONAL_TEXT_EXACT_SIZE},
};
_Static_assert(sizeof(protocols) / sizeof(protocols[0]) == TRANSFER_PROTOCOL_COUNT,
               "protocol settings must cover all transfer indices");

const char *transfer_protocol_name(unsigned protocol, TransferSpelling spelling) {
    const TransferProtocolLabels *labels = transfer_protocol_labels(protocol);
    if (!labels) {
        return NULL;
    }
    return spelling == TRANSFER_LOWER ? labels->lower : labels->upper;
}

int transfer_protocol_parse(const char *name, TransferSpelling spelling, unsigned *selection) {
    for (unsigned i = 0; i < TRANSFER_PROTOCOL_COUNT; i++) {
        if (!strcmp(name, transfer_protocol_name(i, spelling))) {
            *selection = i;
            return 1;
        }
    }
    return 0;
}

PersonalTextMode transfer_personal_text_mode(unsigned protocol) {
    return protocol < TRANSFER_PROTOCOL_COUNT ? protocols[protocol].personal
                                              : PERSONAL_TEXT_UNSUPPORTED;
}

int transfer_single_file_only(unsigned protocol) {
    return protocol >= TRANSFER_PROTOCOL_COUNT || protocols[protocol].single;
}

TransferSelection transfer_check_selection(int mode, unsigned protocol) {
    switch (mode) {
    case VAULT_RESUME:
    case MAIL_RESUME_BATCH:
        return protocol == PROTOCOL_ZMODEM ? TRANSFER_SELECTION_OK : TRANSFER_NEEDS_ZMODEM;
    case VAULT_SEND_BATCH:
    case VAULT_UPLOAD_BATCH:
    case MAIL_SEND_BATCH:
    case MAIL_UPLOAD_BATCH:
        return transfer_single_file_only(protocol) ? TRANSFER_NEEDS_BATCH : TRANSFER_SELECTION_OK;
    default:
        return TRANSFER_SELECTION_OK;
    }
}

/* Identify the requested step without consulting the supplied password.
 * Only ordinary account prompts require menu mode to allow cancellation. */
static PasswordAction password_step(int mode) {
    switch (mode) {
    case 0:
        return PASSWORD_NONE;
    case 'f':
        return PASSWORD_FILE_UNLOCK;
    case 'v':
        return PASSWORD_FILE_CONFIRM;
    case 'w':
        return PASSWORD_FILE_CHANGE;
    case 'b':
        return PASSWORD_BOARD_UNLOCK;
    case 'o':
        return PASSWORD_STORE_OLD;
    case 'p':
        return PASSWORD_STORE_NEW;
    case 'c':
        return PASSWORD_CHANGE;
    default:
        return PASSWORD_ACCOUNT;
    }
}

PasswordAction password_flow_action(int mode, int menu, int cancel, size_t bytes, int old,
                                    int new_value) {
    PasswordAction step = password_step(mode);
    if (step == PASSWORD_NONE) {
        return PASSWORD_NONE;
    }
    if (cancel && (step != PASSWORD_ACCOUNT || menu)) {
        return PASSWORD_CANCEL;
    }
    if (bytes < 8 || bytes > 128) {
        return PASSWORD_LENGTH;
    }
    if (step == PASSWORD_STORE_NEW && old) {
        return PASSWORD_UNCHANGED;
    }
    if ((step == PASSWORD_FILE_CHANGE || step == PASSWORD_CHANGE) && !new_value) {
        return PASSWORD_MISMATCH;
    }
    return step;
}

TransferNotice transfer_notice(int success, int receive, unsigned protocol, int recovery) {
    if (!success && transfer_recovery_detail(recovery)) {
        return TRANSFER_DETAIL;
    }
    if (protocol && !recovery) {
        return success ? TRANSFER_PROTOCOL_OK : TRANSFER_PROTOCOL_FAILED;
    }
    if (success) {
        switch (receive) {
        case MAIL_UPLOAD_BATCH:
        case MAIL_RESUME_BATCH:
            return TRANSFER_MAIL_BATCH;
        case VAULT_UPLOAD_BATCH:
        case VAULT_RESUME_BATCH:
            return TRANSFER_VAULT_BATCH;
        case MAIL_UPLOAD:
        case MAIL_RESUME:
            return TRANSFER_MAIL_UPLOAD;
        case VAULT_SEND_BATCH:
        case MAIL_SEND_BATCH:
            return TRANSFER_BATCH_SENT;
        case VAULT_DOWNLOAD:
        case MAIL_DOWNLOAD:
            return TRANSFER_SENT;
        default:
            return TRANSFER_RECEIVED;
        }
    }
    return recovery ? TRANSFER_RECOVERY : TRANSFER_FAILED;
}
