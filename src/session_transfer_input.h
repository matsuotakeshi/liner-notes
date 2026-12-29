#ifndef LINER_SESSION_TRANSFER_INPUT_H
#define LINER_SESSION_TRANSFER_INPUT_H
#include "transfer_mode.h"
#include <stdint.h>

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

enum { TRANSFER_TEXT_MAX = 512 };

typedef struct {
    const char *text;
    uint32_t id;
} RtbbsTransferArguments;

/**
 * @brief Parse transfer and attachment list fields independently of session state.
 * @param route Protocol, direct, mail batch or attachment list route used for the match.
 * @param input Matched verb and suffix. Supply the current path for a bare resume.
 * @param out On success, borrows input text or a literal until the caller copies it.
 * @return One on success, zero with out unchanged on invalid arguments.
 * @note The caller owns login, feature, transport and protocol checks.
 */
int session_transfer_arguments(RtbbsTransferRoute route, RtbbsTransferInput input,
                               RtbbsTransferArguments *out);

typedef enum {
    RT_BATCH_INVALID,
    RT_BATCH_LIST,
    RT_BATCH_SEND,
    RT_BATCH_MATCH,
    RT_BATCH_COPY,
    RT_BATCH_ADD,
    RT_BATCH_REMOVE,
    RT_BATCH_CLEAR
} RtbbsBatchAction;

typedef struct {
    RtbbsBatchAction action;
    const char *text;
    uint32_t id;
} RtbbsBatchInput;

/**
 * @brief Decode one RTBBS batch command without changing the selection.
 * @param line Borrowed suffix after BATCH. Only NULL implies LIST.
 * @return Action with a borrowed pattern or destination, or a complete file ID.
 *         RT_BATCH_INVALID carries no arguments.
 * @note The caller checks patterns and passes destinations to batch_copy_begin.
 */
RtbbsBatchInput session_batch_input(const char *line);

#endif
