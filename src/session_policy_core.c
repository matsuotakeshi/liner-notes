#include "session_policy_core.h"
#include "transfer_mode.h"
#include <string.h>

/* Keep both command grammars exact. Display aliases are not accepted as commands. */
static const struct {
    const char *upper;
    const char *lower;
    int single;
    PersonalTextMode personal;
} protocols[] = {
    [PROTOCOL_ZMODEM] = {"ZMODEM", "zmodem", 0, PERSONAL_TEXT_NO_SIZE},
    [PROTOCOL_XMODEM] = {"XMODEM", "xmodem", 1, PERSONAL_TEXT_EXACT_SIZE},
    [PROTOCOL_YMODEM] = {"YMODEM", "ymodem", 0, PERSONAL_TEXT_NO_SIZE},
    [PROTOCOL_YMODEM_G] = {"YMODEM-G", "ymodem-g", 0, PERSONAL_TEXT_UNSUPPORTED},
    [PROTOCOL_MLINK] = {"MLINK", "mlink", 0, PERSONAL_TEXT_UNSUPPORTED},
    [PROTOCOL_TEXT] = {"TEXT", "text", 1, PERSONAL_TEXT_UNSUPPORTED},
    [PROTOCOL_XMODEM_SUM] = {"XMODEM-SUM", "xmodem-sum", 1, PERSONAL_TEXT_EXACT_SIZE},
    [PROTOCOL_XMODEM_1K] = {"XMODEM-1K", "xmodem-1k", 1, PERSONAL_TEXT_EXACT_SIZE},
};
enum { PROTOCOL_COUNT = sizeof(protocols) / sizeof(protocols[0]) };

const char *transfer_protocol_name(unsigned protocol, TransferSpelling spelling) {
    if (protocol >= PROTOCOL_COUNT) {
        return NULL;
    }
    return spelling == TRANSFER_LOWER ? protocols[protocol].lower : protocols[protocol].upper;
}

int transfer_protocol_parse(const char *name, TransferSpelling spelling, unsigned *selection) {
    for (unsigned i = 0; i < PROTOCOL_COUNT; i++) {
        if (!strcmp(name, transfer_protocol_name(i, spelling))) {
            *selection = i;
            return 1;
        }
    }
    return 0;
}

PersonalTextMode transfer_personal_text_mode(unsigned protocol) {
    return protocol < PROTOCOL_COUNT ? protocols[protocol].personal : PERSONAL_TEXT_UNSUPPORTED;
}

int transfer_single_file_only(unsigned protocol) {
    return protocol >= PROTOCOL_COUNT || protocols[protocol].single;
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

PasswordAction password_flow_action(int mode, int menu, int cancel, size_t bytes, int old,
                                    int new_value) {
    if (!mode)
        return PASSWORD_NONE;
    int special = mode == 'f' || mode == 'v' || mode == 'w' || mode == 'b' || mode == 'o' ||
                  mode == 'p' || mode == 'c';
    if (cancel && (special || menu))
        return PASSWORD_CANCEL;
    if (bytes < 8 || bytes > 128)
        return PASSWORD_LENGTH;
    switch (mode) {
    case 'f':
        return PASSWORD_FILE_UNLOCK;
    case 'v':
        return PASSWORD_FILE_CONFIRM;
    case 'w':
        return new_value ? PASSWORD_FILE_CHANGE : PASSWORD_MISMATCH;
    case 'b':
        return PASSWORD_BOARD_UNLOCK;
    case 'o':
        return PASSWORD_STORE_OLD;
    case 'p':
        return old ? PASSWORD_UNCHANGED : PASSWORD_STORE_NEW;
    case 'c':
        return new_value ? PASSWORD_CHANGE : PASSWORD_MISMATCH;
    default:
        return PASSWORD_ACCOUNT;
    }
}
TransferNotice transfer_notice(int success, int receive, unsigned protocol, int recovery) {
    if (!success && recovery >= 2 && recovery <= 5)
        return TRANSFER_DETAIL;
    if (protocol && !recovery)
        return success ? TRANSFER_PROTOCOL_OK : TRANSFER_PROTOCOL_FAILED;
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
