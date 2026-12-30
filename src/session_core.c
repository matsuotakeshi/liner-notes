#include "session_core.h"
#include "notification_core.h"
#include "bounded_text.h"
#include <string.h>
#include <stdio.h>

/* Both worker paths take their actor and vault grants from the live session.
 * Only ordinary submissions carry board grants and structured output settings. */
static void bind_actor(const SessionCore *s, OperationRequest *q) {
    q->session = s->id;
    q->slot = s->slot;
    q->user = s->user;
    q->user_epoch = s->user_epoch;
    memcpy(q->vault_grants, s->vault_grants, sizeof(q->vault_grants));
}

int session_core_init_ssh_auth(OperationRequest *q, const char *name, const char *proof, int key) {
    memset(q, 0, sizeof(*q));
    size_t user_bytes = bounded_text_length(name, sizeof(q->username));
    size_t proof_bytes = bounded_text_length(proof, sizeof(q->password));
    if (user_bytes == sizeof(q->username) || proof_bytes == sizeof(q->password)) {
        return 0;
    }
    memcpy(q->username, name, user_bytes + 1);
    memcpy(q->password, proof, proof_bytes + 1);
    q->ssh_auth_request = 1;
    q->op = key ? BOARD_SSH_KEY : 'a';
    return 1;
}

void session_core_init_transfer(const SessionCore *s, OperationRequest *q) {
    memset(q, 0, sizeof(*q));
    bind_actor(s, q);
}

/* Ordinary requests carry board grants and presentation settings as well
 * as the identity and vault grants shared with transfer requests. */
static void bind_submission(const SessionCore *s, OperationRequest *q) {
    q->structured = s->structured;
    bind_actor(s, q);
    memcpy(q->board_grants, s->board_grants, sizeof(q->board_grants));
    if (!s->user && q->op == 'P') {
        snprintf(q->username, sizeof(q->username), "%s",
                 *s->guest_handle ? s->guest_handle : "guest");
    }
    if (q->op == 'j' && s->now < s->auth_after) {
        q->action = 't';
    }
}

SessionOperationStatus session_core_submit(SessionCore *s, OperationRequest *q,
                                           SessionOperationPort port) {
    if (!session_core_live(s)) {
        return SESSION_OPERATION_INACTIVE;
    }
    if (s->pending || (s->wake && s->now < s->wake)) {
        return SESSION_OPERATION_BUSY;
    }
    int login_or_registration = q->op == 'a' || q->op == 'g' || q->op == BOARD_SSH_KEY;
    if (s->login_required && !s->user && !login_or_registration) {
        return SESSION_OPERATION_LOGIN_REQUIRED;
    }
    int credential_attempt = login_or_registration || q->op == 'k';
    if (credential_attempt && s->now < s->auth_after) {
        return SESSION_OPERATION_THROTTLED;
    }
    bind_submission(s, q);
    if (!port.enqueue || !port.enqueue(port.context, q)) {
        return SESSION_OPERATION_UNAVAILABLE;
    }
    s->pending = 1;
    if (credential_attempt) {
        session_core_throttle(s, s->now);
    }
    return SESSION_OPERATION_ACCEPTED;
}
void session_core_init(SessionCore *s, unsigned long id, int slot, int boards, int members) {
    memset(s, 0, sizeof(*s));
    s->active = 1;
    s->id = id;
    s->slot = slot;
    s->board_enabled = boards;
    s->member_mode = members;
    s->board = 1;
}
static void clear_identity(SessionCore *s) {
    s->mail_notify_revision = 0;
    s->mail_notify_deny = 0;
    s->previous_login = 0;
    s->user = s->user_epoch = s->current = 0;
    s->board = 1;
    s->username[0] = 0;
    s->member_level = 0;
    s->admin = s->sigop = 0;
    memset(s->board_grants, 0, sizeof(s->board_grants));
    memset(s->vault_grants, 0, sizeof(s->vault_grants));
}
int session_core_logout(SessionCore *s) {
    if (s->pending) {
        return 0;
    }
    clear_identity(s);
    return 1;
}
void session_core_revoke(SessionCore *s) {
    clear_identity(s);
    s->pending = 0;
    s->wake = 0;
    s->closing = 1;
}
/* Keep the actor until the transport saves disconnect preferences. Disposal
 * erases it; revocation is the separate security invalidation path. */
void session_core_abort(SessionCore *s) {
    s->active = 0;
    s->closing = 1;
}
void session_core_close(SessionCore *s) {
    s->closing = 1;
}
void session_core_throttle(SessionCore *s, uint64_t now) {
    s->auth_after = now + 1000;
}

static int tracked_account(uint32_t user) {
    return user && user <= MEMBER_MAX;
}

int session_core_observe_epoch(SessionAccountEpochs *epochs, uint32_t user, uint32_t epoch) {
    if (!tracked_account(user)) {
        return 0;
    }
    if (epochs->latest[user] < epoch) {
        epochs->latest[user] = epoch;
    }
    return 1;
}

static int stale_epoch(const SessionAccountEpochs *epochs, uint32_t user, uint32_t epoch) {
    return tracked_account(user) && epoch < epochs->latest[user];
}

int session_core_account_stale(const SessionAccountEpochs *epochs, const SessionCore *s,
                               uint32_t user) {
    return s->user == user && stale_epoch(epochs, user, s->user_epoch);
}

int session_core_auth_stale(const SessionAccountEpochs *epochs, const SessionCore *s,
                            const OperationResult *r) {
    return s->id == r->session && r->auth > 0 &&
           stale_epoch(epochs, (uint32_t)r->auth, r->user_epoch);
}

int session_core_password_epoch(SessionCore *s, unsigned long session, uint32_t user,
                                uint32_t epoch) {
    if (!session_core_live(s) || s->id != session || !user || s->user != user ||
        epoch < s->user_epoch) {
        return 0;
    }
    s->user_epoch = epoch;
    return 1;
}

void session_core_retain_password_owner(SessionCore *s, const OperationResult *r) {
    if (r->password_changed && tracked_account(r->account_user)) {
        (void)session_core_password_epoch(s, r->session, r->account_user, r->account_epoch);
    }
}

int session_core_mail_notify(SessionCore *s, uint32_t user, int deny, uint32_t revision) {
    if (!notification_mail_applies(s->user, s->mail_notify_revision, user, revision)) {
        return 0;
    }
    s->mail_notify_deny = deny;
    s->mail_notify_revision = revision;
    return 1;
}

int session_core_matches(const SessionCore *s, const OperationResult *r) {
    return session_core_live(s) && s->id == r->session && s->slot == r->slot;
}
int session_core_matches_ssh_auth(const SessionCore *s, const OperationResult *r) {
    return r->ssh_auth_request && s->pending && session_core_matches(s, r);
}

SessionLoginCheck session_core_check_login(const SessionAccountEpochs *epochs, const SessionCore *s,
                                           const OperationResult *r) {
    if (session_core_auth_stale(epochs, s, r)) {
        return (SessionLoginCheck){.revoke = 1};
    }
    if (r->auth > 0 && session_core_matches(s, r)) {
        return (SessionLoginCheck){.history_user = (uint32_t)r->auth};
    }
    return (SessionLoginCheck){0};
}

int session_core_ssh_auth_accepted(const SessionCore *s, const OperationResult *r) {
    return r->auth > 0 && s->user == (uint32_t)r->auth && !s->closing;
}

/* Apply grants and password throttling on successful completion. Unlike
 * the earlier peer scan, GROUPMOVE can report just the actor's new epoch. */
static void complete_access(SessionCore *s, const OperationResult *r, uint64_t now) {
    if (r->password_changed) {
        uint32_t user = r->account_user ? r->account_user : s->user;
        if (session_core_password_epoch(s, r->session, user, r->account_epoch)) {
            session_core_throttle(s, now);
        }
    }
    if (r->service_action == '2') {
        s->auth_after = now;
        if (r->board_grant &&
            r->board_grant < sizeof(s->board_grants) / sizeof(s->board_grants[0])) {
            s->board_grants[r->board_grant] = r->board_revision;
        }
    }
    uint32_t board = r->feedback.grant_board;
    if (r->feedback.file_unlocked && board &&
        board < sizeof(s->vault_grants) / sizeof(s->vault_grants[0])) {
        s->vault_grants[board] = r->feedback.grant_revision;
    }
}

int session_core_complete_mode(SessionCore *s, const OperationResult *r, uint64_t now,
                               int keep_position) {
    if (!session_core_matches(s, r)) {
        return 0;
    }
    s->now = now;
    s->pending = 0;
    if (r->revoked) {
        session_core_revoke(s);
        return 1;
    }
    if (r->auth) {
        clear_identity(s);
        session_core_throttle(s, now);
        if (r->auth > 0) {
            s->user = (uint32_t)r->auth;
            s->user_epoch = r->user_epoch;
            s->member_level = (unsigned)r->member_level;
            s->previous_login = r->previous_login;
            snprintf(s->username, sizeof(s->username), "%s", r->chat_login);
            s->admin = !!r->chat_admin;
        }
    }
    if (r->sigop >= 0) {
        s->sigop = r->sigop;
    }
    if (r->feedback.failed) {
        return 1;
    }
    complete_access(s, r, now);
    if (!keep_position) {
        if (r->board) {
            s->board = r->board;
            s->current = 0;
        }
        if (r->selected) {
            s->current = r->selected;
        }
    }
    return 1;
}
int session_core_complete(SessionCore *s, const OperationResult *r, uint64_t now) {
    return session_core_complete_mode(s, r, now, 0);
}
SessionResultView session_core_result(const OperationResult *r) {
    SessionResultView view = {0};
    if (r->revoked) {
        view.status = SESSION_RESULT_REVOKED;
        return view;
    }
    if (r->feedback.failed) {
        view.status = SESSION_RESULT_FAILED;
        return view;
    }
    view.status = SESSION_RESULT_OK;
    view.effects = &r->feedback;
    if (r->page.kind != OPERATION_PAGE_NONE) {
        view.page = &r->page;
    }
    if (r->sequence) {
        view.sequence_next = r->sequence_next;
    }
    if (r->content.kind) {
        view.content = &r->content;
        view.body = r->draft_body;
        view.attachments = &r->mail_attachments;
    }
    return view;
}
SessionResultView session_core_receive(SessionCore *s, const OperationResult *r, uint64_t now,
                                       int keep_position) {
    if (!session_core_complete_mode(s, r, now, keep_position)) {
        SessionResultView ignored = {.status = SESSION_RESULT_IGNORED};
        return ignored;
    }
    return session_core_result(r);
}
