#ifndef SESSION_POLICY_CORE_H
#define SESSION_POLICY_CORE_H
#include "transfer_mode.h"
#include <stddef.h>
/* Pure decisions: no Session, secrets, UI, handles, persistence or authorization.
 * Equality flags come from the owning adapter; lengths are bytes, not characters. */
typedef enum {
    PASSWORD_NONE,
    PASSWORD_CANCEL,
    PASSWORD_LENGTH,
    PASSWORD_STORE_OLD,
    PASSWORD_STORE_NEW,
    PASSWORD_FILE_CONFIRM,
    PASSWORD_CHANGE,
    PASSWORD_MISMATCH,
    PASSWORD_UNCHANGED,
    PASSWORD_FILE_UNLOCK,
    PASSWORD_FILE_CHANGE,
    PASSWORD_BOARD_UNLOCK,
    PASSWORD_ACCOUNT
} PasswordAction;
PasswordAction password_flow_action(int mode, int menu, int cancel, size_t bytes, int matches_old,
                                    int matches_new);
typedef enum {
    TRANSFER_DETAIL,
    TRANSFER_PROTOCOL_OK,
    TRANSFER_PROTOCOL_FAILED,
    TRANSFER_MAIL_BATCH,
    TRANSFER_VAULT_BATCH,
    TRANSFER_MAIL_UPLOAD,
    TRANSFER_BATCH_SENT,
    TRANSFER_RECEIVED,
    TRANSFER_SENT,
    TRANSFER_RECOVERY,
    TRANSFER_FAILED
} TransferNotice;
/* Protocol indexes are shared by the session preferences and the transfer worker. */
enum {
    PROTOCOL_ZMODEM = 0,
    PROTOCOL_XMODEM = 1,
    PROTOCOL_YMODEM = 2,
    PROTOCOL_YMODEM_G = 3,
    PROTOCOL_MLINK = 4,
    PROTOCOL_TEXT = 5,
    PROTOCOL_XMODEM_SUM = 6,
    PROTOCOL_XMODEM_1K = 7
};
typedef enum { TRANSFER_UPPER, TRANSFER_LOWER } TransferSpelling;
/** @return Borrowed command spelling, or NULL for an unknown protocol index. */
const char *transfer_protocol_name(unsigned protocol, TransferSpelling spelling);
/** Match a complete command token, preserving the selection on failure. */
int transfer_protocol_parse(const char *name, TransferSpelling spelling, unsigned *selection);
/** Personal text receive has a separate size contract from vault and mail uploads. */
typedef enum {
    PERSONAL_TEXT_UNSUPPORTED,
    PERSONAL_TEXT_NO_SIZE,
    PERSONAL_TEXT_EXACT_SIZE
} PersonalTextMode;
PersonalTextMode transfer_personal_text_mode(unsigned protocol);

/** Single-file protocols need a file name and cannot transfer a batch. */
int transfer_single_file_only(unsigned protocol);

/** Check the mode against a selected terminal protocol, before requesting a helper.
 * Commands that always force ZMODEM do not negotiate a protocol here.
 * This does not validate arguments, transport availability or authorization. */
typedef enum {
    TRANSFER_SELECTION_OK,
    TRANSFER_NEEDS_ZMODEM,
    TRANSFER_NEEDS_BATCH
} TransferSelection;
TransferSelection transfer_check_selection(TransferMode mode, unsigned protocol);

/* receive/protocol retain existing runtime wire values; caller validates protocol 0..7. */
TransferNotice transfer_notice(int success, int receive, unsigned protocol, int recovery);
#endif
