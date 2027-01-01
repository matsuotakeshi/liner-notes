#ifndef ACTIVITY_CORE_H
#define ACTIVITY_CORE_H
#include <stdint.h>

/**
 * @file
 * @brief GATHER, access history and connection control on the board worker.
 *
 * Operations recheck session authority. The text validators have no side
 * effects and grant no access. Inputs must not alias output snapshots.
 * Each required output is caller-owned and cleared on failure.
 */

/** @brief Authenticated identity supplied by the session. */
typedef struct {
    uint32_t user;  /**< Member ID supplied by the session. */
    uint32_t epoch; /**< Authentication generation to recheck. */
} ActivityActor;

/** @brief Admission, validation and storage results. */
typedef enum {
    ACTIVITY_OK,
    ACTIVITY_LOGIN,
    ACTIVITY_REVOKED,
    ACTIVITY_DENIED,
    ACTIVITY_MEMBER_STORAGE,
    ACTIVITY_MODERATION_STORAGE,
    ACTIVITY_PROFILE_STORAGE,
    ACTIVITY_STORAGE,
    ACTIVITY_DISABLED,
    ACTIVITY_INVALID,
    ACTIVITY_NO_MEMBER
} ActivityOutcome;

/** @brief Storage capacity in bytes excluding the terminator. */
#define ACTIVITY_BODY 3000

/** @brief One retained message or an end marker, with no borrowed strings. */
typedef struct {
    uint32_t actor;               /**< Author ID. */
    uint32_t sequence;            /**< Journal sequence, shared with audit entries. */
    uint64_t time;                /**< Journal timestamp. */
    unsigned next;                /**< Next retained offset after a successful row read. */
    int end;                      /**< Nonzero for the position just beyond the last row. */
    char name[33];                /**< Member name copied at read time. */
    char handle[81];              /**< Profile handle copied at read time. */
    char body[ACTIVITY_BODY + 1]; /**< Terminated copy of the retained message. */
} ActivityGather;

/**
 * @brief Validate a single GATHER line without the CRLF ending.
 * @param[in] text Borrowed terminated line or NULL.
 * @return 1 for an empty line or valid chat text within the character limit,
 *         otherwise 0. The complete message check also bounds each line in bytes.
 */
int gather_line_valid(const char *text);

/**
 * @brief Validate a complete GATHER message for admission or replay.
 * @param[in] body Borrowed terminated message or NULL.
 * @return 1 for one to ten valid lines each ending in CRLF and within the
 *         per-line byte limit, otherwise 0.
 */
int activity_gather_valid(const char *body);

/**
 * @brief Recheck access and copy a retained message or the end marker.
 * @param[in] actor Current session identity.
 * @param[in] cursor Offset from the oldest retained row. Eviction shifts offsets.
 * @param[out] out Required snapshot, independent of the repository.
 * @return ACTIVITY_OK for a row or the end marker at count, ACTIVITY_INVALID
 *         past count, or the authorization, availability or storage error.
 */
ActivityOutcome activity_gather_read(const ActivityActor *actor, unsigned cursor,
                                     ActivityGather *out);

/**
 * @brief Check access, retention and message validity before appending.
 * @param[in] actor Current session identity.
 * @param[in] body Borrowed terminated message including final CRLF.
 * @return ACTIVITY_OK on success or the admission, input or storage error.
 */
ActivityOutcome activity_gather_post(const ActivityActor *actor, const char *body);

/** @brief Supported access log views. */
typedef enum { ACTIVITY_HISTORY, ACTIVITY_STATS, ACTIVITY_TABLE } ActivityLogKind;

/** @brief Authorized scope to pass by value to the log reader. */
typedef struct {
    ActivityLogKind kind; /**< Authorized view. */
    uint32_t target;      /**< Resolved member ID for a single-member query. */
    unsigned cursor;      /**< Offset passed on to the reader. */
    int all;              /**< Nonzero for a station-wide query. */
} ActivityLogRequest;

/**
 * @brief Authorize a log request without reading log entries.
 * Station-wide and other-member queries require administrator privileges,
 * public access or the RTBBS compatibility policy.
 * @param[in] actor Current session identity.
 * @param[in] kind Requested view.
 * @param[in] target Member ID, with zero resolving to the actor.
 * @param[in] cursor Position forwarded to the reader.
 * @param[in] all Nonzero to request all members and skip the single-target lookup.
 * @param[out] out Required destination for the authorized request.
 * @return ACTIVITY_OK for an authorized scope or the reason for rejection.
 */
ActivityOutcome activity_userlog(const ActivityActor *actor, ActivityLogKind kind, uint32_t target,
                                 unsigned cursor, int all, ActivityLogRequest *out);

/** @brief Read-only listing and audited administrative requests. */
typedef enum {
    ACTIVITY_CONNECTIONS,
    ACTIVITY_ANNOUNCE,
    ACTIVITY_DISCONNECT,
    ACTIVITY_SHUTDOWN,
    ACTIVITY_CANCEL_SHUTDOWN
} ActivityControlKind;

/** @brief Single-use effect for the runtime after successful admission. */
typedef struct {
    ActivityControlKind kind; /**< Requested runtime operation. */
    uint32_t number;          /**< Operation-specific operand. */
    char text[513];           /**< Owned message or reason, possibly empty. */
} ActivityControl;

/**
 * @brief Authorize an administrator request and audit changes before dispatch.
 * Connection listing is read-only. An audit entry records acceptance only.
 * The runtime still has to find the requested connection or perform the action.
 * @param[in] actor Current session identity.
 * @param[in] kind Requested administrative operation.
 * @param[in] number Numeric operand forwarded for changes.
 * @param[in] text Borrowed terminated message for changes, ignored for listing.
 * @param[out] out Required effect to consume once, immediately after success.
 * @return ACTIVITY_OK for an accepted request or the admission, validation
 *         or storage error.
 */
ActivityOutcome activity_control(const ActivityActor *actor, ActivityControlKind kind,
                                 uint32_t number, const char *text, ActivityControl *out);
#endif
