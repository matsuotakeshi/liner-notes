#ifndef LINER_SESSION_TRANSFER_INPUT_H
#define LINER_SESSION_TRANSFER_INPUT_H
#include "transfer_mode.h"

/* Each route has a distinct position in the RTBBS dispatcher. */
typedef enum {
    RT_TRANSFER_PROTOCOL,
    RT_TRANSFER_DIRECT,
    RT_TRANSFER_MAIL_BATCH,
    RT_TRANSFER_MAIL_LIST,
    RT_TRANSFER_MAIL_ALIAS
} RtbbsTransferRoute;

typedef struct {
    TransferMode mode;
    const char *argument;
} RtbbsTransferInput;

/**
 * @brief Match a complete RTBBS verb without validating its arguments or permissions.
 * @param route Current dispatch position.
 * @param line Borrowed command line, unchanged on return.
 * @param input Receives the mode and borrowed suffix on success. A missing separator
 *              gives NULL and a trailing space gives an empty string.
 * @return 1 if recognized at this position, 0 with input unchanged otherwise.
 */
int session_transfer_input(RtbbsTransferRoute route, const char *line, RtbbsTransferInput *input);

#endif
