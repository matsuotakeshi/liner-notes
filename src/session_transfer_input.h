/** @file
 * @brief RTBBS transfer syntax. Copy borrowed text before reusing the input buffer.
 */
#ifndef LINER_SESSION_TRANSFER_INPUT_H
#define LINER_SESSION_TRANSFER_INPUT_H
#include "transfer_mode.h"
#include <stdint.h>

/** @brief Distinct positions in the RTBBS command dispatcher. */
typedef enum {
    RT_TRANSFER_PROTOCOL,   /**< Vault operations using the selected protocol. */
    RT_TRANSFER_DIRECT,     /**< Direct vault and single-file mail commands. */
    RT_TRANSFER_MAIL_BATCH, /**< Batch attachment upload and resume. */
    RT_TRANSFER_MAIL_LIST,  /**< Retrieve attachments by message number. */
    RT_TRANSFER_MAIL_ALIAS  /**< Match a mail alias before dispatching its Z form. */
} RtbbsTransferRoute;

/** @brief Matched command with its original suffix. */
typedef struct {
    TransferMode mode;    /**< Requested operation, not an authorization decision. */
    const char *argument; /**< Borrowed suffix after one space, or NULL for a bare verb. */
} RtbbsTransferInput;

/**
 * @brief Match a complete RTBBS verb without validating its arguments or permissions.
 * @param[in] route Current dispatch position.
 * @param[in] line Borrowed NUL-terminated line. Compare verb bytes exactly.
 * @param[out] input Receives the mode and borrowed suffix on success. A missing separator
 *              gives NULL and a trailing space gives an empty string.
 * @return 1 if recognized at this position, 0 with input unchanged otherwise.
 */
int session_transfer_input(RtbbsTransferRoute route, const char *line, RtbbsTransferInput *input);

/** Maximum argument bytes excluding the terminator. Some routes impose smaller limits. */
enum { TRANSFER_TEXT_MAX = 512 };

/** @brief Validated fields to copy into a transfer request. */
typedef struct {
    const char *text; /**< Borrowed argument or static default, never NULL on success. */
    uint32_t id;      /**< File or message number, zero when unused. */
} RtbbsTransferArguments;

/**
 * @brief Parse transfer and attachment list fields independently of session state.
 * @param[in] route Original matching route. Aliases require a new match after mapping.
 * @param[in] input Matched verb and suffix. Supply the current path for a bare vault resume.
 * @param[out] out Required destination. Copy borrowed text before the source changes.
 * @return One on success, zero with out unchanged on invalid arguments.
 * @note The caller owns login, feature, transport and protocol checks.
 */
int session_transfer_arguments(RtbbsTransferRoute route, RtbbsTransferInput input,
                               RtbbsTransferArguments *out);

/** @brief Syntax of a single batch command. */
typedef enum {
    RT_BATCH_INVALID, /**< Unknown verb or malformed argument. */
    RT_BATCH_LIST,    /**< Show the selection. */
    RT_BATCH_SEND,    /**< Send pending files. */
    RT_BATCH_MATCH,   /**< Select by pattern. */
    RT_BATCH_COPY,    /**< Copy to a vault destination. */
    RT_BATCH_ADD,     /**< Add one file number. */
    RT_BATCH_REMOVE,  /**< Remove one file number. */
    RT_BATCH_CLEAR    /**< Reset the selection. */
} RtbbsBatchAction;

/** @brief Parsed fields without an owned copy of the command. */
typedef struct {
    RtbbsBatchAction action; /**< Operation selected by the suffix. */
    const char *text;        /**< Borrowed MATCH or COPY suffix, possibly empty. Otherwise NULL. */
    uint32_t id;             /**< ADD or REMOVE file number, otherwise zero. */
} RtbbsBatchInput;

/**
 * @brief Decode one RTBBS batch command without changing the selection.
 * @param[in] line Borrowed NUL-terminated suffix. NULL implies LIST, an empty string is invalid.
 * @return Action with a borrowed pattern or destination, or a complete file ID.
 *         RT_BATCH_INVALID carries no arguments.
 * @note The caller checks patterns and passes destinations to batch_copy_begin.
 */
RtbbsBatchInput session_batch_input(const char *line);

#endif
