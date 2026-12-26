#ifndef LINER_TRANSFER_MODE_H
#define LINER_TRANSFER_MODE_H

/* Keep the mode numbers consumed by the runtime and transfer completion handlers. */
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

static inline int zhost_personal_receive(int mode) {
    return mode == ZHOST_RECEIVE_PERSONAL || mode == ZHOST_RECEIVE_BINARY;
}

static inline int zhost_personal_transfer(int mode) {
    return zhost_personal_receive(mode) || mode == ZHOST_SEND_BINARY;
}

#endif
