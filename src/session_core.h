#ifndef SESSION_CORE_H
#define SESSION_CORE_H
#include "app_limits.h"
#include "operation.h"
#include <stdint.h>

/**
 * @file
 * @brief Single event-loop owner of connection identity and worker routing.
 *
 * Pointers are borrowed for the call unless a result view is returned. The queue
 * copies a request synchronously. Workers still check epochs, account state
 * and access rights. A routing match alone cannot authorize an operation.
 */

/** @brief State of one connection, including the current actor and cached grants. */
typedef struct {
    unsigned long id;              /**< Connection identity independent of the reusable slot. */
    int slot;                      /**< Worker result routing slot. */
    int active;                    /**< Connection is allocated and has not been aborted. */
    int structured;                /**< Request structured content in worker completions. */
    int login_required;            /**< Require login before ordinary submissions. */
    int board_enabled;             /**< Station has board support enabled. */
    int member_mode;               /**< Station has member support enabled. */
    uint64_t connected_at;         /**< Connection clock origin in milliseconds. */
    uint64_t previous_login;       /**< Prior login timestamp supplied by the worker. */
    char guest_handle[33];         /**< Optional posting name for a guest. */
    uint64_t now;                  /**< Current event-loop time in milliseconds. */
    uint64_t wake;                 /**< Delay deadline in milliseconds, or zero. */
    uint64_t auth_after;           /**< Earliest next credential attempt in milliseconds. */
    int closing;                   /**< No further operations or completions may be accepted. */
    int pending;                   /**< A submitted request awaits completion. */
    uint32_t board_grants[1025];   /**< Board access revisions indexed by board. */
    uint32_t vault_grants[1025];   /**< File access revisions indexed by board. */
    uint32_t current;              /**< Selected article ID, or zero. */
    uint32_t user;                 /**< Authenticated member ID, or zero. */
    uint32_t board;                /**< Current board, initially one. */
    uint32_t user_epoch;           /**< Session epoch for the authenticated member. */
    uint32_t mail_notify_revision; /**< Latest applied mail preference revision. */
    int mail_notify_deny;          /**< Current preference to decline mail notices. */
    unsigned member_level;         /**< Member level from the login result. */
    int admin;                     /**< Administrator flag from the login result. */
    int sigop;                     /**< Board operator state supplied by the worker. */
    char username[33];             /**< Copied login name, cleared with the identity. */
} SessionCore;

/**
 * @brief One zero-initialized table per event loop, never per connection.
 * Keep this member-sized array in static or heap storage.
 */
typedef struct {
    uint32_t latest[MEMBER_MAX + 1]; /**< Highest observed epoch per member ID. */
} SessionAccountEpochs;

/**
 * @brief Record a committed account change without lowering the observed epoch.
 * @param[in,out] epochs Shared event-loop table.
 * @param[in] user Affected member ID.
 * @param[in] epoch Committed account epoch.
 * @return One to scan peers for any valid ID, even for duplicate or older reports.
 */
int session_core_observe_epoch(SessionAccountEpochs *epochs, uint32_t user, uint32_t epoch);

/**
 * @brief Apply a password change to the live initiator before the peer scan.
 * This step neither delivers a reply nor changes the throttle.
 * @param[in,out] s Session found by slot lookup. The slot may have been reused.
 * @param[in] r Worker notification with the explicit affected account.
 */
void session_core_retain_password_owner(SessionCore *s, const OperationResult *r);

/**
 * @brief Compare an affected peer with the latest known epoch.
 * @param[in] epochs Shared event-loop table.
 * @param[in] s Session to check, including one already closing.
 * @param[in] user Affected member ID.
 * @return One only for a matching tracked account with an older session epoch.
 */
int session_core_account_stale(const SessionAccountEpochs *epochs, const SessionCore *s,
                               uint32_t user);

/**
 * @brief Check a login reply after slot lookup and before accepting an identity.
 * @param[in] epochs Shared event-loop table.
 * @param[in] s Session in the selected slot.
 * @param[in] r Worker reply.
 * @return One for an older login epoch on this connection. Zero does not authorize
 *         the reply or replace the normal routing checks.
 */
int session_core_auth_stale(const SessionAccountEpochs *epochs, const SessionCore *s,
                            const OperationResult *r);

/** @brief Synchronous queue handoff owned by the event loop. */
typedef struct {
    void *context;                                    /**< Opaque queue state passed to enqueue. */
    int (*enqueue)(void *, const OperationRequest *); /**< Return nonzero after copying. */
} SessionOperationPort;

/** @brief Submission outcome, independent of the eventual worker result. */
typedef enum {
    SESSION_OPERATION_ACCEPTED,      /**< Queue accepted the request. */
    SESSION_OPERATION_INACTIVE,      /**< Session is inactive or closing. */
    SESSION_OPERATION_BUSY,          /**< A request is pending or a delay is active. */
    SESSION_OPERATION_THROTTLED,     /**< Credential retry deadline has not elapsed. */
    SESSION_OPERATION_UNAVAILABLE,   /**< No queue or queue refused the request. */
    SESSION_OPERATION_LOGIN_REQUIRED /**< A member operation requires login. */
} SessionOperationStatus;

/**
 * @brief Determine whether the session can still handle events.
 * @param[in] s Session to inspect.
 * @return Nonzero while active and not closing. This implies neither a signed-in
 *         user, an idle worker nor a transport ready for input.
 */
static inline int session_core_live(const SessionCore *s) {
    return s->active && !s->closing;
}

/**
 * @brief Build an SSH login request without authenticating a member.
 * @param[out] q Fresh caller-owned storage distinct from the borrowed inputs.
 * @param[in] name Login name from the transport.
 * @param[in] proof Password or transport-verified public key proof.
 * @param[in] key Nonzero selects the public key path.
 * @return One on success, zero with a cleared request for a missing or oversized input.
 * @warning Erase a successfully built request even if submission fails.
 */
int session_core_init_ssh_auth(OperationRequest *q, const char *name, const char *proof, int key);

/**
 * @brief Initialize a transfer request without enqueueing or authorizing it.
 * @param[in] s Source of the actor, connection identity and vault grants only.
 * @param[out] q Caller-owned request. Board grants and output mode are cleared.
 */
void session_core_init_transfer(const SessionCore *s, OperationRequest *q);

/**
 * @brief Apply session admission checks and submit a synchronous copy to the queue.
 * @param[in,out] s Event-loop session. Only successful enqueue sets pending.
 * @param[in,out] q Request updated with trusted session fields before calling the queue.
 * @param[in] port Queue callback and borrowed context.
 * @return Submission status. A refused enqueue may still leave the request updated.
 */
SessionOperationStatus session_core_submit(SessionCore *s, OperationRequest *q,
                                           SessionOperationPort port);

/**
 * @brief Start a fresh, unauthenticated connection on board one.
 * @param[out] s Storage to reset on the event-loop thread.
 * @param[in] id New connection identity.
 * @param[in] slot Reusable slot for worker routing.
 * @param[in] boards Station board setting.
 * @param[in] members Station member setting.
 */
void session_core_init(SessionCore *s, unsigned long id, int slot, int boards, int members);

/**
 * @brief Apply a committed notification preference for the current account.
 * @param[in,out] s Target session.
 * @param[in] user Member whose preference changed.
 * @param[in] deny New denial flag.
 * @param[in] revision Committed preference revision.
 * @return One on application, zero for a missing or different member or an older revision.
 */
int session_core_mail_notify(SessionCore *s, uint32_t user, int deny, uint32_t revision);

/**
 * @brief Check routing without consuming a reply.
 * @param[in] s Session to inspect.
 * @param[in] r Worker reply.
 * @return Nonzero for a live session matching both connection ID and slot.
 */
int session_core_matches(const SessionCore *s, const OperationResult *r);

/**
 * @brief Check an SSH authentication reply before dispatch clears pending.
 * @param[in] s Session to inspect.
 * @param[in] r Worker reply.
 * @return Nonzero for a matching pending SSH authentication reply.
 */
int session_core_matches_ssh_auth(const SessionCore *s, const OperationResult *r);

/** @brief Pre-dispatch login decision after slot lookup. */
typedef struct {
    int revoke;            /**< A stale login takes precedence over history lookup. */
    uint32_t history_user; /**< Nonzero requests history lookup only, never authorization. */
} SessionLoginCheck;

/**
 * @brief Determine whether to revoke or obtain prior login history.
 * @param[in] epochs Shared event-loop table.
 * @param[in] s Session in the selected slot.
 * @param[in] r Worker reply before dispatch.
 * @return Login decision with both fields zero if no action is needed.
 */
SessionLoginCheck session_core_check_login(const SessionAccountEpochs *epochs, const SessionCore *s,
                                           const OperationResult *r);

/**
 * @brief Check the resulting identity after dispatch has cleared pending.
 * @param[in] s Session after dispatch.
 * @param[in] r Reply previously matched by session_core_matches_ssh_auth.
 * @return Nonzero if the positive login matches the current user and the session is not closing.
 */
int session_core_ssh_auth_accepted(const SessionCore *s, const OperationResult *r);

/**
 * @brief Apply a completion with normal position updates.
 * @param[in,out] s Event-loop session.
 * @param[in] r Worker reply.
 * @param[in] now Event-loop time in milliseconds.
 * @return One if routed, including failure or revocation, otherwise zero.
 */
int session_core_complete(SessionCore *s, const OperationResult *r, uint64_t now);

/**
 * @brief Validate routing and apply identity, grants, password epoch and position.
 * @param[in,out] s Event-loop session.
 * @param[in] r Worker reply. No presentation text is inspected.
 * @param[in] now Event-loop time in milliseconds.
 * @param[in] keep_position Nonzero skips navigation after a cancelled queued read.
 *        It cannot suppress revocation or identity changes.
 * @return One for a routed result, zero when ignored without changing the session.
 */
int session_core_complete_mode(SessionCore *s, const OperationResult *r, uint64_t now,
                               int keep_position);

/**
 * @brief Clear the identity and grants without closing the connection.
 * @param[in,out] s Session to sign out.
 * @return Zero without changes while a worker request is pending, otherwise one.
 */
int session_core_logout(SessionCore *s);

/**
 * @brief Invalidate identity and grants, clear pending and delay, then start closing.
 * @param[in,out] s Session to revoke, even if a worker request is outstanding.
 */
void session_core_revoke(SessionCore *s);

/**
 * @brief Mark inactive and closing while retaining the actor for disconnect preferences.
 * @param[in,out] s Aborted session. Disposal must still erase its identity.
 */
void session_core_abort(SessionCore *s);

/**
 * @brief Start closing without erasing the actor or clearing pending.
 * @param[in,out] s Session to close.
 */
void session_core_close(SessionCore *s);

/**
 * @brief Set the next credential attempt deadline one second ahead.
 * @param[in,out] s Session to throttle.
 * @param[in] now Event-loop time in milliseconds.
 */
void session_core_throttle(SessionCore *s, uint64_t now);

/**
 * @brief Advance or retain the epoch for the live password-change initiator.
 * @param[in,out] s Session found by slot lookup.
 * @param[in] session Initiating connection ID.
 * @param[in] user Affected member ID.
 * @param[in] epoch Committed epoch.
 * @return One for a matching live owner and nondecreasing epoch, zero otherwise.
 */
int session_core_password_epoch(SessionCore *s, unsigned long session, uint32_t user,
                                uint32_t epoch);

/** @brief Result disposition for adapters. Only success exposes payloads. */
typedef enum {
    SESSION_RESULT_OK,      /**< Worker result available. */
    SESSION_RESULT_FAILED,  /**< Worker reported failure. */
    SESSION_RESULT_REVOKED, /**< Identity revoked. */
    SESSION_RESULT_IGNORED  /**< Routing mismatch or inactive session. */
} SessionResultStatus;

/**
 * @brief Typed projection borrowed until the worker result is reused or released.
 * Rendering legacy text and navigation prompts belongs to adapters.
 */
typedef struct {
    SessionResultStatus status;         /**< Outcome to check before consuming any payload. */
    const OperationFeedback *effects;   /**< Feedback on success. */
    const OperationContent *content;    /**< Optional typed content. */
    const OperationPage *page;          /**< Optional typed page, independent of content. */
    uint32_t sequence_next;             /**< Continuation when supplied, otherwise zero. */
    const char *body;                   /**< Borrowed draft body storage when content is present. */
    const MailAttachments *attachments; /**< Mail selection when content is present. */
} SessionResultView;

/**
 * @brief Project a trusted result without checking routing or changing state.
 * @param[in] r Worker-owned result.
 * @return Borrowed view without payload for a failed or revoked result.
 */
SessionResultView session_core_result(const OperationResult *r);

/**
 * @brief Route a completion and return its typed view in one event-loop operation.
 * @param[in,out] s Session selected by slot.
 * @param[in] r Worker-owned result.
 * @param[in] now Event-loop time in milliseconds.
 * @param[in] keep_position Nonzero skips normal navigation as in session_core_complete_mode.
 * @return Borrowed view or SESSION_RESULT_IGNORED without payload for a stale route.
 */
SessionResultView session_core_receive(SessionCore *s, const OperationResult *r, uint64_t now,
                                       int keep_position);
#endif
