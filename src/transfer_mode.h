#ifndef LINER_TRANSFER_MODE_H
#define LINER_TRANSFER_MODE_H

/** @file
 * @brief Stable helper modes shared by launch and completion handlers.
 */

/** @brief Transfer direction is relative to the host. */
typedef enum {
    VAULT_DOWNLOAD = 0,
    VAULT_UPLOAD = 1,
    VAULT_SEND_BATCH = 2,
    VAULT_UPLOAD_IN = 3,
    MAIL_UPLOAD = 4,
    MAIL_DOWNLOAD = 5,
    VAULT_UPLOAD_BATCH = 6,
    VAULT_RESUME = 7,
    MAIL_RESUME = 8,
    VAULT_RESUME_BATCH = 9,
    MAIL_SEND_BATCH = 10,
    MAIL_UPLOAD_BATCH = 11,
    MAIL_RESUME_BATCH = 12,
    ZHOST_RECEIVE_PERSONAL = 13,
    ZHOST_RECEIVE_BINARY = 14,
    ZHOST_SEND_BINARY = 15
} TransferMode;

/** @brief Identify a receive into personal storage.
 * @param[in] mode Helper mode number.
 * @return Nonzero for personal text or binary reception only.
 */
static inline int zhost_personal_receive(int mode) {
    return mode == ZHOST_RECEIVE_PERSONAL || mode == ZHOST_RECEIVE_BINARY;
}

/** @brief Identify transfers using personal data instead of mail or vault storage.
 * @param[in] mode Helper mode number.
 * @return Nonzero for either personal receive mode or personal binary send.
 */
static inline int zhost_personal_transfer(int mode) {
    return zhost_personal_receive(mode) || mode == ZHOST_SEND_BINARY;
}

#endif
