#ifndef SESSION_POLICY_CORE_H
#define SESSION_POLICY_CORE_H
#include <stddef.h>
#include "transfer_protocol.h"

/**
 * @file
 * @brief Choose password steps and transfer responses from caller-supplied facts.
 *
 * No secrets, session handles or storage enter these decisions. Callers
 * remain responsible for authentication, authorization and execution.
 */

/** @brief Next action for the adapter handling a password prompt. */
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

/**
 * @brief Apply cancellation, byte length and confirmation rules in order.
 * @param[in] mode Password step code, or zero when no prompt is active.
 * @param[in] menu Nonzero to allow cancellation at ordinary account prompts.
 * @param[in] cancel Whether the adapter recognized the cancellation token.
 * @param[in] bytes Input length in bytes, excluding the terminator.
 * @param[in] matches_old Whether the proposed value equals the old password.
 * @param[in] matches_new Whether confirmation matches the proposed value.
 * @return PASSWORD_NONE for an inactive prompt, otherwise the next step or error.
 */
PasswordAction password_flow_action(int mode, int menu, int cancel, size_t bytes, int matches_old,
                                    int matches_new);

/** @brief Completion category for the caller to render. */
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

/** @brief Case convention for exact protocol names. */
typedef enum { TRANSFER_UPPER, TRANSFER_LOWER } TransferSpelling;

/**
 * @brief Look up a wire label by session index.
 * @param[in] protocol Zero-based session protocol index.
 * @param[in] spelling Uppercase worker or lowercase settings form.
 * @return Borrowed static label, or NULL for an unknown index.
 */
const char *transfer_protocol_name(unsigned protocol, TransferSpelling spelling);

/**
 * @brief Match a complete protocol token, including case.
 * @param[in] name Non-null, terminated token.
 * @param[in] spelling Required form of the name.
 * @param[out] selection Valid destination, changed only on success.
 * @return One on a match or zero for an unknown token.
 */
int transfer_protocol_parse(const char *name, TransferSpelling spelling, unsigned *selection);

/** @brief Size requirement for personal text reception only. */
typedef enum {
    PERSONAL_TEXT_UNSUPPORTED,
    PERSONAL_TEXT_NO_SIZE,
    PERSONAL_TEXT_EXACT_SIZE
} PersonalTextMode;

/**
 * @brief Select the personal text receive mode.
 * @param[in] protocol Session protocol index.
 * @return Exact size for XMODEM variants, no size for ZMODEM and YMODEM,
 *         or unsupported for every other index.
 */
PersonalTextMode transfer_personal_text_mode(unsigned protocol);

/**
 * @brief Check whether a caller must use a single file instead of a batch.
 * @param[in] protocol Session protocol index.
 * @return Nonzero for single-file protocols and unknown indices.
 */
int transfer_single_file_only(unsigned protocol);

/** @brief Restrictions imposed by the selected transfer mode. */
typedef enum {
    TRANSFER_SELECTION_OK,
    TRANSFER_NEEDS_ZMODEM,
    TRANSFER_NEEDS_BATCH
} TransferSelection;

/**
 * @brief Check protocol compatibility before requesting a transfer helper.
 *
 * Commands that force ZMODEM bypass selection. This check does not validate
 * the mode, protocol range, arguments, transport availability or permissions.
 * @param[in] mode Runtime transfer mode.
 * @param[in] protocol Selected session protocol index.
 * @return ZMODEM or batch requirement, or TRANSFER_SELECTION_OK if neither blocks.
 */
TransferSelection transfer_check_selection(int mode, unsigned protocol);

/**
 * @brief Select the notice for a completed transfer.
 *
 * A detailed recovery failure takes priority. Non-ZMODEM transfers with
 * no recovery code use a protocol notice before mode-specific messages.
 * @param[in] success Nonzero for a successful transfer.
 * @param[in] receive Runtime transfer mode, including send and receive modes.
 * @param[in] protocol Caller-validated session index from zero through seven.
 * @param[in] recovery Helper recovery code, or zero for none.
 * @return Notice category without changing the transfer outcome.
 */
TransferNotice transfer_notice(int success, int receive, unsigned protocol, int recovery);
#endif
