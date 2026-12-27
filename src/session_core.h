#ifndef SESSION_CORE_H
#define SESSION_CORE_H
#include "app_limits.h"
#include "operation.h"
#include <stdint.h>
typedef struct {
    unsigned long id;
    int slot;
    int active;
    int structured; /* opt-in structured content in worker completions */
    int login_required;
    int board_enabled;
    int member_mode;
    uint64_t connected_at;
    uint64_t previous_login;
    char guest_handle[33];
    uint64_t now;
    uint64_t wake;
    uint64_t auth_after;
    int closing;
    int pending;
    uint32_t board_grants[1025];
    uint32_t vault_grants[1025];
    uint32_t current;
    uint32_t user;
    uint32_t board;
    uint32_t user_epoch, mail_notify_revision;
    int mail_notify_deny;
    unsigned member_level;
    int admin, sigop;
    char username[33];
} SessionCore;
/** One zero-initialized table per event loop, never per connection.
 * Keep this member-sized array in static or heap storage. */
typedef struct {
    uint32_t latest[MEMBER_MAX + 1];
} SessionAccountEpochs;

/** Record a committed account change. Return one to scan peers for any valid
 * member, including duplicate or older notifications. Never lower an epoch. */
int session_core_observe_epoch(SessionAccountEpochs *epochs, uint32_t user, uint32_t epoch);

/** After looking up the result slot, apply an explicit password change to
 * the live initiator before checking peers for revocation. No reply delivery
 * or throttle changes here. The slot may have been reused. */
void session_core_retain_password_owner(SessionCore *s, const OperationResult *r);

/** Check only a peer of the affected account, including a closing session. */
int session_core_account_stale(const SessionAccountEpochs *epochs, const SessionCore *s,
                               uint32_t user);

/** Check a login reply after slot lookup, before accepting the new identity.
 * A zero result does not authorize the reply. Normal routing checks still apply. */
int session_core_auth_stale(const SessionAccountEpochs *epochs, const SessionCore *s,
                            const OperationResult *r);

/* Single event-loop owner. Queue copies the request synchronously; no pointer is
 * retained. Domain workers still validate epoch, account state and ACL. */
typedef struct {
    void *context;
    int (*enqueue)(void *, const OperationRequest *);
} SessionOperationPort;
typedef enum {
    SESSION_OPERATION_ACCEPTED,
    SESSION_OPERATION_INACTIVE,
    SESSION_OPERATION_BUSY,
    SESSION_OPERATION_THROTTLED,
    SESSION_OPERATION_UNAVAILABLE,
    SESSION_OPERATION_LOGIN_REQUIRED
} SessionOperationStatus;
/** True while the session can still handle events. This does not imply that
 * a user is signed in, the worker is idle or the transport can accept input. */
static inline int session_core_live(const SessionCore *s) {
    return s->active && !s->closing;
}

/** Build an SSH login request in fresh caller-owned storage. Inputs are borrowed
 * from the transport and must not alias the destination. A nonzero key selects
 * the transport-verified public key proof. This does not authenticate a member.
 * @return Zero with an empty request if either input is absent or does not fit.
 *         After success the caller must erase the request even if submission fails.
 */
int session_core_init_ssh_auth(OperationRequest *q, const char *name, const char *proof, int key);

/** Initialize caller-owned transfer helper storage with the current actor and vault grants.
 * No board grants, output mode or pending state are inherited. This does not enqueue
 * a request or authorize it. The worker still checks the account epoch and ACL.
 */
void session_core_init_transfer(const SessionCore *s, OperationRequest *q);

SessionOperationStatus session_core_submit(SessionCore *, OperationRequest *, SessionOperationPort);
/* Event-loop owner only. Init starts a fresh identity, not an authenticated user. */
void session_core_init(SessionCore *, unsigned long id, int slot, int boards, int members);
/** Apply a committed preference for the current account. Return zero without
 * changing state for a different account or an older revision. */
int session_core_mail_notify(SessionCore *s, uint32_t user, int deny, uint32_t revision);
int session_core_matches(const SessionCore *, const OperationResult *);
int session_core_matches_ssh_auth(const SessionCore *, const OperationResult *);

/* After slot lookup and before completion. A stale login takes precedence.
 * A nonzero history_user requests a lookup, never authorization. */
typedef struct {
    int revoke;
    uint32_t history_user;
} SessionLoginCheck;

SessionLoginCheck session_core_check_login(const SessionAccountEpochs *epochs, const SessionCore *s,
                                           const OperationResult *r);

/** Only for an SSH reply claimed by session_core_matches_ssh_auth before dispatch.
 * After dispatch the pending flag has been cleared. Check the resulting identity. */
int session_core_ssh_auth_accepted(const SessionCore *s, const OperationResult *r);

/* Complete atomically validates routing and applies identity, grants, password
 * epoch and position. keep_position is for cancelling a queued read; it cannot
 * suppress revocation or identity changes. No presentation text is inspected. */
int session_core_complete(SessionCore *, const OperationResult *, uint64_t now);
int session_core_complete_mode(SessionCore *, const OperationResult *, uint64_t now,
                               int keep_position);
/* No logout while a worker request is outstanding. Revoke always invalidates. */
int session_core_logout(SessionCore *);
void session_core_revoke(SessionCore *);
void session_core_abort(SessionCore *);
void session_core_close(SessionCore *);
void session_core_throttle(SessionCore *, uint64_t now);
int session_core_password_epoch(SessionCore *, unsigned long session, uint32_t user,
                                uint32_t epoch);
/* Borrowed typed projection; unavailable/failed payloads are never exposed.
 * The trusted worker owns the result; the view expires when it is reused.
 * Rendering legacy text and UI navigation prompts belong to adapters. */
typedef enum {
    SESSION_RESULT_OK,
    SESSION_RESULT_FAILED,
    SESSION_RESULT_REVOKED,
    SESSION_RESULT_IGNORED
} SessionResultStatus;
typedef struct {
    SessionResultStatus status;
    const OperationFeedback *effects;
    const OperationContent *content;
    const OperationPage *page;
    uint32_t sequence_next;
    const char *body;
    const MailAttachments *attachments;
} SessionResultView;
SessionResultView session_core_result(const OperationResult *);
/* Preferred headless receive: no payload is returned for a stale completion. */
SessionResultView session_core_receive(SessionCore *, const OperationResult *, uint64_t now,
                                       int keep_position);
#endif
