#ifndef LINER_REGISTRATION_RECEIPT_H
#define LINER_REGISTRATION_RECEIPT_H
/* A receipt belongs only to the requesting connection. It confers no identity. */
typedef enum {
    REG_NONE,
    REG_ACTIVE,
    REG_PENDING,
    REG_RESERVED,
    REG_CLOSED,
    REG_INVALID,
    REG_STORAGE,
    REG_REJECTED
} RegistrationStatus;
typedef struct {
    RegistrationStatus status;
    int automatic;
    char login[33];
} RegistrationReceipt;
#endif
