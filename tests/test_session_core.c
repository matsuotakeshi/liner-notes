#include "session_core.h"
#include "preference_protocol.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
typedef struct {
    unsigned calls;
    int accept;
    BoardRequest *copy;
} Queue;
static int enqueue(void *context, const BoardRequest *q) {
    Queue *v = context;
    v->calls++;
    *v->copy = *q;
    return v->accept;
}
/** Never inherit the format left in a recycled request. Busy requests are not bound. */
static void submission_format(void) {
    static OperationRequest request, copy;
    Queue queue = {0, 1, &copy};
    SessionOperationPort port = {&queue, enqueue};
    for (int format = 0; format < 2; format++) {
        SessionCore s = {.active = 1, .structured = format, .id = 61, .user = 7};
        request.op = 'R';
        request.structured = !format;
        assert(session_core_submit(&s, &request, port) == SESSION_OPERATION_ACCEPTED);
        assert(s.pending && request.structured == format && copy.structured == format);
        request.structured = !format;
        assert(session_core_submit(&s, &request, port) == SESSION_OPERATION_BUSY);
        assert(request.structured == !format && s.structured == format);
        s.pending = 0;
        queue.accept = 0;
        assert(session_core_submit(&s, &request, port) == SESSION_OPERATION_UNAVAILABLE);
        assert(!s.pending && copy.structured == format && s.structured == format);
        queue.accept = 1;
    }
    assert(queue.calls == 4);
}

/* These are the legacy request fields, independent of the worker decoder. */
static void preference_fields(BoardRequest *q) {
    for (int language = 0; language <= 1; language++) {
        for (int pager = 0; pager <= 1; pager++) {
            memset(q, 0, sizeof(*q));
            q->op = 'V';
            q->number = 1;
            q->user = 7;
            q->user_epoch = 11;
            PreferenceRecord record = {.language = language,
                                       .pager = pager,
                                       .editor = 1,
                                       .columns = 107,
                                       .rows = 33,
                                       .aux = 5};
            preference_encode_fields(q, &record);
            assert(q->op == 'V' && q->number == 1 && q->user == 7 && q->user_epoch == 11);
            assert(q->cursor == (uint32_t)language && !strcmp(q->title, pager ? "1" : "0"));
            assert(q->scope == 1 && q->audit_article == 107 && q->audit_actor == 33);
            assert(q->ui_aux == 5);
            MemberPreferences out = {.present = 1, .language = -1, .pager = -1};
            assert(preference_decode_fields(q, &out));
            assert(!out.present && out.language == language && out.pager == pager);
            assert(out.editor == 1 && out.columns == 107 && out.rows == 33 && out.aux == 5);
        }
    }
    memset(q, 0, sizeof(*q));
    puts("PASS: all four language and pager combinations retain independent request fields");
}

static unsigned check_pager_bytes(BoardRequest *q, size_t index) {
    unsigned accepted = 0;
    for (unsigned byte = 0; byte <= 255; byte++) {
        for (int extra = 0; extra < 2; extra++) {
            q->title[0] = (char)byte;
            q->title[1] = extra ? '0' : 0;
            MemberPreferences out = {
                .present = 1,
                .language = 2,
                .pager = 3,
                .editor = 1,
                .columns = 80,
                .rows = 24,
                .aux = 5,
            };
            if (index < 2 && (byte == '0' || byte == '1') && !extra) {
                assert(preference_decode_fields(q, &out));
                assert(!out.present && out.language == (int)index && out.pager == (int)byte - '0');
                accepted++;
            } else {
                assert(!preference_decode_fields(q, &out));
                assert(out.present && out.language == 2 && out.pager == 3);
                assert(out.editor == 1 && out.columns == 80 && out.rows == 24 && out.aux == 5);
            }
        }
    }
    return accepted;
}

static void preference_payload_bounds(BoardRequest *q) {
    assert(BOARD_PREFERENCES == 'V' && BOARD_PREF_QUERY == 0 && BOARD_PREF_SAVE == 1);
    assert(BOARD_PREF_LOAD == 2 && BOARD_PREF_UI_QUERY == 3 && BOARD_PREF_UI_SAVE == 4);
    assert(BOARD_PREF_LANGUAGE_SAVE == 5 && BOARD_PREF_SAVE_THEME == 6);
    const uint32_t cursors[] = {0, 1, 2, UINT32_C(2147483648), UINT32_MAX};
    q->op = BOARD_PREFERENCES;
    q->number = BOARD_PREF_SAVE;
    unsigned accepted = 0;
    for (size_t i = 0; i < sizeof(cursors) / sizeof(*cursors); i++) {
        q->cursor = cursors[i];
        accepted += check_pager_bytes(q, i);
    }
    assert(accepted == 4);
    memset(q, 0, sizeof(*q));
    puts("PASS: preference selectors and exact language/pager payload bounds");
}

/* Only the connection that changed its password may adopt the new epoch.
 * A reused slot may belong to the same member but a different session. */
static void password_owner(void) {
    SessionCore owner = {.active = 1, .id = 91, .slot = 2, .user = 7, .user_epoch = 11};
    assert(!session_core_password_epoch(&owner, 90, 7, 12));
    assert(!session_core_password_epoch(&owner, 91, 8, 12));
    assert(!session_core_password_epoch(&owner, 91, 7, 10));
    owner.closing = 1;
    assert(!session_core_password_epoch(&owner, 91, 7, 12));
    owner.closing = 0;
    owner.active = 0;
    assert(!session_core_password_epoch(&owner, 91, 7, 12));
    assert(owner.user_epoch == 11);
    owner.active = 1;
    assert(session_core_password_epoch(&owner, 91, 7, 12));
    assert(session_core_password_epoch(&owner, 91, 7, 12));
    assert(owner.user_epoch == 12);
    puts("PASS: password epoch belongs to the live initiating session, even after slot reuse");
}

/* A valid notification always requests a peer scan, even on a repeated or
 * delayed completion. A stale login cannot revoke a different session. */
static void account_epochs(OperationResult *r) {
    SessionAccountEpochs *epochs = calloc(1, sizeof(*epochs));
    assert(epochs);
    SessionCore s = {.id = 31, .user = MEMBER_MAX, .user_epoch = 10};
    assert(!session_core_observe_epoch(epochs, 0, 10));
    assert(!session_core_observe_epoch(epochs, MEMBER_MAX + 1, 10));
    assert(!session_core_observe_epoch(epochs, UINT32_MAX, 10));
    assert(session_core_observe_epoch(epochs, 1, 0));
    assert(!session_core_account_stale(epochs, &s, MEMBER_MAX));
    assert(session_core_observe_epoch(epochs, MEMBER_MAX, 11));
    assert(session_core_observe_epoch(epochs, MEMBER_MAX, 11));
    assert(session_core_observe_epoch(epochs, MEMBER_MAX, 9));
    assert(session_core_account_stale(epochs, &s, MEMBER_MAX));
    assert(!session_core_account_stale(epochs, &s, 1));
    s.user_epoch = 11;
    assert(!session_core_account_stale(epochs, &s, MEMBER_MAX));

    r->session = s.id;
    r->user_epoch = 10;
    const int unrelated[] = {-1, 0, 1, MEMBER_MAX + 1};
    for (size_t i = 0; i < sizeof(unrelated) / sizeof(unrelated[0]); ++i) {
        r->auth = unrelated[i];
        assert(!session_core_auth_stale(epochs, &s, r));
    }
    r->auth = MEMBER_MAX;
    assert(session_core_auth_stale(epochs, &s, r));
    r->session++;
    assert(!session_core_auth_stale(epochs, &s, r));
    r->session = s.id;
    r->user_epoch = 11;
    assert(!session_core_auth_stale(epochs, &s, r));
    free(epochs);
    memset(r, 0, sizeof(*r));
    puts("PASS: account epoch high water, delayed login and connection reuse");
}

/* The origin advances before a scan of the affected account. Completion
 * separately throttles successful changes, including actor-only GROUPMOVE. */
static void password_notices(OperationResult *r) {
    SessionAccountEpochs *epochs = calloc(1, sizeof(*epochs));
    assert(epochs);
    for (unsigned mask = 0; mask < 128; mask++) {
        SessionCore s = {
            .active = 1, .pending = 1, .slot = 4, .id = 81, .user = MEMBER_MAX, .user_epoch = 10};
        SessionCore peer = {.user = MEMBER_MAX, .user_epoch = 10};
        epochs->latest[MEMBER_MAX] = 0;
        r->slot = s.slot;
        r->session = mask & 1 ? 82 : 81;
        r->password_changed = !!(mask & 2);
        r->account_user = mask & 4 ? 0 : MEMBER_MAX;
        r->account_epoch = mask & 8 ? 9 : 11;
        r->feedback.failed = !!(mask & 16);
        r->service_action = mask & 32 ? '2' : 0;
        s.closing = !!(mask & 64);
        int live = !(mask & (1 | 64));
        int current = live && r->password_changed && r->account_epoch == 11;
        int explicit_change = current && r->account_user;
        session_core_retain_password_owner(&s, r);
        assert(s.user_epoch == (explicit_change ? 11u : 10u) && !s.auth_after && s.pending);
        int scan = session_core_observe_epoch(epochs, r->account_user, r->account_epoch);
        assert(scan == !!r->account_user);
        int stale = scan && r->account_epoch == 11;
        assert(session_core_account_stale(epochs, &peer, MEMBER_MAX) == stale);
        assert(session_core_account_stale(epochs, &s, MEMBER_MAX) == (stale && !explicit_change));
        if (!stale || explicit_change) {
            assert(session_core_complete(&s, r, 500) == live);
            int success = live && !r->feedback.failed;
            int advanced = explicit_change || (success && current);
            assert(s.user_epoch == (advanced ? 11u : 10u));
            uint64_t expected = success && current ? 1500 : 0;
            if (success && r->service_action == '2') {
                expected = 500;
            }
            assert(s.auth_after == expected);
        }
    }
    SessionCore invalid = {.id = 81, .active = 1, .user = MEMBER_MAX + 1, .user_epoch = 10};
    r->password_changed = 1;
    r->account_user = invalid.user;
    r->session = invalid.id;
    r->account_epoch = 11;
    session_core_retain_password_owner(&invalid, r);
    assert(invalid.user_epoch == 10);
    free(epochs);
    memset(r, 0, sizeof(*r));
}

/* Capture SSH ownership before completion clears pending. A stale identity
 * must be revoked before any history lookup, even when the epoch arrives late. */
static void login_routing(OperationResult *r) {
    SessionAccountEpochs *epochs = calloc(1, sizeof(*epochs));
    assert(epochs && session_core_observe_epoch(epochs, 7, 12));
    for (unsigned mask = 0; mask < 128; mask++) {
        SessionCore s;
        session_core_init(&s, 91, 2, 1, 1);
        s.closing = !!(mask & 1);
        s.pending = !!(mask & 2);
        r->session = mask & 4 ? 92 : 91;
        r->slot = mask & 8 ? 3 : 2;
        r->auth = mask & 16 ? 7 : -1;
        r->user_epoch = mask & 32 ? 11 : 12;
        r->ssh_auth_request = !!(mask & 64);
        int live = !(mask & (1 | 4 | 8));
        int stale = !(mask & 4) && (mask & 16) && (mask & 32);
        assert(session_core_auth_stale(epochs, &s, r) == stale);
        SessionLoginCheck login = session_core_check_login(epochs, &s, r);
        assert(login.revoke == stale);
        assert(login.history_user == (!stale && live && (mask & 16) ? 7u : 0u));
        assert(session_core_matches_ssh_auth(&s, r) == (live && s.pending && r->ssh_auth_request));
        if (stale) {
            session_core_revoke(&s);
            assert(s.closing && !s.user);
        } else {
            assert(session_core_complete(&s, r, 500) == live);
            assert(s.user == (live && (mask & 16) ? 7u : 0u));
        }
        assert(s.id == 91 && s.slot == 2);
    }
    free(epochs);
    memset(r, 0, sizeof(*r));
}

/* Revisions are account-local, unsigned, and an equal revision may be replayed. */
static void mail_notification_owner(void) {
    SessionCore s = {.active = 1, .user = 7};
    assert(session_core_mail_notify(&s, 7, 1, 0));
    assert(s.mail_notify_deny && !s.mail_notify_revision);
    assert(!session_core_mail_notify(&s, 8, 0, UINT32_MAX));
    assert(s.mail_notify_deny && !s.mail_notify_revision);
    assert(session_core_mail_notify(&s, 7, 0, UINT32_MAX));
    assert(session_core_mail_notify(&s, 7, 0, UINT32_MAX));
    assert(!session_core_mail_notify(&s, 7, 1, UINT32_MAX - 1));
    assert(!session_core_mail_notify(&s, 7, 1, 0));
    assert(!s.mail_notify_deny && s.mail_notify_revision == UINT32_MAX);
    assert(session_core_logout(&s));
    assert(!session_core_mail_notify(&s, 0, 1, 0));
    assert(!session_core_mail_notify(&s, 7, 1, 1));
    assert(!s.mail_notify_deny && !s.mail_notify_revision);
}

/** Closing sessions reject completions and new work before considering busy state. */
static void session_lifetime(void) {
    static OperationRequest request;
    static OperationResult result;
    result.session = 91;
    result.slot = 2;
    for (unsigned bits = 0; bits < 16; bits++) {
        SessionCore s = {.id = 91, .slot = 2, .user = 7};
        s.active = !!(bits & 1);
        s.closing = !!(bits & 2);
        s.pending = !!(bits & 4);
        s.wake = (bits & 8) ? 10 : 0;
        int live = s.active && !s.closing;
        assert(session_core_matches(&s, &result) == live);
        assert(session_core_password_epoch(&s, 91, 7, 1) == live);
        assert(s.user_epoch == (uint32_t)live);
        SessionOperationStatus expected = SESSION_OPERATION_INACTIVE;
        if (live) {
            expected = s.pending || s.wake ? SESSION_OPERATION_BUSY : SESSION_OPERATION_UNAVAILABLE;
        }
        assert(session_core_submit(&s, &request, (SessionOperationPort){0}) == expected);
    }
}

/* A helper buffer can be reused by a different connection, even in the same slot. */
static void transfer_request_reuse(BoardRequest *request) {
    SessionCore first = {.id = 72, .slot = 4, .user = 2, .user_epoch = 10};
    first.vault_grants[1024] = 9;
    session_core_init_transfer(&first, request);
    assert(request->session == 72 && request->vault_grants[1024] == 9);
    request->zcontrol = 48;
    request->op = '$';
    strcpy(request->body, "FILEGET 4");

    SessionCore next = {
        .id = 73, .slot = 4, .user = 5, .user_epoch = 3, .structured = 1, .pending = 1};
    next.board_grants[1] = 19;
    next.vault_grants[1] = 6;
    session_core_init_transfer(&next, request);
    assert(request->session == 73 && request->slot == 4 && request->user == 5);
    assert(request->user_epoch == 3 && !request->structured && !request->board_grants[1]);
    assert(request->vault_grants[1] == 6 && !request->vault_grants[1024]);
    assert(!request->op && !request->zcontrol && !request->body[0]);
    assert(next.pending && next.structured && next.board_grants[1] == 19);
}

/* The SSH transport lends both strings only for the duration of the callback. */
static void ssh_request(OperationRequest *q, OperationRequest *copy) {
    char name[34], proof[130];
    memset(name, 'n', sizeof(name));
    memset(proof, 'x', sizeof(proof));
    name[32] = proof[128] = 0;
    memset(q, 0xa5, sizeof(*q));
    assert(session_core_init_ssh_auth(q, name, proof, 0));
    assert(q->op == 'a' && q->ssh_auth_request && !q->user && !q->user_epoch);
    assert(!q->board_grants[1] && !q->vault_grants[1] && !q->new_password[0]);
    assert(!strcmp(q->username, name) && !strcmp(q->password, proof));

    SessionCore s = {.active = 1, .login_required = 1, .id = 93, .slot = 6, .auth_after = 10};
    Queue queue = {0, 1, copy};
    SessionOperationPort port = {&queue, enqueue};
    assert(session_core_submit(&s, q, port) == SESSION_OPERATION_THROTTLED);
    assert(!queue.calls && !s.pending);
    name[0] = proof[0] = 'z';
    s.now = s.auth_after;
    assert(session_core_submit(&s, q, port) == SESSION_OPERATION_ACCEPTED);
    assert(copy->username[0] == 'n' && copy->password[0] == 'x');
    assert(copy->session == 93 && copy->slot == 6 && s.pending && !s.user);

    proof[64] = 0;
    assert(session_core_init_ssh_auth(q, name, proof, 1));
    assert(q->op == BOARD_SSH_KEY && q->ssh_auth_request && !q->session && !q->slot);
    assert(!strcmp(q->password, proof) && !q->password[65]);
    assert(session_core_submit(&s, q, port) == SESSION_OPERATION_BUSY);
    assert(queue.calls == 1 && !s.user);

    /* Never enqueue a prefix. A rejected initializer leaves no credential. */
    name[32] = 'n';
    name[33] = 0;
    assert(!session_core_init_ssh_auth(q, name, proof, 1));
    assert(!q->op && !q->ssh_auth_request && !q->username[0] && !q->password[0]);
    name[32] = 0;
    proof[64] = proof[128] = 'x';
    proof[129] = 0;
    assert(!session_core_init_ssh_auth(q, name, proof, 0));
    assert(!q->op && !q->ssh_auth_request && !q->username[0] && !q->password[0]);
    assert(!session_core_init_ssh_auth(q, name, NULL, 0));
    assert(!session_core_init_ssh_auth(q, NULL, "sample", 0));
}

static void request_snapshot(SessionCore *s, BoardRequest *q, BoardResult *r,
                             SessionOperationPort port) {
    Queue *queue = port.context;
    const BoardRequest *copy = queue->copy;
    q->op = 'R';
    q->session = 888;
    q->slot = 9;
    q->user = 99;
    q->user_epoch = 999;
    q->board = 8;
    q->board_grants[4] = 888;
    q->vault_grants[4] = 888;
    assert(session_core_submit(s, q, port) == SESSION_OPERATION_ACCEPTED && s->pending);
    assert(copy->session == 91 && copy->slot == 2 && copy->user == 7 && copy->user_epoch == 11 &&
           copy->board == 8);
    assert(copy->board_grants[3] == 5 && !copy->board_grants[4] && copy->vault_grants[8] == 2 &&
           !copy->vault_grants[4]);
    assert(copy->board_grants[1024] == 12 && copy->vault_grants[1024] == 17);
    /* Rejection precedes binding. A queued request owns its previous snapshot. */
    q->session = 777;
    q->user_epoch = 123;
    q->vault_grants[1024] = 18;
    assert(session_core_submit(s, q, port) == SESSION_OPERATION_BUSY && queue->calls == 1);
    assert(q->session == 777 && q->user_epoch == 123 && q->vault_grants[1024] == 18);
    assert(copy->session == 91 && copy->user_epoch == 11 && copy->vault_grants[1024] == 17);
    r->session = 92;
    r->slot = 2;
    assert(!session_core_complete(s, r, 2000) && s->pending && s->now == 1000);
    r->session = 91;
    r->slot = 3;
    assert(!session_core_complete(s, r, 2000));
    r->slot = 2;
    assert(session_core_complete(s, r, 2000) && !s->pending);
}

static void login_throttle_and_guests(SessionCore *s, BoardRequest *q, BoardResult *r,
                                      SessionOperationPort port) {
    Queue *queue = port.context;
    const BoardRequest *copy = queue->copy;
    queue->accept = 0;
    assert(session_core_submit(s, q, port) == SESSION_OPERATION_UNAVAILABLE && !s->pending);
    s->closing = 1;
    assert(session_core_submit(s, q, port) == SESSION_OPERATION_INACTIVE);
    s->closing = 0;
    s->user = 0;
    s->auth_after = 2100;
    q->op = 'a';
    assert(session_core_submit(s, q, port) == SESSION_OPERATION_THROTTLED);
    s->now = 2100;
    queue->accept = 1;
    assert(session_core_submit(s, q, port) == SESSION_OPERATION_ACCEPTED && s->auth_after == 3100);
    assert(session_core_complete(s, r, 2101));
    assert(session_core_submit(s, q, port) == SESSION_OPERATION_THROTTLED);
    r->auth = 7;
    r->user_epoch = 19;
    r->member_level = 2;
    strcpy(r->chat_login, "alice");
    assert(session_core_complete(s, r, 2200));
    assert(s->user == 7 && s->user_epoch == 19 && s->member_level == 2 &&
           !strcmp(s->username, "alice") && !s->board_grants[3] && !s->vault_grants[8]);
    r->auth = -1;
    assert(session_core_complete(s, r, 2300));
    assert(!s->user);
    q->op = 'P';
    strcpy(s->guest_handle, "visitor");
    assert(session_core_submit(s, q, port) == SESSION_OPERATION_ACCEPTED);
    assert(!strcmp(copy->username, "visitor"));
    s->pending = 0;
    s->login_required = 1;
    unsigned calls = queue->calls;
    assert(session_core_submit(s, q, port) == SESSION_OPERATION_LOGIN_REQUIRED &&
           queue->calls == calls && !s->pending);
    q->op = BOARD_SSH_KEY;
    s->now = s->auth_after;
    assert(session_core_submit(s, q, port) == SESSION_OPERATION_ACCEPTED &&
           queue->calls == calls + 1);
}

static void position_and_grant_updates(SessionCore *s, BoardResult *r) {
    /* Lifecycle and results have the same behavior without a Ui or worker. */
    session_core_init(s, 100, 4, 1, 1);
    assert(s->active && s->board == 1 && !s->user && !s->username[0]);
    memset(r, 0, sizeof(*r));
    r->session = 100;
    r->slot = 4;
    r->sigop = -1;
    r->auth = 9;
    r->user_epoch = 22;
    r->chat_admin = 1;
    r->member_level = 5;
    strcpy(r->chat_login, "owner");
    assert(session_core_complete(s, r, 4000));
    assert(s->user == 9 && s->admin && s->member_level == 5);
    r->auth = 0;
    r->board = 3;
    r->selected = 42;
    r->sigop = 1;
    assert(session_core_complete(s, r, 4001));
    assert(s->board == 3 && s->current == 42 && s->sigop);
    r->board = 4;
    r->selected = 99;
    r->slot = 5;
    s->pending = 1;
    assert(!session_core_complete(s, r, 4002) && s->pending && s->board == 3 && s->current == 42);
    SessionResultView stale = session_core_receive(s, r, 4002, 0);
    assert(stale.status == SESSION_RESULT_IGNORED && !stale.content && !stale.page &&
           !stale.effects && s->pending);
    r->slot = 4;
    assert(session_core_complete_mode(s, r, 4002, 1));
    assert(s->board == 3 && s->current == 42);
    r->board = r->selected = 0;
    r->service_action = '2';
    r->board_grant = 1024;
    r->board_revision = 7;
    r->feedback.file_unlocked = 1;
    r->feedback.grant_board = 1024;
    r->feedback.grant_revision = 8;
    assert(session_core_complete(s, r, 4003));
    assert(s->board_grants[1024] == 7 && s->vault_grants[1024] == 8 && s->auth_after == 4003);
    r->board_grant = 1025;
    r->feedback.grant_board = 1025;
    assert(session_core_complete(s, r, 4004));
    assert(s->board_grants[1024] == 7 && s->vault_grants[1024] == 8);
    r->board_grant = 0;
    r->feedback.grant_board = 0;
    assert(session_core_complete(s, r, 4005));
    assert(!s->board_grants[0] && !s->vault_grants[0]);
}

static void actor_epoch_updates(SessionCore *s, BoardResult *r) {
    r->service_action = 0;
    r->feedback.file_unlocked = 0;
    r->password_changed = 1;
    r->account_user = 10;
    r->account_epoch = 23;
    assert(session_core_complete(s, r, 4006));
    assert(s->user_epoch == 22);
    r->account_user = 9;
    r->account_epoch = 21;
    assert(session_core_complete(s, r, 4007));
    assert(s->user_epoch == 22);
    r->account_epoch = 23;
    assert(session_core_complete(s, r, 4008));
    assert(s->user_epoch == 23 && s->auth_after == 5008);
    /* GROUPMOVE reports the calling actor's epoch without a target account. */
    r->account_user = 0;
    r->account_epoch = 24;
    assert(session_core_complete(s, r, 4009));
    assert(s->user_epoch == 24);
}

static void result_visibility(SessionCore *s, BoardResult *r) {
    r->password_changed = 0;
    r->content.kind = 1;
    r->content.id = 42;
    strcpy(r->draft_body, "authorized body");
    SessionResultView view = session_core_result(r);
    assert(view.status == SESSION_RESULT_OK && view.content->id == 42 &&
           view.body == r->draft_body && view.effects == &r->feedback);
    r->page.kind = OPERATION_PAGE_ARTICLES;
    r->page.data.articles.count = 1;
    view = session_core_result(r);
    assert(view.page && view.page->data.articles.count == 1);
    r->feedback.failed = 1;
    r->board = 8;
    r->selected = 88;
    r->service_action = '2';
    r->board_grant = 8;
    r->board_revision = 1;
    assert(session_core_complete(s, r, 4010));
    assert(s->board == 3 && s->current == 42 && !s->board_grants[8]);
    view = session_core_result(r);
    assert(view.status == SESSION_RESULT_FAILED && !view.content && !view.body &&
           !view.attachments && !view.effects && !view.page);
}

static void logout_and_revocation(SessionCore *s, BoardRequest *q, BoardResult *r,
                                  SessionOperationPort port) {
    s->pending = 1;
    assert(!session_core_logout(s) && s->user == 9);
    s->pending = 0;
    assert(session_core_logout(s));
    assert(s->id == 100 && s->slot == 4);
    assert(!s->user && !s->user_epoch && !s->username[0] && !s->member_level && !s->admin &&
           !s->sigop && !s->board_grants[1024] && !s->vault_grants[1024] && s->board == 1);
    r->feedback.failed = 0;
    r->board = r->selected = 0;
    r->service_action = 0;
    r->auth = 9;
    r->user_epoch = 24;
    assert(session_core_complete(s, r, 4011));
    r->auth = -1;
    assert(session_core_complete(s, r, 4012));
    assert(!s->user && !s->username[0] && !s->member_level && !s->admin);
    r->auth = 9;
    r->revoked = 1;
    s->pending = 1;
    s->wake = 9999;
    assert(session_core_complete_mode(s, r, 4013, 1));
    assert(!s->user && s->closing && !s->pending && !s->wake);
    SessionResultView view = session_core_result(r);
    assert(view.status == SESSION_RESULT_REVOKED && !view.content && !view.body && !view.effects &&
           !view.page);
    assert(!session_core_complete(s, r, 4014));
    assert(session_core_submit(s, q, port) == SESSION_OPERATION_INACTIVE);
    session_core_init(s, 101, 4, 1, 1);
    assert(!session_core_complete(s, r, 4015));
    s->user = 9;
    s->user_epoch = 24;
    session_core_abort(s);
    assert(s->id == 101 && s->slot == 4);
    assert(!s->active && s->closing && s->user == 9 && s->user_epoch == 24);
    assert(session_core_submit(s, q, port) == SESSION_OPERATION_INACTIVE);
}

static void failed_attempt_throttle(SessionCore *s, BoardRequest *q, BoardResult *r,
                                    SessionOperationPort port) {
    Queue *queue = port.context;
    session_core_init(s, 102, 4, 1, 1);
    s->user = 7;
    s->now = 5000;
    q->op = 'k';
    queue->accept = 1;
    assert(session_core_submit(s, q, port) == SESSION_OPERATION_ACCEPTED);
    memset(r, 0, sizeof(*r));
    r->session = s->id;
    r->slot = s->slot;
    r->feedback.failed = 1;
    assert(!session_core_matches_ssh_auth(s, r));
    assert(session_core_complete(s, r, 5001));
    assert(session_core_submit(s, q, port) == SESSION_OPERATION_THROTTLED);
    s->now = 6000;
    assert(session_core_submit(s, q, port) == SESSION_OPERATION_ACCEPTED);
}

static void ssh_slot_ownership(SessionCore *s, BoardResult *r) {
    session_core_init(s, 103, 4, 1, 1);
    s->pending = 1;
    r->ssh_auth_request = 1;
    assert(!session_core_matches_ssh_auth(s, r));
    r->session = s->id;
    /* A matching session number alone does not own a different connection slot. */
    const int other_slots[] = {-1, 0, s->slot - 1, s->slot + 1, CONNECTION_MAX};
    for (size_t i = 0; i < sizeof(other_slots) / sizeof(other_slots[0]); i++) {
        r->slot = other_slots[i];
        assert(!session_core_matches_ssh_auth(s, r));
        assert(!session_core_complete(s, r, 6001));
        assert(s->pending && s->active && !s->closing);
    }
    r->slot = s->slot;
    assert(session_core_matches_ssh_auth(s, r));
    s->pending = 0;
    assert(!session_core_matches_ssh_auth(s, r));
}

static void ssh_response_outcomes(SessionCore *s, BoardResult *r) {
    /* Claim the SSH response before completion, then inspect the resulting identity. */
    enum { DENIED, ACCEPTED, REVOKED };
    for (int outcome = DENIED; outcome <= REVOKED; outcome++) {
        session_core_init(s, 104 + outcome, 4, 1, 1);
        s->pending = 1;
        memset(r, 0, sizeof(*r));
        r->session = s->id;
        r->slot = s->slot;
        r->ssh_auth_request = 1;
        r->auth = outcome == DENIED ? -1 : 73;
        r->user_epoch = 13;
        r->previous_login = 512;
        r->revoked = outcome == REVOKED;
        assert(session_core_matches_ssh_auth(s, r));
        assert(session_core_complete(s, r, 6002));
        assert(!s->pending && !session_core_matches_ssh_auth(s, r));
        assert(s->closing == (outcome == REVOKED));
        assert(session_core_ssh_auth_accepted(s, r) == (outcome == ACCEPTED));
        if (outcome == ACCEPTED) {
            assert(s->user == 73 && s->user_epoch == 13 && s->previous_login == 512);
            s->closing = 1;
            assert(!session_core_ssh_auth_accepted(s, r));
            s->closing = 0;
            s->user = 74;
            assert(!session_core_ssh_auth_accepted(s, r));
        } else {
            assert(!s->user && !s->user_epoch && !s->previous_login);
        }
    }
}

int main(void) {
    session_lifetime();
    password_owner();
    mail_notification_owner();
    BoardRequest *q = calloc(1, sizeof(*q));
    BoardRequest *copy = calloc(1, sizeof(*copy));
    BoardResult *r = calloc(1, sizeof(*r));
    assert(q && copy && r);
    submission_format();
    ssh_request(q, copy);
    transfer_request_reuse(q);
    account_epochs(r);
    password_notices(r);
    login_routing(r);
    preference_fields(q);
    preference_payload_bounds(q);
    SessionCore s = {
        .id = 91, .slot = 2, .active = 1, .user = 7, .user_epoch = 11, .board = 3, .now = 1000};
    s.board_grants[3] = 5;
    s.vault_grants[8] = 2;
    s.vault_grants[1024] = 17;
    s.board_grants[1024] = 12;
    Queue queue = {0, 1, copy};
    SessionOperationPort port = {&queue, enqueue};
    request_snapshot(&s, q, r, port);
    login_throttle_and_guests(&s, q, r, port);
    position_and_grant_updates(&s, r);
    actor_epoch_updates(&s, r);
    result_visibility(&s, r);
    logout_and_revocation(&s, q, r, port);
    failed_attempt_throttle(&s, q, r, port);
    ssh_slot_ownership(&s, r);
    ssh_response_outcomes(&s, r);
    free(q);
    free(copy);
    free(r);
    puts(
        "PASS: UI-free operations, actor/grant isolation, throttle, stale completion and identity transitions");
    return 0;
}
