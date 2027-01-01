/** @file
 * @brief Session-local GATHER and SYSOP mail transitions without storage or transport.
 */
#ifndef MESSAGE_FLOW_CORE_H
#define MESSAGE_FLOW_CORE_H
#include <stddef.h>
#include <stdint.h>
/** Legacy values shared by the session mode and the outstanding request. */
enum {
    GATHER_IDLE = 0,           /**< No active mode or no outstanding request. */
    GATHER_READ_THEN_EDIT = 1, /**< Open the editor after the last page. */
    GATHER_READ_ONLY = 2,      /**< Return to the menu after the last page. */
    GATHER_POSTING = 3         /**< Await the result of saving a draft. */
};
/** Session-event-loop state. The draft remains owned by the caller. */
typedef struct {
    int mode;        /**< Active reading or editing mode. */
    int pending;     /**< Accepted operation awaiting a session-checked result. */
    uint32_t cursor; /**< Next page or zero when done reading. */
    unsigned lines;  /**< Number of accepted draft lines. */
} GatherFlow;

/** @brief Action decoded by the adapter before applying page or draft rules. */
typedef enum {
    GATHER_INPUT_TEXT,
    GATHER_INPUT_NEXT,
    GATHER_INPUT_FINISH,
    GATHER_INPUT_QUIT,
    GATHER_INPUT_CANCEL
} GatherInput;

/** @brief Action to perform on the current page or caller-owned draft. */
typedef enum {
    GATHER_NO_EFFECT,
    GATHER_NEXT_PAGE,
    GATHER_EDIT,
    GATHER_CLOSED,
    GATHER_ABORTED,
    GATHER_EMPTY,
    GATHER_INVALID,
    GATHER_POST,
    GATHER_SAVED,
    GATHER_FAILED
} GatherEffect;

/** @brief Worker result category for one accepted operation. */
typedef enum { GATHER_RESPONSE_OTHER, GATHER_RESPONSE_PAGE, GATHER_RESPONSE_SAVED } GatherResponse;

/**
 * @brief Record one read submission before handling its result.
 * @param[in,out] g Session flow with no outstanding request.
 * @param[in] read_only Nonzero to close after reading, zero to edit afterwards.
 * @param[in] accepted Nonzero if queued. Rejection leaves no pending request.
 */
void gather_flow_read_submitted(GatherFlow *g, int read_only, int accepted);

/**
 * @brief Record a post submission without discarding the draft.
 * @param[in,out] g Session flow with no outstanding request.
 * @param[in] accepted Nonzero if queued. Rejection permits retry.
 */
void gather_flow_post_submitted(GatherFlow *g, int accepted);
/**
 * @brief Route a line to the current page or draft and return the next action.
 * @param g Current session's flow state.
 * @param input Parsed action. Navigation keys become text while composing.
 * @param text Input line, disjoint from the terminated caller-owned body.
 * @param line_valid Activity Core validation result, used only for draft lines.
 * @param body Changed only on append. Caller clears the draft on EDIT, ABORTED or SAVED.
 * @param capacity Buffer size in bytes, including the terminating NUL.
 * @return Requested session effect. Rejection leaves draft and line count intact.
 */
GatherEffect gather_flow_input(GatherFlow *g, GatherInput input, const char *text, int line_valid,
                               char *body, size_t capacity);

/**
 * @brief Consume a pending result once after the caller verifies session and slot.
 * @param[in,out] g Session reading and submission state.
 * @param[in] response Result matched to the submitted operation by the caller.
 * @param[in] next Continuation cursor for a page, zero at the last page.
 * @return Next effect or GATHER_NO_EFFECT for a continued page or no pending work.
 *         Failed posts retain the line count for retry.
 */
GatherEffect gather_flow_complete(GatherFlow *g, GatherResponse response, uint32_t next);

/** @brief Pending send flag and earliest next submission time in milliseconds. */
typedef struct {
    int pending;    /**< Request accepted and awaiting completion. */
    uint64_t after; /**< Earliest next send time in milliseconds. */
} SysopMailFlow;

/** @brief Session response to a SYSOP mail completion. */
typedef enum { SYSOP_MAIL_NONE, SYSOP_MAIL_RETRY, SYSOP_MAIL_SENT } SysopMailEffect;

/**
 * @brief Check only the cooldown. The caller separately tracks pending requests.
 * @param[in] m Current session's mail state.
 * @param[in] now Session clock in milliseconds.
 * @return Nonzero at or after the earliest permitted send time.
 */
int sysop_mail_ready(const SysopMailFlow *m, uint64_t now);

/**
 * @brief Check the legacy title byte and control limits.
 * @param[in] title Borrowed terminated title or NULL.
 * @return 1 for 1 to 80 bytes without C0 controls or DEL, otherwise 0.
 */
int sysop_mail_title_valid(const char *title);

/**
 * @brief Track the result of queuing one send request.
 * @param[in,out] m Session mail state.
 * @param[in] accepted Nonzero if queued, zero to leave no pending request.
 */
void sysop_mail_submitted(SysopMailFlow *m, int accepted);

/**
 * @brief Consume one send result and start a 30-second cooldown only on success.
 * @param[in,out] m Session state for the matched request.
 * @param[in] sent Nonzero when the worker confirmed success.
 * @param[in] now Session clock in milliseconds at completion.
 * @return SYSOP_MAIL_NONE without a pending send, otherwise SYSOP_MAIL_SENT
 *         on success or SYSOP_MAIL_RETRY without advancing the deadline.
 */
SysopMailEffect sysop_mail_complete(SysopMailFlow *m, int sent, uint64_t now);
#endif
