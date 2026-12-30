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
    int mode, pending;
    uint32_t cursor;
    unsigned lines;
} GatherFlow;
typedef enum {
    GATHER_INPUT_TEXT,
    GATHER_INPUT_NEXT,
    GATHER_INPUT_FINISH,
    GATHER_INPUT_QUIT,
    GATHER_INPUT_CANCEL
} GatherInput;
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
typedef enum { GATHER_RESPONSE_OTHER, GATHER_RESPONSE_PAGE, GATHER_RESPONSE_SAVED } GatherResponse;
/** Track the requested reading mode only if the queue accepted the request. */
void gather_flow_read_submitted(GatherFlow *g, int read_only, int accepted);
/** Track an accepted post without discarding the draft on queue rejection. */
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
/** Consume a pending result once. Caller must first verify the session and slot. */
GatherEffect gather_flow_complete(GatherFlow *g, GatherResponse response, uint32_t next);

typedef struct {
    int pending;
    uint64_t after;
} SysopMailFlow;
typedef enum { SYSOP_MAIL_NONE, SYSOP_MAIL_RETRY, SYSOP_MAIL_SENT } SysopMailEffect;
int sysop_mail_ready(const SysopMailFlow *, uint64_t now);
/* Same 1..80 byte/control-character rule as the legacy title adapter. */
int sysop_mail_title_valid(const char *);
void sysop_mail_submitted(SysopMailFlow *, int accepted);
SysopMailEffect sysop_mail_complete(SysopMailFlow *, int sent, uint64_t now);
#endif
