/* Exercise the UI-free API against real workers/stores; caller supplies a temp directory. */
#define _POSIX_C_SOURCE 200809L
#include "session_core.h"
#include "board.h"
#include "vault.h"
#include "vault_bridge.h"
#include "vault_worker.h"
#include "date_filter.h"
#include "runtime_limits.h"
#include "member_core.h"
#include "net_cock_core.h"
#include "wani_core.h"
#include "wwiv_core.h"
#include "erika_k_core.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#endif
static int enqueue(void *unused, const BoardRequest *q) {
    (void)unused;
    return board_submit(q);
}
static const char *phase;
static void stage(const char *name) {
    fprintf(stderr, "SESSION-API %s %s\n", phase, name);
    fflush(stderr);
}
static void wait_for_result(const BoardRequest *q, BoardResult *r, const char *name,
                            const SessionCore *s) {
    time_t until = time(NULL) + 30;
    while (!board_poll(r)) {
        if (time(NULL) >= until) {
            fprintf(
                stderr,
                "SESSION-API timeout phase=%s step=%s op=%d action=%d session=%lu slot=%d pending=%d (30 seconds)\n",
                phase, name, (int)q->op, q->action, s->id, s->slot, s->pending);
            fflush(stderr);
            abort();
        }
#ifdef _WIN32
        Sleep(1);
#else
        struct timespec delay = {0, 1000000};
        nanosleep(&delay, NULL);
#endif
    }
}

static void exchange(SessionCore *s, BoardRequest *q, BoardResult *r, const char *name) {
    stage(name);
    SessionOperationStatus accepted =
        session_core_submit(s, q, (SessionOperationPort){NULL, enqueue});
    if (accepted != SESSION_OPERATION_ACCEPTED) {
        fprintf(stderr, "SESSION-API submit rejected status=%d op=%d action=%d\n", (int)accepted,
                (int)q->op, q->action);
    }
    assert(accepted == SESSION_OPERATION_ACCEPTED);
    wait_for_result(q, r, name, s);
    if (r->session != s->id || r->slot != s->slot) {
        fprintf(stderr, "SESSION-API mismatched completion phase=%s step=%s\n", phase, name);
    }
    SessionResultView received = session_core_receive(s, r, s->now + 1000, 0);
    assert(received.status != SESSION_RESULT_IGNORED);
    s->now += 1000;
    fprintf(stderr, "SESSION-API completed phase=%s step=%s failed=%d article=%u mail=%u\n", phase,
            name, r->feedback.failed, r->selected, r->mail_id);
    fflush(stderr);
}
/* Send competing failure conditions through the queue to pin the first
 * rejection and ensure that a reused result cannot expose an earlier page. */
static void dispatch_denials(const SessionCore *member, BoardRequest *q, BoardResult *r) {
    SessionCore actor = {.active = 1, .id = 902, .slot = 2, .structured = 1, .now = 1000};
    static const struct {
        char op;
        uint32_t board;
        uint32_t number;
        const char *error;
    } denied[] = {
        {'h', 0, 1, "ERR admin required\r\n"},
        {'R', 0, 1, "ERR board unavailable\r\n"},
        {'R', 1, 0, "ERR no article\r\n"},
        {'N', 1, 0, "ERR no current article\r\n"},
        {'U', 1, 0, "ERR no current article\r\n"},
        {'C', 1, UINT32_MAX, "ERR no article\r\n"},
        {'B', 1, UINT32_MAX, "ERR no article\r\n"},
        {'T', 1, UINT32_MAX, "ERR no article\r\n"},
        {'s', 1, UINT32_MAX, "ERR no article\r\n"},
        {'u', 1, UINT32_MAX, "ERR no article\r\n"},
        {'v', 1, UINT32_MAX, "ERR no article\r\n"},
        {'N', 0, UINT32_MAX, "ERR board unavailable\r\n"},
        {'u', 0, UINT32_MAX, "ERR board unavailable\r\n"},
        {'m', 0, 1, "ERR login required\r\n"},
        {BOARD_MAIL_TRANSFER, 0, 1, "ERR login required\r\n"},
        {'Z', 0, 0, "ERR login required\r\n"},
        {'o', 0, 0, "ERR login required\r\n"},
        {'@', 0, 0, "ERR login required\r\n"},
        {'Y', 0, 0, "ERR login required\r\n"},
        {'$', 0, 0, "ERR login required\r\n"},
        {'^', 0, 0, "ERR login required\r\n"},
        {'&', 0, 0, "ERR login required\r\n"},
        {')', 0, 0, "ERR login required\r\n"},
        {'%', 0, 0, "ERR login required\r\n"},
        {'l', 0, 0, "ERR admin required\r\n"},
        {'V', 0, 7, "ERR login required\r\n"},
    };
    for (size_t i = 0; i < sizeof(denied) / sizeof(*denied); i++) {
        memset(q, 0, sizeof(*q));
        q->op = denied[i].op;
        q->board = denied[i].board;
        actor.user = q->board ? member->user : 0;
        actor.user_epoch = q->board ? member->user_epoch : 0;
        q->number = denied[i].number;
        exchange(&actor, q, r, "dispatch-denied");
        assert(r->feedback.failed && !r->revoked && !strcmp(r->text, denied[i].error));
        assert(r->page.kind == OPERATION_PAGE_NONE && !r->content.kind && !r->selected);
        assert(!r->mail_id && !r->binary_enter && !r->draft_body[0]);
    }

    actor.user = member->user;
    actor.user_epoch = member->user_epoch;
    memset(q, 0, sizeof(*q));
    q->op = 'V';
    q->number = 7;
    exchange(&actor, q, r, "invalid-preferences");
    assert(r->feedback.failed && !strcmp(r->text, "ERR preferences\r\n"));
    assert(!r->feedback.preferences_saved);

    actor.user_epoch ^= 1u;
    q->number = BOARD_PREF_SAVE_THEME;
    exchange(&actor, q, r, "stale-theme-request");
    assert(r->revoked && r->feedback.failed && r->feedback.display_theme_reply);
    assert(!strcmp(r->text, "ERR session revoked\r\n") && !r->feedback.preferences_saved);
    assert(!r->account_user && !r->mail_id && !r->selected);
}

/* Submit with an old epoch. Neither a manager-only action nor an invalid
 * ID should disclose any target information or mask the revoked session. */
static void revoked_requests(const SessionCore *member, BoardRequest *q, BoardResult *r) {
    static const struct {
        char op;
        int action;
        const char *name;
    } cases[] = {
        {'h', 0, "revoked-before-manager"},
        {'R', 0, "revoked-before-read"},
        {'m', 'R', "revoked-before-mail"},
        {'Z', 2, "revoked-before-retitle"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        SessionCore actor;
        session_core_init(&actor, 902, 2, 1, 1);
        actor.user = member->user;
        actor.user_epoch = member->user_epoch ^ 1u;
        actor.structured = 1;
        memset(q, 0, sizeof(*q));
        q->op = cases[i].op;
        q->action = cases[i].action;
        q->number = UINT32_MAX;
        q->board = 1;
        exchange(&actor, q, r, cases[i].name);
        assert(r->feedback.failed && r->revoked && !strcmp(r->text, "ERR session revoked\r\n"));
        assert(!r->content.kind && !r->selected && !r->draft_body[0] && !r->feedback.seen);
        assert(!r->mail_id && !r->mail_delivery && !r->feedback.article_access);
    }
}

/* A scoped checkpoint only advances. Opening a window neither commits it
 * nor picks up another scope's position. */
static void scoped_checkpoint(SessionCore *actor, BoardRequest *q, BoardResult *r) {
    memset(q, 0, sizeof(*q));
    q->op = '}';
    q->action = 'v';
    q->number = MEMBER_MENU_STANDARD;
    exchange(actor, q, r, "extended-menu-save");
    assert(!r->feedback.failed && r->service_number == MEMBER_MENU_STANDARD);
    assert(!r->feedback.checkpoint_saved && !strcmp(r->text, "MENU MODE SAVED\r\n"));

    q->action = 'n';
    q->number = MEMBER_CHECK_ARTICLES;
    strcpy(q->title, "1:0");
    q->until = 24;
    exchange(actor, q, r, "scoped-commit");
    assert(!r->feedback.failed && r->feedback.checkpoint_saved && !r->service_action);
    assert(!strcmp(r->text, "CHECKPOINT SAVED\r\n"));
    q->until = 12;
    exchange(actor, q, r, "scoped-older-commit");
    assert(!r->feedback.failed && r->feedback.checkpoint_saved);
    q->until = UINT64_MAX;
    exchange(actor, q, r, "scoped-bad-commit");
    assert(r->feedback.failed && !r->feedback.checkpoint_saved &&
           !strcmp(r->text, "ERR command\r\n"));

    q->action = 'N';
    q->until = 0;
    exchange(actor, q, r, "scoped-preserved");
    assert(!r->feedback.failed && r->service_action == 'n' && !r->feedback.checkpoint_saved);
    assert(r->since == 24 && r->until >= r->since);
    strcpy(q->title, "1:2");
    exchange(actor, q, r, "scoped-independent");
    assert(!r->feedback.failed && !r->since && r->until && !r->feedback.checkpoint_saved);
}

/* The extended service has a single login gate, then action-specific checks.
 * Keep invalid input distinct from a denied administrative operation. */
static void extended_requests(const SessionCore *member, BoardRequest *q, BoardResult *r) {
    SessionCore actor = {.active = 1, .id = 903, .slot = 3, .structured = 1, .now = 1000};
    for (const char *action = "JvNnMBpoDGgAa?"; *action; action++) {
        memset(q, 0, sizeof(*q));
        q->op = '}';
        q->action = *action;
        exchange(&actor, q, r, "extended-login");
        assert(r->feedback.failed && !strcmp(r->text, "ERR login required\r\n"));
        assert(!r->service_action && !r->board_refresh && !r->feedback.mail_batch);
    }

    actor.user = member->user;
    actor.user_epoch = member->user_epoch;
    memset(q, 0, sizeof(*q));
    q->op = '}';
    q->action = 'J';
    q->number = 42;
    exchange(&actor, q, r, "extended-door");
    assert(!r->feedback.failed && r->service_action == 'J' && r->service_number == 42);

    q->action = 'N';
    q->number = 0;
    exchange(&actor, q, r, "extended-window");
    assert(!r->feedback.failed && r->service_action == 'n' && r->until);
    assert(!r->feedback.checkpoint_saved && r->since <= r->until);

    scoped_checkpoint(&actor, q, r);

    for (const char *action = "vNnpoDGgAa?"; *action; action++) {
        memset(q, 0, sizeof(*q));
        q->op = '}';
        q->action = *action;
        q->number = 999;
        exchange(&actor, q, r, "extended-rejected");
        const char *error = strchr("vNn", *action) ? "ERR command\r\n" : "ERR admin required\r\n";
        assert(r->feedback.failed && !r->revoked && !strcmp(r->text, error));
        assert(!r->service_action && !r->since && !r->until && !r->feedback.checkpoint_saved);
        assert(!r->board && !r->board_grant && !r->board_revision);
        assert(r->setting_display.kind == SETTING_DISPLAY_NONE);
        assert(!r->board_refresh && !r->all_accounts_changed &&
               r->page.kind == OPERATION_PAGE_NONE);
    }
}

/* NEXTBOARD excludes the current board, even when it has unread articles. */
static void board_selection(const SessionCore *member, BoardRequest *q, BoardResult *r) {
    SessionCore actor = {
        .active = 1, .id = 906, .slot = 3, .structured = 1, .now = 1000, .board = 1, .current = 17};
    actor.user = member->user;
    actor.user_epoch = member->user_epoch;
    memset(q, 0, sizeof(*q));
    q->op = 'b';
    exchange(&actor, q, r, "boards-page");
    assert(r->page.kind == OPERATION_PAGE_BOARDS && r->page.data.boards.count > 0);
    assert(r->page.data.boards.rows[0].id == 1 && !r->board);

    q->action = 'T';
    exchange(&actor, q, r, "boards-flat");
    assert(!r->feedback.failed && r->page.kind == OPERATION_PAGE_BOARDS);
    assert(r->page.data.boards.count == 1 && !r->page.data.boards.rows[0].parent);
    assert(!r->page.data.boards.rows[0].depth && strstr(r->text, "#1 parent=0 depth=0 "));

    memset(q, 0, sizeof(*q));
    q->op = 'J';
    q->board = 1;
    exchange(&actor, q, r, "next-board-none");
    assert(!r->feedback.failed && !strcmp(r->text, "NEXTBOARD NONE\r\n"));
    assert(!r->board && actor.board == 1 && actor.current == 17 &&
           r->page.kind == OPERATION_PAGE_NONE);
    assert(!r->feedback.page_found && !r->service_action && !r->service_text[0]);

    q->op = 'j';
    q->number = 999;
    exchange(&actor, q, r, "enter-board-denied");
    assert(r->feedback.failed && !strcmp(r->text, "ERR board unavailable\r\n"));
    assert(!r->board && actor.board == 1 && actor.current == 17 && !r->service_action &&
           !r->board_grant);
    assert(!r->service_text[0] && !r->board_has_children);

    q->number = 1;
    exchange(&actor, q, r, "enter-board-general");
    assert(!r->feedback.failed && !strcmp(r->text, "BOARD 1 General\r\n"));
    assert(r->board == 1 && actor.board == 1 && !actor.current && !r->service_action &&
           !r->board_grant);
    assert(!strcmp(r->service_text, "General") && !r->board_has_children);
}

/* A rejected request must not start an editor, finish a save or grant access.
 * Use a bad cursor to distinguish authorization from argument validation. */
static void management_denials(const SessionCore *member, BoardRequest *q, BoardResult *r) {
    SessionCore actor = {.active = 1, .id = 904, .slot = 3, .structured = 1, .now = 1000};
    actor.user = member->user;
    actor.user_epoch = member->user_epoch;
    static const struct {
        char action;
        const char *body;
    } cases[] = {
        {'A', ""}, {'O', ""},      {'O', "MENU 1"}, {'P', ""}, {'S', ""},
        {'C', ""}, {'I', ""},      {'W', "guide"},  {'D', ""}, {'M', ""},
        {'B', ""}, {'?', "guide"}, {0, "guide"},    {'U', ""},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        memset(q, 0, sizeof(*q));
        q->op = '(';
        q->action = cases[i].action;
        q->board = 1;
        q->cursor = 999;
        strcpy(q->body, cases[i].body);
        exchange(&actor, q, r, "board-management-denied");
        const char *error =
            cases[i].action == 'U' ? "ERR board unavailable\r\n" : "ERR admin required\r\n";
        assert(r->feedback.failed && !r->revoked && !strcmp(r->text, error));
        assert(!r->service_action && !r->service_number && !r->board_refresh);
        assert(!r->board_grant && !r->board_revision && !r->draft_body[0]);
        assert(r->page.kind == OPERATION_PAGE_NONE && !r->feedback.page_found);
    }
}

/* The editor and import paths share storage but different completion actions.
 * Import always reads the buffer, including when number is the biography slot. */
static void profile_documents(SessionCore *s, BoardRequest *q, BoardResult *r) {
    memset(q, 0, sizeof(*q));
    q->op = ')';
    q->action = 'C';
    q->scope = 1;
    strcpy(q->body, "buffer");
    exchange(s, q, r, "profile-buffer-save");
    assert(!r->feedback.failed && r->service_action == '0' && !r->service_number);

    memset(q, 0, sizeof(*q));
    q->op = ')';
    q->action = 'I';
    q->number = 1;
    exchange(s, q, r, "profile-edit-bio");
    assert(!r->feedback.failed && r->service_action == '8' && r->service_number == 1);
    assert(!strcmp(r->draft_body, "Alpha\nBeta") && !strcmp(r->text, "DOCUMENT EDIT\r\n"));
    q->action = 'E';
    exchange(s, q, r, "profile-insert-buffer");
    assert(!r->feedback.failed && r->service_action == '9' && r->service_number == 1);
    assert(!strcmp(r->draft_body, "buffer") && !r->text[0]);

    q->action = 'I';
    q->number = 0;
    exchange(s, q, r, "profile-edit-buffer");
    assert(!r->feedback.failed && r->service_action == '8' && !r->service_number);
    assert(!strcmp(r->draft_body, "buffer") && !strcmp(r->text, "DOCUMENT EDIT\r\n"));

    q->action = 'C';
    exchange(s, q, r, "profile-clear-buffer");
    assert(!r->feedback.failed && r->service_action == '0' && r->service_number == 1);
}

/* Both Z profile paths must report the saved handle without changing the login. */
/* Legacy single-line BIO and the document editor have different contracts.
 * Keep transport syntax errors distinct from a rejection by the profile store. */
static void profile_line_requests(SessionCore *s, BoardRequest *q, BoardResult *r) {
    memset(q, 0, sizeof(*q));
    q->op = 'Z';
    q->action = 9;
    memset(q->body, 'x', 320);
    exchange(s, q, r, "profile-line-limit");
    assert(!r->feedback.failed && !strcmp(r->text, "PROFILE SAVED\r\n"));
    q->body[320] = 'x';
    exchange(s, q, r, "profile-line-overflow");
    assert(r->feedback.failed && !strcmp(r->text, "ERR profile text\r\n"));
    strcpy(q->body, "not\ta line");
    exchange(s, q, r, "profile-line-control");
    assert(r->feedback.failed && !strcmp(r->text, "ERR profile text\r\n"));
    strcpy(q->body, "\xc2\x85");
    exchange(s, q, r, "profile-line-store-rejected");
    assert(r->feedback.failed && !strcmp(r->text, "ERR extras storage\r\n"));
    q->action = 7;
    exchange(s, q, r, "profile-line-preserved");
    assert(!r->feedback.failed && r->page.kind == OPERATION_PAGE_PROFILE);
    const char *bio = r->page.data.profile.bio;
    assert(strlen(bio) == 320 && strspn(bio, "x") == 320);
    q->action = 9;
    q->body[0] = 0;
    exchange(s, q, r, "profile-line-clear");
    assert(!r->feedback.failed && !r->service_action && !r->board_refresh);
}

static void profile_requests(SessionCore *s, BoardRequest *q, BoardResult *r, uint32_t article) {
    profile_line_requests(s, q, r);
    memset(q, 0, sizeof(*q));
    q->op = 'Z';
    q->action = 8;
    strcpy(q->title, "Test Handle");
    exchange(s, q, r, "profile-save-handle");
    assert(!r->feedback.failed && !strcmp(r->text, "PROFILE SAVED\r\n"));
    strcpy(q->title, "invalid\nhandle");
    exchange(s, q, r, "profile-reject-multiline-handle");
    assert(r->feedback.failed && !strcmp(r->text, "ERR profile text\r\n"));

    memset(q, 0, sizeof(*q));
    q->op = ')';
    q->action = 'V';
    exchange(s, q, r, "profile-reject-private-handle");
    assert(r->feedback.failed && !r->board_refresh);

    q->action = 'B';
    strcpy(q->body, "Alpha\nBeta");
    exchange(s, q, r, "profile-bio-save");
    assert(!r->feedback.failed && r->service_action == '0' && r->service_number == 1);
    profile_documents(s, q, r);

    memset(q, 0, sizeof(*q));
    q->op = 'Z';
    q->action = 17;
    q->number = article;
    /* Neither the supplied login nor the selected board selects the author. */
    strcpy(q->username, "ignored");
    q->board = 999;
    exchange(s, q, r, "profile-by-article");
    assert(!r->selected && !r->board && !r->content.kind);
    assert(!r->feedback.article_access_id && !r->feedback.seen);
    assert(!r->feedback.failed && r->page.kind == OPERATION_PAGE_PROFILE);
    const MemberProfile *profile = &r->page.data.profile;
    assert(profile->user == s->user && !strcmp(profile->handle, "Test Handle"));
    assert(!strcmp(profile->name, "apiuser") && !strcmp(s->username, "apiuser"));
    assert(!strcmp(profile->bio, "Alpha\nBeta"));
    assert(strstr(r->text, "HANDLE Test Handle\r\nBIO \r\n"));
    assert(strstr(r->text, "PROFILEBODY 10\r\nAlpha\nBetaEND PROFILE\r\n"));
    assert(!r->feedback.page_found);
    q->number = 0;
    exchange(s, q, r, "profile-zero-article");
    assert(r->feedback.failed && !strcmp(r->text, "ERR no article\r\n"));
    assert(r->page.kind == OPERATION_PAGE_NONE && !r->content.kind &&
           !r->feedback.article_access_id);
    q->number = article + 1;
    exchange(s, q, r, "profile-missing-article");
    assert(r->feedback.failed && !strcmp(r->text, "ERR no article\r\n"));
    assert(r->page.kind == OPERATION_PAGE_NONE && !r->selected && !r->draft_body[0]);

    memset(q, 0, sizeof(*q));
    q->op = 'Z';
    q->action = 10;
    strcpy(q->title, "Test Handle");
    exchange(s, q, r, "profile-search-list");
    assert(!r->feedback.failed && r->page.kind == OPERATION_PAGE_PROFILES);
    assert(r->page.data.profiles.count == 1 && r->page.data.profiles.rows[0].user == s->user);
    assert(strstr(r->text, " apiuser Test Handle\r\nEND NEXT 0\r\n"));
    assert(!strstr(r->text, "Alpha"));
    assert(r->feedback.page_found && !r->feedback.page_next);
    q->notes_unread = 1;
    exchange(s, q, r, "profile-search-detail");
    assert(!r->feedback.failed && r->page.kind == OPERATION_PAGE_PROFILE);
    assert(r->page.data.profile.user == s->user && strstr(r->text, "END NEXT 0\r\n"));
    assert(strstr(r->text, "HANDLE Test Handle\r\nBIO Alpha\nBeta\r\n"));
    assert(!strstr(r->text, "PROFILEBODY") && r->feedback.page_found);

    strcpy(q->title, "No matching handle");
    exchange(s, q, r, "profile-search-empty");
    assert(!r->feedback.failed && r->page.kind == OPERATION_PAGE_PROFILES);
    assert(!r->page.data.profiles.count && r->feedback.page_found);
    assert(!strcmp(r->text, "PROFILES No matching handle\r\nEND NEXT 0\r\n"));
}

/* Rejected changes cannot publish an epoch, prompt or refreshed rights. */
static void member_change_denials(SessionCore *s, BoardRequest *q, BoardResult *r) {
    static const struct {
        char op;
        int action;
    } denied[] = {
        {'%', 'A'},
        {'%', 'L'},
        {'%', 'G'},
        {'%', 'D'},
        {'%', '?'},
        {'%', 'P'},
        {')', 'G'},
        {'}', 'g'},
        {'x', 0},
        {'y', 0},
        {'~', 0},
        {'~', 1},
        {BOARD_MEMBER_LIFECYCLE, MEMBER_DELETE},
    };
    uint32_t epoch = s->user_epoch;
    for (size_t i = 0; i < sizeof(denied) / sizeof(*denied); i++) {
        memset(q, 0, sizeof(*q));
        q->op = denied[i].op;
        q->action = denied[i].action;
        q->number = 999;
        q->board = 1;
        q->cursor = 1;
        const char *step = q->op == ')'   ? "groupmove-denied"
                           : q->op == '}' ? "boardgroup-denied"
                                          : "member-change-denied";
        exchange(s, q, r, step);
        assert(r->feedback.failed && !strcmp(r->text, "ERR admin required\r\n"));
        assert(!r->revoked && !r->account_user && !r->account_epoch && !r->password_changed);
        assert(!r->service_action && !r->service_number && !r->member_removal);
        assert(!r->member_rights.user && r->member_display == MEMBER_DISPLAY_NONE);
        assert(!r->all_accounts_changed && !r->board_refresh);
        assert(r->page.kind == OPERATION_PAGE_NONE && s->user_epoch == epoch);
    }
}

/* A stored page is not a request to apply it to the live connection.
 * Use different language and pager values to catch swapped request fields. */
static void terminal_preferences(SessionCore *s, BoardRequest *q, BoardResult *r) {
    memset(q, 0, sizeof(*q));
    q->op = 'V';
    exchange(s, q, r, "preferences-empty");
    assert(!r->feedback.failed && !strcmp(r->text, "PREFS NONE\r\n"));
    assert(r->page.kind == OPERATION_PAGE_PREFERENCES && !r->page.data.preferences.present);
    assert(!r->preferences && !r->feedback.preferences_saved);

    q->number = 1;
    q->cursor = 1;
    q->scope = 1;
    q->audit_article = 97;
    q->audit_actor = 30;
    q->ui_aux = 5;
    strcpy(q->title, "0");
    exchange(s, q, r, "preferences-save");
    assert(!r->feedback.failed && r->feedback.preferences_saved && !r->preferences);
    assert(!strcmp(r->text, "PREFS SAVED en OFF\r\n"));
    assert(r->page.kind == OPERATION_PAGE_PREFERENCES && r->page.data.preferences.present);
    assert(r->page.data.preferences.language == 1 && !r->page.data.preferences.pager);
    assert(r->page.data.preferences.columns == 97 && !r->columns);

    q->audit_article = 90;
    strcpy(q->title, "01");
    exchange(s, q, r, "preferences-invalid-pager");
    assert(r->feedback.failed && !strcmp(r->text, "ERR preferences\r\n"));
    assert(!r->feedback.preferences_saved && !r->preferences &&
           r->page.kind == OPERATION_PAGE_NONE);
    strcpy(q->title, "1");
    q->cursor = UINT32_MAX;
    exchange(s, q, r, "preferences-invalid-language");
    assert(r->feedback.failed && !strcmp(r->text, "ERR preferences\r\n"));
    assert(!r->feedback.preferences_saved && !r->preferences &&
           r->page.kind == OPERATION_PAGE_NONE);

    q->cursor = 0;
    q->title[0] = 0;
    exchange(s, q, r, "preferences-empty-pager");
    assert(r->feedback.failed && !strcmp(r->text, "ERR preferences\r\n"));
    assert(!r->feedback.preferences_saved && r->page.kind == OPERATION_PAGE_NONE);
    q->number = UINT32_MAX;
    exchange(s, q, r, "preferences-unknown-selector");
    assert(r->feedback.failed && !strcmp(r->text, "ERR preferences\r\n"));
    assert(!r->feedback.preferences_saved && r->page.kind == OPERATION_PAGE_NONE);

    q->cursor = UINT32_MAX;
    strcpy(q->title, "1");
    q->number = 0;
    exchange(s, q, r, "preferences-query");
    assert(!r->feedback.failed && !r->feedback.preferences_saved && !r->preferences);
    assert(!strcmp(r->text, "PREFS STORED en OFF\r\n"));
    assert(r->page.kind == OPERATION_PAGE_PREFERENCES && r->page.data.preferences.columns == 97);
    assert(!r->columns && !r->rows && !r->ui_aux);

    q->number = 2;
    exchange(s, q, r, "preferences-load");
    assert(!r->feedback.failed && !r->feedback.preferences_saved && r->preferences);
    assert(!strcmp(r->text, "PREFS LOADED en OFF\r\n"));
    assert(r->language == 1 && !r->pager && r->editor_preference == 1);
    assert(r->columns == 97 && r->rows == 30 && r->ui_aux == 5);
}

static void display_settings(SessionCore *s, BoardRequest *q, BoardResult *r) {
    memset(q, 0, sizeof(*q));
    q->op = 'V';
    q->number = 5;
    strcpy(q->title, "en");
    exchange(s, q, r, "language-save");
    assert(!r->feedback.failed && r->feedback.display_language_reply);
    assert(!strcmp(r->display_language, "en") && !strcmp(r->text, "LANG SAVED en\r\n"));
    strcpy(q->title, "invalid language");
    exchange(s, q, r, "language-denied");
    assert(r->feedback.failed && r->feedback.display_language_reply && !r->display_language[0]);

    q->number = BOARD_PREF_SAVE_THEME;
    q->display_theme = DISPLAY_THEME_CONTRAST;
    exchange(s, q, r, "theme-save");
    assert(!r->feedback.failed && r->feedback.display_theme_reply &&
           !r->feedback.display_language_reply);
    assert(r->saved_theme == DISPLAY_THEME_CONTRAST && !strcmp(r->text, "THEME SAVED\r\n"));
    q->display_theme = DISPLAY_THEME_COUNT;
    exchange(s, q, r, "theme-denied");
    assert(r->feedback.failed && r->feedback.display_theme_reply &&
           r->saved_theme == DISPLAY_THEME_UNSET);

    memset(q, 0, sizeof(*q));
    q->op = BOARD_SAVE_CHARSET;
    q->charset = CHARSET_EUC_JP;
    exchange(s, q, r, "charset-save");
    assert(!r->feedback.failed && r->feedback.charset_reply && !r->feedback.display_theme_reply);
    assert(r->saved_charset == CHARSET_EUC_JP && !strcmp(r->text, "CHARSET SAVED\r\n"));
    q->charset = CHARSET_COUNT;
    exchange(s, q, r, "charset-denied");
    assert(r->feedback.failed && r->feedback.charset_reply && r->saved_charset == CHARSET_UNSET);
}

static void member_preferences(SessionCore *s, BoardRequest *q, BoardResult *r, int verify) {
    memset(q, 0, sizeof(*q));
    q->op = '%';
    exchange(s, q, r, "own-rights");
    assert(!r->feedback.failed && r->member_display == MEMBER_DISPLAY_RIGHTS);
    assert(r->member_rights.user == s->user && r->member_rights.state == MEMBER_STATE_ACTIVE);

    q->op = 'V';
    if (!verify) {
        q->number = 4;
        exchange(s, q, r, "ui-preference-clear");
        assert(!r->feedback.failed && r->feedback.ui_profile_saved && !r->ui_profile[0]);
        assert(!strcmp(r->text, "UI PREF SAVED DEFAULT\r\n"));
        strcpy(q->title, "wwiv");
        exchange(s, q, r, "ui-preference-save");
        assert(!r->feedback.failed && r->feedback.ui_profile_saved);
        assert(!strcmp(r->ui_profile, "wwiv"));
        strcpy(q->title, "not valid");
        exchange(s, q, r, "ui-preference-rejected");
        assert(r->feedback.failed && !r->feedback.ui_profile_saved && !r->ui_profile[0]);
    }
    q->number = 3;
    q->title[0] = 0;
    exchange(s, q, r, "ui-preference-preserved");
    assert(!r->feedback.failed && !r->feedback.ui_profile_saved);
    assert(!strcmp(r->ui_profile, "wwiv") && !strcmp(r->text, "UI PREF STORED wwiv\r\n"));

    memset(q, 0, sizeof(*q));
    q->op = 'Z';
    q->action = 7;
    strcpy(q->username, "apiuser");
    exchange(s, q, r, "profile-by-login");
    assert(!r->feedback.failed && r->page.kind == OPERATION_PAGE_PROFILE);
    assert(!strcmp(r->page.data.profile.handle, "Test Handle"));
}

/* Legacy P reports invalid commands as chat actions. Typed p uses a failed result. */
static void chat_requests(SessionCore *s, BoardRequest *q, BoardResult *r) {
    memset(q, 0, sizeof(*q));
    q->op = '&';
    q->action = 'P';
    strcpy(q->body, "/TALK OFF");
    exchange(s, q, r, "chat-receive-off");
    assert(!r->feedback.failed && r->chat_action == 'P' && r->chat_preferences.deny);
    uint32_t revision = r->chat_preferences.revision;
    assert(revision && r->chat_user == s->user);
    assert(!strcmp(r->chat_login, "apiuser") && !strcmp(r->chat_name, "Test Handle"));

    strcpy(q->body, "/TALK OFF extra");
    exchange(s, q, r, "chat-invalid-command");
    assert(!r->feedback.failed && r->chat_action == 'E' && !r->chat_user);
    const char *invalid[] = {"/TALK 42", "/MUTES extra", "/MUTE",
                             "/MUTE ",   "/UNMUTE ",     "/mute name"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); i++) {
        strcpy(q->body, invalid[i]);
        exchange(s, q, r, "chat-reject-preference");
        assert(!r->feedback.failed && r->chat_action == 'E' && !r->chat_user);
    }
    strcpy(q->body, "/MUTE apiuser");
    exchange(s, q, r, "chat-reject-self-mute");
    assert(!r->feedback.failed && r->chat_action == 'E' && !r->chat_user);

    /* A typed query cannot execute a legacy command in its unused body. */
    q->action = 'p';
    q->number = CHAT_PREF_QUERY;
    strcpy(q->body, "/TALK ON");
    exchange(s, q, r, "chat-typed-query-ignores-slash");
    assert(!r->feedback.failed && r->chat_action == 'p' && r->chat_user == s->user);
    assert(r->chat_preferences.deny && r->chat_preferences.revision == revision);
    q->number = CHAT_PREF_UNMUTE + 1;
    exchange(s, q, r, "chat-invalid-setting");
    assert(r->feedback.failed && !strcmp(r->text, "ERR command\r\n"));
    assert(!r->chat_action && !r->chat_user);
    q->number = CHAT_PREF_MUTE;
    strcpy(q->body, "apiuser");
    exchange(s, q, r, "chat-reject-typed-self-mute");
    assert(r->feedback.failed && !r->chat_action && !r->chat_user);

    q->action = 'K';
    exchange(s, q, r, "chat-reject-member-kick");
    assert(r->feedback.failed && r->chat_action == '!' && !r->chat_kick_user);
    assert(!strcmp(r->text, "ERR admin required\r\n"));

    /* Ordinary text resembling a preference command must remain a message. */
    q->action = 'D';
    q->chat_target = 77;
    q->chat_generation = UINT64_C(4294967311);
    strcpy(q->body, "/TALK ON");
    exchange(s, q, r, "chat-private-target");
    assert(!r->feedback.failed && r->chat_action == 'D' && !strcmp(r->text, q->body));
    assert(r->chat_target == q->chat_target && r->chat_generation == q->chat_generation);
    assert(r->chat_preferences.deny && r->chat_preferences.revision == revision);
}

static void chat_after_restart(SessionCore *s, BoardRequest *q, BoardResult *r) {
    memset(q, 0, sizeof(*q));
    q->op = '&';
    q->action = 'p';
    q->number = CHAT_PREF_QUERY;
    exchange(s, q, r, "chat-query-after-restart");
    assert(!strcmp(r->chat_login, "apiuser") && !strcmp(r->chat_name, "Test Handle"));
    assert(!r->feedback.failed && r->chat_preferences.deny);
    uint32_t revision = r->chat_preferences.revision;
    q->number = CHAT_PREF_RECEIVE_ON;
    exchange(s, q, r, "chat-typed-receive-on");
    assert(!r->feedback.failed && r->chat_action == 'p' && !r->chat_preferences.deny);
    assert(r->chat_preferences.revision == revision + 1);
    q->action = 'P';
    strcpy(q->body, "/MUTES");
    exchange(s, q, r, "chat-legacy-query");
    assert(!r->feedback.failed && r->chat_action == 'P' && !r->chat_preferences.deny);
    assert(r->chat_preferences.revision == revision + 1);
}

/* The same non-manager can choose a personal input mode but cannot change
 * the shared layout of a board or the site-wide default. */
static void shared_and_personal_modes(SessionCore *s, BoardRequest *q, BoardResult *r, int verify) {
    memset(q, 0, sizeof(*q));
    q->op = BOARD_NET_COCK;
    if (!verify) {
        q->action = NET_MODE;
        exchange(s, q, r, "net-mode-empty");
        assert(!r->feedback.failed && r->service_action == NET_MODE && !r->service_number);
        q->action = NET_SET_MODE;
        q->number = 1;
        exchange(s, q, r, "net-mode-command");
        assert(!r->feedback.failed && r->service_action == NET_SET_MODE && r->service_number == 1);
        q->number = 2;
        exchange(s, q, r, "net-mode-invalid");
        assert(r->feedback.failed && !r->service_number && !r->revoked);

        q->op = BOARD_WANI;
        q->action = WANI_VIEW_SET;
        q->scope = WANI_VIEW_FLAT;
        for (uint32_t board = 0; board <= 1; board++) {
            q->number = board;
            exchange(s, q, r, q->number ? "wani-board-denied" : "wani-site-denied");
            assert(r->feedback.failed && r->service_action == WANI_VIEW_SET && !r->revoked);
        }
    }
    memset(q, 0, sizeof(*q));
    q->op = BOARD_WANI;
    q->action = WANI_VIEW_GET;
    q->number = 1;
    exchange(s, q, r, "wani-default-view");
    assert(!r->feedback.failed && r->service_action == WANI_VIEW_GET);
    assert(r->service_number == WANI_VIEW_MNOTES);
    q->op = BOARD_NET_COCK;
    q->action = NET_MODE;
    q->number = 0;
    exchange(s, q, r, "net-mode-preserved");
    assert(!r->feedback.failed && r->service_action == NET_MODE && r->service_number == 1);
}

/* The PDS date can move backwards, unlike a completed news scan. */
static void wwiv_file_date(SessionCore *s, BoardRequest *q, BoardResult *r, int verify) {
    memset(q, 0, sizeof(*q));
    q->op = BOARD_WWIV;
    uint64_t earlier = UINT64_MAX;
    assert(date_filter("1999-01-01", &earlier));
    assert(earlier != UINT64_MAX);
    if (!verify) {
        q->action = WWIV_FILE_DATE_SET;
        strcpy(q->title, "2000-02-29");
        exchange(s, q, r, "wwiv-date-save");
        assert(!r->feedback.failed && r->since > earlier && !r->service_number);
        strcpy(q->title, "1999-01-01");
        exchange(s, q, r, "wwiv-date-rewind");
        assert(!r->feedback.failed && r->since == earlier && !r->feedback.checkpoint_saved);
        strcpy(q->title, "1999-02-29");
        exchange(s, q, r, "wwiv-date-reject");
        assert(r->feedback.failed && !r->since && r->service_action == WWIV_FILE_DATE_SET);
    }
    q->action = WWIV_FILE_DATE_GET;
    exchange(s, q, r, "wwiv-date-preserved");
    assert(!r->feedback.failed && r->service_action == WWIV_FILE_DATE_GET);
    assert(r->since == earlier && !r->until && !r->service_number);
}

static void wwiv_settings(SessionCore *s, BoardRequest *q, BoardResult *r) {
    memset(q, 0, sizeof(*q));
    q->op = BOARD_WWIV;
    q->action = WWIV_MENU_SET;
    q->number = 3;
    exchange(s, q, r, "wwiv-menu-upper-bound");
    assert(!r->feedback.failed && r->service_action == WWIV_MENU_SET && r->since == 3);

    q->number = 4;
    exchange(s, q, r, "wwiv-menu-out-of-range");
    assert(r->feedback.failed && r->service_action == WWIV_MENU_SET);
    assert(!r->since && !strcmp(r->text, "ERR member storage unavailable\r\n"));

    q->action = WWIV_FILE_DATE_SET;
    strcpy(q->title, "invalid-date");
    exchange(s, q, r, "wwiv-invalid-file-date");
    assert(r->feedback.failed && r->service_action == WWIV_FILE_DATE_SET);
    wwiv_file_date(s, q, r, 0);

    memset(q, 0, sizeof(*q));
    q->op = BOARD_WWIV;
    q->action = WWIV_MENU_GET;
    exchange(s, q, r, "wwiv-menu-preserved");
    assert(!r->feedback.failed && r->service_action == WWIV_MENU_GET && r->since == 3);
}

/* The same account uses four independent scan lists, even on a one-board system. */
enum { SCAN_MMM, SCAN_BIG_MODEL, SCAN_WWIV, SCAN_ERIKA };
enum { RETAINED_LISTS = (1u << SCAN_MMM) | (1u << SCAN_WWIV) };
typedef struct {
    char op;
    int load, save;
    const char *name;
} ScanCommands;

static const ScanCommands scan_commands[] = {
    [SCAN_MMM] = {BOARD_NOTE_VIEW, 'D', 'W', "mmm-list"},
    [SCAN_BIG_MODEL] = {BOARD_NOTE_VIEW, 'd', 'w', "big-model-list"},
    [SCAN_WWIV] = {BOARD_WWIV, WWIV_SCANLIST_GET, WWIV_SCANLIST_SAVE, "wwiv-list"},
    [SCAN_ERIKA] = {BOARD_ERIKA, ERIKA_SCAN_LOAD, ERIKA_SCAN_SAVE, "erika-list"},
};

static void check_scanlists(SessionCore *s, BoardRequest *q, BoardResult *r, unsigned saved) {
    for (size_t i = 0; i < sizeof(scan_commands) / sizeof(*scan_commands); i++) {
        const ScanCommands *cmd = &scan_commands[i];
        memset(q, 0, sizeof(*q));
        q->op = cmd->op;
        q->action = cmd->load;
        exchange(s, q, r, cmd->name);
        assert(!r->feedback.failed && r->page.kind == OPERATION_PAGE_MMM_SCANLIST);
        const MmmScanList *list = &r->page.data.mmm_scanlist;
        if (saved & (1u << i)) {
            assert(list->custom && list->count == 1 && list->rows[0].board == 1);
        } else {
            assert(!list->custom && !list->count);
        }
    }
}

static void change_scanlists(SessionCore *s, BoardRequest *q, BoardResult *r) {
    check_scanlists(s, q, r, 0);
    unsigned saved = 0;
    for (size_t i = 0; i < sizeof(scan_commands) / sizeof(*scan_commands); i++) {
        const ScanCommands *cmd = &scan_commands[i];
        memset(q, 0, sizeof(*q));
        q->op = cmd->op;
        q->action = cmd->save;
        q->mmm_scanlist.count = 1;
        q->mmm_scanlist.targets[0].board = 1;
        exchange(s, q, r, "save-scanlist");
        assert(!r->feedback.failed && r->page.kind == OPERATION_PAGE_NONE);

        q->mmm_scanlist.count = 2;
        q->mmm_scanlist.targets[1].board = 1;
        exchange(s, q, r, "reject-duplicate-board");
        assert(r->feedback.failed && r->page.kind == OPERATION_PAGE_NONE);
        saved |= 1u << i;
        check_scanlists(s, q, r, saved);
    }
    memset(q, 0, sizeof(*q));
    q->op = BOARD_ERIKA;
    q->action = ERIKA_SCAN_SAVE;
    exchange(s, q, r, "reset-erika-list");
    assert(!r->feedback.failed);
    q->op = BOARD_NOTE_VIEW;
    q->action = 'w';
    exchange(s, q, r, "reset-big-model-list");
    assert(!r->feedback.failed);
}

static void erika_settings(SessionCore *s, BoardRequest *q, BoardResult *r, int verify) {
    memset(q, 0, sizeof(*q));
    q->op = BOARD_ERIKA;
    if (!verify) {
        q->action = ERIKA_MODE_SAVE;
        q->number = ERIKA_MODE_MASK;
        exchange(s, q, r, "erika-mode-save");
        assert(!r->feedback.failed && r->service_number == ERIKA_MODE_MASK);
        q->number = ERIKA_MODE_MASK + 1;
        exchange(s, q, r, "erika-mode-invalid");
        assert(r->feedback.failed && !r->service_number && r->service_action == ERIKA_MODE_SAVE);
        assert(!r->since && !strcmp(r->text, "ERR member storage unavailable\r\n"));
    }
    q->action = ERIKA_MODE_LOAD;
    q->number = 0;
    exchange(s, q, r, "erika-mode-load");
    assert(!r->feedback.failed && r->service_number == ERIKA_MODE_MASK);
    q->op = BOARD_WWIV;
    q->action = WWIV_MENU_GET;
    exchange(s, q, r, "wwiv-menu-independent");
    assert(!r->feedback.failed && r->since == 3);
}

static void note_requests(SessionCore *s, BoardRequest *q, BoardResult *r, uint32_t article) {
    memset(q, 0, sizeof(*q));
    q->op = BOARD_NOTE_VIEW;
    q->board = 1;
    strcpy(q->title, "API");
    exchange(s, q, r, "note-roots");
    assert(!r->feedback.failed && r->page.kind == OPERATION_PAGE_ARTICLES);
    assert(r->page.data.articles.count == 1 && r->page.data.articles.rows[0].id == article);

    q->number = article;
    exchange(s, q, r, "note-no-replies");
    assert(!r->feedback.failed && r->page.kind == OPERATION_PAGE_ARTICLES);
    assert(r->page.data.articles.count == 0);

    q->number = article + 1;
    exchange(s, q, r, "note-missing-root");
    assert(r->feedback.failed && r->page.kind == OPERATION_PAGE_NONE);

    memset(q, 0, sizeof(*q));
    q->op = BOARD_NOTE_VIEW;
    q->board = 1;
    q->action = 'F';
    exchange(s, q, r, "note-flat");
    assert(!r->feedback.failed && r->page.kind == OPERATION_PAGE_ARTICLES);
    assert(r->page.data.articles.count == 1 && r->page.data.articles.rows[0].id == article);

    /* Opening a window must not advance either UI's checkpoint. */
    const char actions[] = {'C', 'c'};
    for (size_t i = 0; i < sizeof(actions); i++) {
        q->action = actions[i];
        q->scope = 1;
        exchange(s, q, r, i ? "flat-window-list" : "mmm-window-list");
        assert(!r->feedback.failed && !r->feedback.checkpoint_saved);
        assert(r->page.kind == OPERATION_PAGE_MMM_SCANLIST);
        uint64_t since = r->since;
        q->scope = 0;
        exchange(s, q, r, i ? "flat-window" : "mmm-window");
        assert(!r->feedback.failed && !r->feedback.checkpoint_saved);
        assert(r->page.kind == OPERATION_PAGE_NONE && r->since == since);
    }
}

/* Check the text protocol independently of the structured page. Only FIND
 * and NEWS include a board number between the article and its parent. */
static void check_article_listing(const BoardResult *r, const char *header, uint32_t article,
                                  int include_board) {
    char expected[160];
    snprintf(expected, sizeof(expected), "%s\r\n%u %s0 API article\r\nEND NEXT 0\r\n", header,
             article, include_board ? "1 " : "");
    assert(!strcmp(r->text, expected));
    assert(!r->feedback.failed && r->feedback.page_found && !r->feedback.page_next);
    assert(!r->feedback.article_access && !r->feedback.seen);
}

static void check_article_rejection(const BoardResult *r, const char *message) {
    assert(r->feedback.failed && !strcmp(r->text, message));
    assert(!r->feedback.page_found && !r->feedback.article_access && !r->feedback.seen);
    assert(!r->revoked && !r->content.kind && r->page.kind == OPERATION_PAGE_NONE);
    assert(!r->draft_body[0]);
}

/* The worker checks manager authority before target lookup. An ordinary
 * member can edit their own article, but cannot inspect or hide it. */
static void article_target_denials(SessionCore *s, BoardRequest *q, BoardResult *r, uint32_t id) {
    uint32_t current = s->current;
    memset(q, 0, sizeof(*q));
    q->board = 1;
    for (const char *operation = "hri"; *operation; operation++) {
        q->op = *operation;
        q->number = id;
        exchange(s, q, r, "moderation-denied-owner");
        check_article_rejection(r, "ERR admin required\r\n");
        q->number = UINT32_MAX;
        exchange(s, q, r, "moderation-denied-missing");
        check_article_rejection(r, "ERR admin required\r\n");
    }
    q->op = 'Z';
    q->action = 2;
    exchange(s, q, r, "retitle-missing-before-title");
    check_article_rejection(r, "ERR no article\r\n");
    q->action = 1;
    exchange(s, q, r, "withdraw-missing-before-confirm");
    check_article_rejection(r, "ERR no article\r\n");
    assert(!r->selected && s->current == current);
}

/* The same out-of-range cursor has different wire errors. A rejected update
 * or unconfirmed withdrawal must leave the original readable. */
static void rejected_article_requests(SessionCore *s, BoardRequest *q, BoardResult *r,
                                      uint32_t article) {
    memset(q, 0, sizeof(*q));
    q->board = 1;
    q->op = 'f';
    q->cursor = UINT32_MAX;
    exchange(s, q, r, "search-empty-query");
    check_article_rejection(r, "ERR search query\r\n");
    strcpy(q->title, "API");
    exchange(s, q, r, "search-invalid-cursor");
    check_article_rejection(r, "ERR search cursor\r\n");

    q->op = 'T';
    q->number = article;
    exchange(s, q, r, "tree-invalid-cursor");
    check_article_rejection(r, "ERR tree cursor\r\n");

    memset(q, 0, sizeof(*q));
    q->board = 1;
    q->number = article;
    q->op = 'Z';
    q->action = 2;
    exchange(s, q, r, "retitle-empty");
    check_article_rejection(r, "ERR title 1..80 bytes, no controls\r\n");
    q->action = 1;
    exchange(s, q, r, "withdraw-unconfirmed");
    char expected[64];
    snprintf(expected, sizeof(expected), "WITHDRAW CONFIRM %u\r\n", article);
    assert(!r->feedback.failed && !strcmp(r->text, expected));

    q->op = 'R';
    q->action = 0;
    exchange(s, q, r, "read-after-rejected-changes");
    assert(!r->feedback.failed && r->content.id == article);
    assert(!strcmp(r->content.title, "API article") && strstr(r->draft_body, "END NEXT 999"));
}

static void extended_article_requests(SessionCore *s, BoardRequest *q, BoardResult *r,
                                      uint32_t article) {
    memset(q, 0, sizeof(*q));
    q->op = 'Z';
    q->board = 1;
    q->action = 11;
    strcpy(q->title, "invalid-date");
    exchange(s, q, r, "news-invalid-date");
    assert(r->feedback.failed && !strcmp(r->text, "ERR extended syntax\r\n"));
    assert(!r->feedback.page_found && r->page.kind == OPERATION_PAGE_NONE);

    /* An explicit time range takes precedence over the legacy date string. */
    q->since = 1;
    q->until = UINT64_MAX;
    exchange(s, q, r, "news-explicit-range");
    check_article_listing(r, "NEWS HERE invalid-date", article, 1);
    assert(!r->feedback.failed && r->feedback.page_found && !r->feedback.page_next);
    assert(r->page.kind == OPERATION_PAGE_ARTICLES && r->page.data.articles.count == 1);
    assert(r->page.data.articles.rows[0].id == article && strstr(r->text, "END NEXT 0\r\n"));

    q->since = 0;
    q->until = 0;
    q->action = 4;
    strcpy(q->title, "API");
    exchange(s, q, r, "scan-empty-author");
    assert(r->feedback.failed && !strcmp(r->text, "ERR find syntax\r\n"));
    assert(!r->sequence && !r->feedback.page_found);
    strcpy(q->username, "*");
    exchange(s, q, r, "scan-first-match");
    assert(!r->feedback.failed && r->sequence && r->direct && r->board == 1);
    assert(r->content.kind == 1 && r->content.id == article);
    q->cursor = article + 1;
    exchange(s, q, r, "scan-complete");
    assert(!r->feedback.failed && r->sequence && !r->direct && !r->content.kind);
    assert(!strcmp(r->text, "SCAN END\r\n"));

    q->action = 5;
    q->scope = 2;
    q->number = article;
    exchange(s, q, r, "direct-wrong-root");
    assert(r->feedback.failed && !strcmp(r->text, "ERR no article\r\n"));
    assert(!r->direct && !r->content.kind && !r->draft_body[0]);
}

/* The list cursor limits the returned rows, not the unread total or the
 * first unread article. Viewing either result must not acknowledge it. */
static void unread_requests(SessionCore *s, BoardRequest *q, BoardResult *r, uint32_t id) {
    memset(q, 0, sizeof(*q));
    q->board = 1;
    q->op = 'n';
    exchange(s, q, r, "next-unread-empty");
    assert(!r->feedback.failed && !strcmp(r->text, "NO UNREAD\r\n"));
    assert(!r->selected && !r->content.kind && !r->feedback.article_access);

    q->number = id;
    q->op = 'u';
    exchange(s, q, r, "mark-unseen");
    char expected[64];
    snprintf(expected, sizeof(expected), "UNSEEN %u\r\n", id);
    assert(!r->feedback.failed && !r->feedback.seen && !strcmp(r->text, expected));
    assert(!r->feedback.article_access && r->page.kind == OPERATION_PAGE_NONE);

    q->op = 'v';
    q->cursor = id + 1;
    exchange(s, q, r, "unread-past-end");
    assert(!r->feedback.failed && r->page.kind == OPERATION_PAGE_UNREAD);
    const ArticleUnreadPage *page = &r->page.data.unread;
    assert(page->total == 1 && page->first == id && !page->count && !page->next);
    assert(!strcmp(r->text, "UNREAD 1\r\nEND NEXT 0\r\n"));

    q->op = 'n';
    exchange(s, q, r, "next-unread-first");
    assert(!r->feedback.failed && r->selected == id && r->content.id == id);
    assert(r->feedback.article_access == 'R' && r->feedback.article_access_id == id);
    assert(!r->feedback.seen && !r->feedback.page_found && strstr(r->draft_body, "END NEXT 999"));

    q->op = 'v';
    q->cursor = 0;
    exchange(s, q, r, "unread-after-body");
    assert(!r->feedback.failed && r->page.kind == OPERATION_PAGE_UNREAD);
    page = &r->page.data.unread;
    assert(page->total == 1 && page->count == 1 && page->rows[0].summary.id == id);
    assert(page->rows[0].root == id && !r->feedback.article_access && !r->feedback.seen);
    assert(!r->selected && !r->content.kind && !r->draft_body[0]);

    q->op = 's';
    exchange(s, q, r, "acknowledge-unread");
    assert(r->feedback.seen && !r->feedback.failed);
    q->op = 'n';
    exchange(s, q, r, "next-unread-after-seen");
    assert(!r->feedback.failed && !strcmp(r->text, "NO UNREAD\r\n"));
    q->number = UINT32_MAX;
    exchange(s, q, r, "next-unread-unknown-thread");
    check_article_rejection(r, "ERR no article\r\n");
}

/* NET-COCK requests metadata even on a text connection. Reading the
 * header must neither select the article nor count as reading its body. */
static void article_header_requests(SessionCore *s, BoardRequest *q, BoardResult *r, uint32_t id) {
    uint32_t current = s->current;
    int structured = s->structured;
    memset(q, 0, sizeof(*q));
    q->op = BOARD_NET_COCK;
    q->action = NET_HEADER;
    q->board = 1;
    q->number = id;
    for (int mode = 0; mode <= 1; mode++) {
        s->structured = mode;
        exchange(s, q, r, mode ? "article-header-structured" : "article-header-text");
        assert(!r->feedback.failed && r->service_action == NET_HEADER);
        assert(r->content.kind == 1 && r->content.state == ARTICLE_VISIBLE);
        assert(r->content.id == id && r->content.root == id && !r->content.parent);
        assert(r->content.board == 1 && !strcmp(r->content.title, "API article"));
        assert(r->content.size && !r->text[0] && !r->draft_body[0]);
        assert(!r->selected && s->current == current && !r->feedback.seen &&
               !r->feedback.article_access);
    }
    s->structured = structured;
    q->number = UINT32_MAX;
    exchange(s, q, r, "article-header-absent");
    assert(r->feedback.failed && r->service_action == NET_HEADER && !r->content.kind);
    assert(!r->draft_body[0] && !r->selected && s->current == current &&
           !r->feedback.article_access);
}

static void enable_signature(SessionCore *s, BoardRequest *q, BoardResult *r) {
    memset(q, 0, sizeof(*q));
    q->op = BOARD_NOTE_VIEW;
    q->action = 'G';
    q->scope = 'g';
    strcpy(q->body, "-- apiuser\r\n");
    exchange(s, q, r, "signature-save");
    assert(!r->feedback.failed && !r->service_number && !strcmp(r->draft_body, q->body));
    q->scope = 'a';
    q->body[0] = 0;
    exchange(s, q, r, "signature-enable");
    assert(!r->feedback.failed && r->service_number && !strcmp(r->draft_body, "-- apiuser\r\n"));
}

/* Preparation must not sign or publish even if the request includes text.
 * Check the parent before opening an editor or returning the compose kind. */
static void article_preparation(SessionCore *s, BoardRequest *q, BoardResult *r, uint32_t root) {
    memset(q, 0, sizeof(*q));
    q->op = 'e';
    q->board = 1;
    q->append_signature = 1;
    strcpy(q->body, "unused\r\n");
    q->action = '?';
    exchange(s, q, r, "prepare-article");
    assert(!r->feedback.failed && r->service_action == 'E' && r->service_number == 1);
    assert(!r->editing && !r->selected && !r->draft_body[0] && !r->feedback.article_access);
    q->number = root;
    exchange(s, q, r, "prepare-reply");
    assert(!r->feedback.failed && r->service_action == 'E' && r->service_number == 2);
    assert(!r->editing && !r->selected && !r->draft_body[0] && !r->feedback.article_access);
    q->action = 0;
    exchange(s, q, r, "open-reply-editor");
    assert(!r->feedback.failed && r->editing && !r->service_action && !r->draft_body[0]);
    assert(!strcmp(r->text, "EDIT end with . or /CANCEL\r\n"));
    q->number = UINT32_MAX;
    exchange(s, q, r, "prepare-missing-parent");
    assert(r->feedback.failed && !r->editing && !r->service_action && !r->selected);
    assert(!strcmp(r->text, "ERR no parent\r\n") && !r->feedback.article_access);
}

/* FIND returns a page. SCAN uses the same filter but opens one article,
 * with an inclusive cursor in the chosen direction. */
static void scan_pair(SessionCore *s, BoardRequest *q, BoardResult *r, uint32_t root,
                      uint32_t reply) {
    memset(q, 0, sizeof(*q));
    q->board = 1;
    q->op = 'Z';
    q->action = 3;
    strcpy(q->username, "*");
    strcpy(q->title, "API");
    exchange(s, q, r, "find-pair");
    assert(!r->feedback.failed && r->page.kind == OPERATION_PAGE_ARTICLES);
    assert(r->page.data.articles.count == 2 && !r->sequence && !r->direct && !r->selected);
    assert(!r->feedback.article_access && !r->content.kind && !r->draft_body[0]);

    q->action = 4;
    q->cursor = UINT32_MAX;
    exchange(s, q, r, "scan-invalid-ascending");
    check_article_rejection(r, "ERR find syntax\r\n");
    assert(!r->sequence && !r->direct && !r->sequence_next);

    q->descending = 1;
    exchange(s, q, r, "scan-newest");
    assert(!r->feedback.failed && r->sequence && r->direct && r->board == 1);
    assert(r->content.id == reply && r->content.parent == root && r->sequence_next == reply - 1);
    assert(r->feedback.article_access_id == reply && !r->feedback.page_found);
    q->cursor = r->sequence_next;
    exchange(s, q, r, "scan-older");
    assert(!r->feedback.failed && r->sequence && r->direct && r->content.id == root);
    assert(r->sequence_next == root - 1 && !r->feedback.seen);

    q->descending = 0;
    q->cursor = root;
    exchange(s, q, r, "scan-forward");
    assert(!r->feedback.failed && r->content.id == root && r->sequence_next == root + 1);
    q->cursor = r->sequence_next;
    exchange(s, q, r, "scan-newer");
    assert(!r->feedback.failed && r->content.id == reply && !r->sequence_next);
    assert(!r->feedback.seen && r->feedback.article_access == 'R');
}

/* A reply is reachable through its thread and must not leak through another root. */
static void reply_requests(SessionCore *s, BoardRequest *q, BoardResult *r, uint32_t root) {
    memset(q, 0, sizeof(*q));
    q->op = 'P';
    q->board = 1;
    q->number = root;
    q->append_signature = 1;
    strcpy(q->title, "API reply");
    strcpy(q->body, "reply body\r\n");
    exchange(s, q, r, "post-reply");
    assert(!r->feedback.failed && r->selected && r->selected != root);
    uint32_t reply = r->selected;
    assert(r->feedback.article_access == 'P' && r->feedback.article_access_id == reply);

    q->op = 'C';
    exchange(s, q, r, "read-child");
    assert(!r->feedback.failed && r->content.id == reply && r->content.parent == root);
    assert(!strcmp(r->draft_body, "reply body\r\n-- apiuser\r\n"));
    assert(r->feedback.article_access == 'R' && r->feedback.article_access_id == reply);
    q->op = 'U';
    q->number = reply;
    exchange(s, q, r, "read-parent");
    assert(!r->feedback.failed && r->content.id == root && !r->content.parent);

    q->op = 'Z';
    q->action = 5;
    q->scope = 2;
    q->cursor = reply;
    exchange(s, q, r, "reply-outside-root");
    assert(r->feedback.failed && !strcmp(r->text, "ERR no article\r\n"));
    assert(!r->direct && !r->content.kind && !r->draft_body[0]);
    q->cursor = root;
    exchange(s, q, r, "reply-in-root");
    assert(!r->feedback.failed && r->direct && r->board == 1 && r->content.id == reply);
    assert(r->content.parent == root && strstr(r->draft_body, "reply body"));
    assert(!r->sequence && !r->feedback.seen && r->feedback.article_access_id == reply);

    /* Board-only requests ignore a mismatched thread. Unscoped requests
     * ignore both restrictions and return the actual destination. */
    q->scope = 1;
    q->cursor = reply;
    exchange(s, q, r, "direct-board-ignore-root");
    assert(!r->feedback.failed && r->direct && r->board == 1 && r->selected == reply);
    assert(r->feedback.article_access_id == reply && !r->feedback.seen);
    q->board = 0;
    exchange(s, q, r, "direct-board-mismatch");
    check_article_rejection(r, "ERR no article\r\n");
    assert(!r->direct && !r->board && !r->selected);
    q->scope = 0;
    exchange(s, q, r, "direct-global-reply");
    assert(!r->feedback.failed && r->direct && r->board == 1 && r->selected == reply);
    assert(r->content.parent == root && r->feedback.article_access_id == reply);
    q->number = 0;
    exchange(s, q, r, "direct-global-zero");
    check_article_rejection(r, "ERR no article\r\n");
    assert(!r->direct && !r->board && !r->selected);

    memset(q, 0, sizeof(*q));
    q->op = 'T';
    q->board = 1;
    q->number = root;
    exchange(s, q, r, "reply-tree");
    assert(!r->feedback.failed && r->page.kind == OPERATION_PAGE_TREE);
    const ArticleTreePage *tree = &r->page.data.tree;
    assert(tree->root == root && tree->count == 2);
    assert(tree->rows[0].summary.id == root && tree->rows[1].summary.id == reply);
    char child[128];
    snprintf(child, sizeof(child), "\r\n  #%u parent=%u depth=1 API reply\r\n", reply, root);
    assert(strstr(r->text, child));
    assert(r->feedback.page_found && !r->feedback.page_next && strstr(r->text, "END NEXT 0\r\n"));

    q->op = 'O';
    q->number = 0;
    exchange(s, q, r, "reply-notes");
    assert(!r->feedback.failed && r->page.kind == OPERATION_PAGE_NOTES);
    const ArticleNotesPage *notes = &r->page.data.notes;
    assert(notes->count == 1 && notes->rows[0].summary.id == root);
    assert(notes->rows[0].replies == 1 && notes->rows[0].latest == reply);
    assert(r->feedback.page_found && !r->feedback.page_next && strstr(r->text, "END NEXT 0\r\n"));
    scan_pair(s, q, r, root, reply);
}

/* Exercise the real board queue. Never reuse the previous request's room,
 * cursor or text when switching between a conference and TOPIC. */
static const ConferenceReply *conference_exchange(SessionCore *s, BoardRequest *q, BoardResult *r,
                                                  ConferenceRequest request,
                                                  ConferenceStatus expected, const char *name) {
    memset(q, 0, sizeof(*q));
    q->op = BOARD_CONFERENCE;
    q->conference = request;
    exchange(s, q, r, name);
    assert(r->page.kind == OPERATION_PAGE_CONFERENCE);
    const ConferenceReply *reply = &r->page.data.conference;
    assert(reply->status == expected && reply->action == request.action);
    assert(r->feedback.failed == (expected != CONFERENCE_OK));
    if (expected != CONFERENCE_OK) {
        assert(!reply->count && !reply->position && !reply->next && !reply->room);
        assert(!reply->rows.lines[0].text[0]);
    }
    return reply;
}

static void conference_requests(SessionCore *s, BoardRequest *q, BoardResult *r, int verify) {
    ConferenceRequest post = {.action = CONFERENCE_POST, .room = 1, .text = "Room line"};
    board_conference_session(s->slot, s->id + 1, s->user, s->user_epoch);
    conference_exchange(s, q, r, post, CONFERENCE_EXPIRED, "conference-reused-slot");
    board_conference_session(s->slot, s->id, s->user + 1, s->user_epoch);
    conference_exchange(s, q, r, post, CONFERENCE_EXPIRED, "conference-other-member");
    board_conference_session(s->slot, s->id, s->user, s->user_epoch + 1);
    conference_exchange(s, q, r, post, CONFERENCE_EXPIRED, "conference-old-epoch");

    board_conference_session(s->slot, s->id, s->user, s->user_epoch);
    const ConferenceReply *reply;
    if (!verify) {
        reply = conference_exchange(s, q, r, post, CONFERENCE_OK, "conference-post");
        assert(reply->position == 1);
        ConferenceRequest topic = {.action = TOPIC_POST, .text = "Topic line"};
        reply = conference_exchange(s, q, r, topic, CONFERENCE_OK, "conference-topic-post");
        assert(reply->position == 1);
        ConferenceRequest seen = {.action = CONFERENCE_SEEN, .room = 1, .cursor = 1};
        reply = conference_exchange(s, q, r, seen, CONFERENCE_OK, "conference-mark-room");
        assert(reply->position == 1);
    }

    /* The same line number in TOPIC must stay unread across a process restart. */
    ConferenceRequest history = {.action = CONFERENCE_HISTORY, .room = 1};
    reply = conference_exchange(s, q, r, history, CONFERENCE_OK, "conference-history");
    assert(reply->count == 1 && reply->rows.lines[0].user == s->user);
    assert(!strcmp(reply->rows.lines[0].text, "Room line"));
    assert(!strcmp(reply->rows.lines[0].name, "Test Handle"));
    ConferenceRequest unread = {.action = CONFERENCE_UNREAD, .room = 1};
    reply = conference_exchange(s, q, r, unread, CONFERENCE_OK, "conference-unread");
    assert(!reply->count);
    ConferenceRequest topic_unread = {.action = TOPIC_UNREAD};
    reply = conference_exchange(s, q, r, topic_unread, CONFERENCE_OK, "conference-topic-unread");
    assert(reply->count == 1 && reply->rows.lines[0].id == 1);
    assert(!strcmp(reply->rows.lines[0].text, "Topic line"));
    assert(!strcmp(reply->rows.lines[0].name, "Test Handle"));
    board_conference_session(s->slot, 0, 0, 0);
    conference_exchange(s, q, r, topic_unread, CONFERENCE_EXPIRED, "conference-disconnected");
}

/* Only a live session can enqueue vault work. Binary entry is a local
 * acknowledgement, not a queued file operation. */
static void vault_requests(SessionCore *s, BoardRequest *q, BoardResult *r) {
    memset(q, 0, sizeof(*q));
    q->op = '@';
    q->action = BOARD_BINARY_VAULT;
    exchange(s, q, r, "vault-binary-entry");
    assert(!r->feedback.failed && r->binary_enter && !r->deferred);

    q->op = 'Y';
    q->action = VAULT_CMD_OWNER;
    q->number = 1;
    strcpy(q->body, "unresolved");
    exchange(s, q, r, "vault-owner-required");
    assert(r->feedback.failed && !strcmp(r->text, "ERR no member\r\n"));
    assert(!r->binary_enter && !r->feedback.file_updated);
    q->cursor = UINT32_MAX;
    exchange(s, q, r, "vault-owner-missing");
    assert(r->feedback.failed && !strcmp(r->text, "ERR no member\r\n"));

    vault_worker_session(s->slot, s->id, 1);
    q->action = VAULT_CMD_BOARDSIGOP;
    strcpy(q->title, "missing");
    exchange(s, q, r, "vault-sigop-missing-member");
    assert(r->feedback.failed && !strcmp(r->text, "ERR no member\r\n"));

    /* An existing target and an explicit removal both reach the vault.
     * This fixture has no board named "missing". */
    q->cursor = s->user;
    exchange(s, q, r, "vault-sigop-resolved");
    assert(r->feedback.failed && !strcmp(r->text, "ERR no file\r\n"));
    assert(!r->feedback.file_board_updated);
    q->cursor = 0;
    exchange(s, q, r, "vault-sigop-clear");
    assert(r->feedback.failed && !strcmp(r->text, "ERR no file\r\n"));
    assert(!r->feedback.file_board_updated);

    memset(q, 0, sizeof(*q));
    q->op = 'Y';
    q->action = VAULT_CMD_LIST;
    exchange(s, q, r, "vault-empty-list");
    assert(!r->feedback.failed && r->feedback.page_found && !r->feedback.page_next);
    assert(r->page.kind == OPERATION_PAGE_FILES && !r->page.data.files.count);
    assert(!strcmp(r->text, "FILES\r\nEND NEXT 0\r\n"));

    vault_worker_session(s->slot, s->id + 1, 1);
    exchange(s, q, r, "vault-reused-slot");
    assert(r->feedback.failed && !strcmp(r->text, "ERR vault busy\r\n"));
    assert(!r->deferred && !r->feedback.page_found && r->page.kind == OPERATION_PAGE_NONE);
    vault_worker_session(s->slot, s->id + 1, 0);
}

/* Two connections use the same member's draft. The stale writer must not
 * replace or remove the copy that the other connection just saved. */
static void article_draft_requests(SessionCore *s, BoardRequest *q, BoardResult *r,
                                   uint32_t parent) {
    memset(q, 0, sizeof(*q));
    q->op = 'd';
    exchange(s, q, r, "article-draft-empty");
    assert(!r->feedback.failed && !r->draft_revision && !strcmp(r->text, "DRAFT NONE\r\n"));

    q->op = 'w';
    q->board = 1;
    q->number = parent;
    strcpy(q->title, "reply draft");
    exchange(s, q, r, "article-draft-empty-body");
    assert(!r->feedback.failed && r->draft_revision && !r->draft_loaded);
    uint32_t first = r->draft_revision;

    SessionCore other;
    session_core_init(&other, 903, 3, 1, 1);
    other.now = 1000;
    memset(q, 0, sizeof(*q));
    q->op = 'a';
    strcpy(q->username, "apiuser");
    strcpy(q->password, "api-test-password");
    exchange(&other, q, r, "article-draft-second-login");
    assert(!r->feedback.failed && other.user == s->user && r->saved_draft_notice == first);

    memset(q, 0, sizeof(*q));
    q->op = 'o';
    exchange(&other, q, r, "article-draft-resume-empty-body");
    assert(!r->feedback.failed && r->draft_loaded && r->editing && !r->draft_body[0]);
    assert(r->draft_revision == first && r->board == 1 && r->draft_parent == parent);

    q->op = 'w';
    q->board = r->board;
    q->number = r->draft_parent;
    q->cursor = first;
    q->append_signature = 1;
    strcpy(q->title, "updated reply");
    strcpy(q->body, "saved reply\r\n");
    exchange(&other, q, r, "article-draft-revise");
    assert(!r->feedback.failed && r->draft_revision > first && !r->draft_loaded);
    uint32_t updated = r->draft_revision;
    assert(session_core_logout(&other));

    strcpy(q->body, "stale reply\r\n");
    exchange(s, q, r, "article-draft-stale-save");
    assert(r->feedback.failed && !strcmp(r->text, "ERR draft conflict\r\n"));
    assert(!r->draft_revision && !r->draft_loaded && !r->draft_body[0]);
    q->op = 'X';
    exchange(s, q, r, "article-draft-stale-delete");
    assert(r->feedback.failed && !strcmp(r->text, "ERR draft conflict\r\n"));
    assert(!r->draft_revision && !r->editing);
    q->op = 'd';
    exchange(s, q, r, "article-draft-current");
    assert(!r->feedback.failed && r->draft_revision == updated && !r->draft_body[0]);
    char expected[64];
    snprintf(expected, sizeof(expected), "DRAFT STORED %u\r\n", updated);
    assert(!strcmp(r->text, expected));
}

static void article_draft_after_restart(SessionCore *s, BoardRequest *q, BoardResult *r,
                                        uint32_t parent, uint32_t saved) {
    assert(saved);
    memset(q, 0, sizeof(*q));
    q->op = 'o';
    exchange(s, q, r, "article-draft-resume-after-restart");
    assert(!r->feedback.failed && r->draft_loaded && r->editing && r->draft_revision == saved);
    assert(r->board == 1 && r->draft_parent == parent && !strcmp(r->text, "DRAFT RESUMED\r\n"));
    assert(!strcmp(r->draft_title, "updated reply") && !strcmp(r->draft_body, "saved reply\r\n"));

    q->op = 'X';
    q->cursor = saved;
    exchange(s, q, r, "article-draft-delete");
    assert(!r->feedback.failed && !strcmp(r->text, "DRAFT REMOVED\r\n"));
    assert(!r->draft_revision && !r->draft_loaded && !r->draft_body[0]);
    q->op = 'o';
    exchange(s, q, r, "article-draft-gone");
    assert(!r->feedback.failed && !strcmp(r->text, "DRAFT NONE\r\n"));
    assert(!r->draft_revision && !r->draft_loaded && !r->editing);
    assert(!r->draft_title[0] && !r->draft_body[0] && !r->draft_parent);
}

/* A stale editor must neither delete the newer revision nor expose its body. */
static void mail_draft_requests(SessionCore *s, BoardRequest *q, BoardResult *r) {
    memset(q, 0, sizeof(*q));
    q->op = 'm';
    q->action = 'w';
    strcpy(q->username, "apiuser");
    q->append_signature = 1;
    strcpy(q->title, "draft title");
    strcpy(q->body, "first draft\r\n");
    exchange(s, q, r, "mail-draft-by-login");
    assert(!r->feedback.failed && r->mail_revision && !r->mail_id && !r->mail_delivery);
    uint32_t first = r->mail_revision;

    q->action = 'W';
    q->number = s->user;
    q->mail_revision = first;
    strcpy(q->body, "revised draft\r\n");
    exchange(s, q, r, "mail-draft-by-id");
    assert(!r->feedback.failed && r->mail_revision && r->mail_revision != first);
    uint32_t revised = r->mail_revision;

    memset(q, 0, sizeof(*q));
    q->op = 'm';
    q->action = 'C';
    q->mail_revision = first;
    exchange(s, q, r, "mail-draft-stale-delete");
    assert(r->feedback.failed && r->mail_action == 'C' && !r->draft_body[0]);

    q->mail_revision = 0;
    q->action = 'F';
    exchange(s, q, r, "mail-draft-metadata");
    assert(!r->feedback.failed && r->mail_revision == revised && !r->draft_body[0]);
    assert(r->page.kind == OPERATION_PAGE_MAIL_DRAFT);
    assert(r->page.data.mail_draft.draft.to == s->user);
    assert(!r->mail_to && !r->draft_title[0]);
    char metadata[180];
    snprintf(metadata, sizeof(metadata), "MAIL DRAFT %u TO apiuser REPLY 0 TITLE draft title\r\n",
             revised);
    assert(!strcmp(r->text, metadata));

    q->action = 'O';
    exchange(s, q, r, "mail-draft-resume");
    assert(!r->feedback.failed && r->mail_revision == revised && r->mail_to == s->user);
    assert(!strcmp(r->draft_title, "draft title") && !strcmp(r->draft_body, "revised draft\r\n"));
    assert(!strcmp(r->text, metadata) && r->page.kind == OPERATION_PAGE_MAIL_DRAFT);
    assert(r->page.data.mail_draft.draft.revision == revised);

    q->action = 'C';
    q->mail_revision = revised;
    exchange(s, q, r, "mail-draft-delete");
    assert(!r->feedback.failed && !r->draft_body[0]);
    q->action = 'O';
    exchange(s, q, r, "mail-draft-gone");
    assert(r->feedback.failed && !r->draft_body[0] && !r->mail_revision);
    assert(r->page.kind == OPERATION_PAGE_NONE);

    memset(q, 0, sizeof(*q));
    q->op = BOARD_MAIL_TRANSFER;
    strcpy(q->body, "FILE 0");
    exchange(s, q, r, "mail-invalid-file");
    assert(r->feedback.failed && !strcmp(r->text, "ERR no file\r\n"));
    assert(!r->binary_enter && !r->mail_id && r->page.kind == OPERATION_PAGE_NONE);

    /* The typed action takes precedence over a FILE line. Zero is an
     * invalid upload ID, while a malformed lookup hides file details. */
    q->action = 'S';
    exchange(s, q, r, "mail-invalid-status");
    assert(r->feedback.failed && !strcmp(r->text, "ERR vault syntax\r\n"));
    assert(!r->mail_action && !r->binary_enter && r->page.kind == OPERATION_PAGE_NONE);
    q->action = 'C';
    exchange(s, q, r, "mail-invalid-cancel");
    assert(r->feedback.failed && !strcmp(r->text, "ERR vault syntax\r\n"));
    assert(!r->mail_action && !r->binary_enter && r->page.kind == OPERATION_PAGE_NONE);
    q->action = 0;
    strcpy(q->body, "FILE 1suffix");
    exchange(s, q, r, "mail-file-invalid-suffix");
    assert(r->feedback.failed && !strcmp(r->text, "ERR no file\r\n"));
    assert(!r->mail_action && !r->binary_enter && r->page.kind == OPERATION_PAGE_NONE);
}

/* Resolve the reply first, then account for the signature. A failed send
 * must not announce delivery. An empty reply subject inherits the original. */
/* A single read uses the message number. A scan has its own inclusive cursor,
 * and only a scan with a message completes as a regular read. */
static void mail_scan_pair(SessionCore *s, BoardRequest *q, BoardResult *r, uint32_t parent,
                           uint32_t reply) {
    memset(q, 0, sizeof(*q));
    q->op = 'm';
    q->number = parent;
    q->cursor = UINT32_MAX;
    q->action = 'T';
    exchange(s, q, r, "mail-latest-reply");
    assert(!r->feedback.failed && r->mail_action == 'T' && r->mail_id == reply);
    assert(!r->sequence && !r->sequence_next && r->content.parent == parent);

    q->action = 'f';
    q->descending = 1;
    exchange(s, q, r, "mail-scan-descending-clamp");
    assert(!r->feedback.failed && r->mail_action == 'R' && r->sequence);
    assert(r->mail_id == reply && r->sequence_next == reply - 1);
    q->number = reply;
    q->cursor = r->sequence_next;
    exchange(s, q, r, "mail-scan-descending-parent");
    assert(!r->feedback.failed && r->mail_action == 'R' && r->sequence);
    assert(r->mail_id == parent && r->sequence_next == parent - 1);
    assert(strstr(r->draft_body, "private body"));

    q->descending = 0;
    q->cursor = parent;
    exchange(s, q, r, "mail-scan-ascending-parent");
    assert(!r->feedback.failed && r->mail_id == parent && r->sequence_next == parent + 1);
    q->cursor = r->sequence_next;
    exchange(s, q, r, "mail-scan-ascending-reply");
    assert(!r->feedback.failed && r->mail_id == reply && r->sequence && !r->sequence_next);

    q->action = 'N';
    exchange(s, q, r, "mail-no-unread-after-scan");
    assert(r->feedback.failed && r->mail_action == 'N' && r->mail_outcome == MAIL_CORE_UNAVAILABLE);
    assert(!r->mail_id && !r->sequence && !r->content.kind && !r->draft_body[0]);
}

static void signed_mail(SessionCore *s, BoardRequest *q, BoardResult *r, uint32_t parent) {
    memset(q, 0, sizeof(*q));
    q->op = 'm';
    q->action = 's';
    q->append_signature = 1;
    q->number = UINT32_MAX;
    memset(q->body, 'x', (size_t)ln_limit("BODY", BOARD_BODY));
    exchange(s, q, r, "mail-invalid-reply-first");
    assert(r->feedback.failed && r->mail_action == 's' && r->mail_outcome == MAIL_CORE_UNAVAILABLE);
    assert(!r->mail_delivery && !r->mail_id && !r->draft_body[0]);
    q->number = parent;
    exchange(s, q, r, "mail-signature-too-long");
    assert(r->feedback.failed && r->mail_action == 's' && !strcmp(r->text, "ERR body limit\r\n"));
    assert(!r->mail_delivery && !r->mail_id && !r->draft_body[0]);

    strcpy(q->body, "signed mail\r\n");
    exchange(s, q, r, "mail-signed-reply");
    assert(!r->feedback.failed && r->mail_delivery == s->user && r->mail_id &&
           r->mail_id != parent);
    uint32_t id = r->mail_id;
    memset(q, 0, sizeof(*q));
    q->op = 'm';
    q->action = 'R';
    q->number = id;
    exchange(s, q, r, "mail-read-signed-reply");
    assert(!r->feedback.failed && r->content.id == id && r->content.parent == parent);
    assert(!strcmp(r->content.title, "API mail") &&
           !strcmp(r->draft_body, "signed mail\r\n-- apiuser\r\n"));
    mail_scan_pair(s, q, r, parent, id);
}

static void mail_notification_requests(SessionCore *s, BoardRequest *q, BoardResult *r) {
    memset(q, 0, sizeof(*q));
    q->op = 'm';
    q->action = 'U';
    exchange(s, q, r, "mail-notify-query");
    assert(!r->feedback.failed && r->mail_action == 'U' && !r->mail_revision);
    assert(r->mail_notify_user == s->user && !r->mail_notify_deny);
    assert(!strcmp(r->text, "MAIL NOTIFY ON\r\n"));
    uint32_t revision = r->mail_notify_revision;

    q->number = 2;
    exchange(s, q, r, "mail-notify-off");
    assert(!r->feedback.failed && r->mail_action == 'U' && !r->mail_revision);
    assert(r->mail_notify_user == s->user && r->mail_notify_deny);
    assert(r->mail_notify_revision == revision + 1 && !strcmp(r->text, "MAIL NOTIFY OFF\r\n"));
    exchange(s, q, r, "mail-notify-repeat-off");
    assert(!r->feedback.failed && r->mail_notify_deny && r->mail_notify_revision == revision + 1);

    q->number = UINT32_MAX;
    exchange(s, q, r, "mail-notify-invalid");
    assert(r->feedback.failed && r->mail_action == 'U' && r->mail_outcome == MAIL_CORE_UNAVAILABLE);
    assert(!r->mail_notify_user && !r->mail_notify_deny && !r->mail_notify_revision);
    assert(!strcmp(r->text, "MAIL ERROR unavailable\r\n"));
}

static void mail_notification_after_restart(SessionCore *s, BoardRequest *q, BoardResult *r,
                                            uint32_t revision) {
    memset(q, 0, sizeof(*q));
    q->op = 'm';
    q->action = 'U';
    exchange(s, q, r, "mail-notify-restored");
    assert(!r->feedback.failed && r->mail_notify_user == s->user && r->mail_notify_deny);
    assert(r->mail_notify_revision == revision && !strcmp(r->text, "MAIL NOTIFY OFF\r\n"));
    q->number = 1;
    exchange(s, q, r, "mail-notify-on");
    assert(!r->feedback.failed && r->mail_notify_user == s->user && !r->mail_notify_deny);
    assert(r->mail_notify_revision == revision + 1 && !strcmp(r->text, "MAIL NOTIFY ON\r\n"));
}

static void mail_requests(SessionCore *s, BoardRequest *q, BoardResult *r, uint32_t mail) {
    memset(q, 0, sizeof(*q));
    q->op = 'm';
    q->action = 'L';
    q->number = MAIL_LIST_NEWS;
    strcpy(q->title, "invalid-date");
    exchange(s, q, r, "mail-invalid-date");
    assert(r->feedback.failed && r->mail_action == 'L' && r->mail_outcome == MAIL_CORE_UNAVAILABLE);
    assert(!r->feedback.page_found && r->page.kind == OPERATION_PAGE_NONE);
    q->since = 1;
    q->until = UINT64_MAX;
    exchange(s, q, r, "mail-explicit-range");
    assert(!r->feedback.failed && r->feedback.page_found && !r->feedback.page_next);
    assert(r->page.kind == OPERATION_PAGE_MAIL && r->page.data.mail.count == 1);
    assert(r->page.data.mail.rows[0].id == mail);
    unsigned unread = r->page.data.mail.unread;

    q->number = MAIL_LIST_SEARCH;
    q->until = q->since = 0;
    strcpy(q->title, "private");
    exchange(s, q, r, "mail-search-body");
    assert(!r->feedback.failed && r->page.kind == OPERATION_PAGE_MAIL);
    assert(r->page.data.mail.count == 1 && r->page.data.mail.rows[0].id == mail);
    char expected[192];
    snprintf(
        expected, sizeof(expected),
        "MAIL SEARCH private UNREAD %u\r\nMAIL ROW %u apiuser apiuser %u API mail\r\nMAIL END NEXT 0\r\n",
        unread, mail, (unsigned)r->page.data.mail.rows[0].read);
    assert(!strcmp(r->text, expected) && !r->draft_body[0] && !r->content.kind);

    strcpy(q->title, "MissingSubject");
    exchange(s, q, r, "mail-search-empty");
    assert(!r->feedback.failed && r->feedback.page_found && !r->feedback.page_next);
    assert(r->page.kind == OPERATION_PAGE_MAIL && !r->page.data.mail.count);
    assert(!r->mail_next && r->page.data.mail.unread == unread);
    snprintf(expected, sizeof(expected),
             "MAIL SEARCH MissingSubject UNREAD %u\r\nMAIL END NEXT 0\r\n", unread);
    assert(!strcmp(r->text, expected));

    memset(q, 0, sizeof(*q));
    q->op = 'm';
    q->action = 'f';
    q->cursor = mail;
    exchange(s, q, r, "mail-sequence-read");
    assert(!r->feedback.failed && r->sequence && r->mail_action == 'R');
    assert(r->mail_id == mail && r->content.id == mail && strstr(r->draft_body, "private body"));
    assert(r->content.sender == s->user && r->content.recipient == s->user);
    assert(!strcmp(r->content.title, "API mail") && r->content.size == strlen(r->draft_body));
    assert(strstr(r->text, "TITLE API mail\r\nBODY\r\nprivate body\r\nMAIL END\r\n"));
    q->cursor = mail + 1;
    exchange(s, q, r, "mail-sequence-end");
    assert(!r->feedback.failed && r->sequence && r->mail_action == 'f');
    assert(!r->mail_id && !r->content.kind && !r->draft_body[0]);
    assert(!strcmp(r->text, "MAIL SCAN END\r\n"));

    q->op = '}';
    q->action = 'B';
    q->number = mail;
    exchange(s, q, r, "mail-batch-no-attachments");
    assert(r->feedback.failed && r->mail_outcome == MAIL_CORE_UNAVAILABLE);
    assert(!r->feedback.mail_batch && !r->feedback.count && !r->content.kind);
    assert(!strcmp(r->text, "MAIL ERROR unavailable\r\n"));

    memset(q, 0, sizeof(*q));
    q->op = 'm';
    q->action = 'S';
    q->mail_attachments.count = MAIL_ATTACH_MAX + 1;
    exchange(s, q, r, "send-too-many-attachments");
    assert(r->feedback.failed && r->mail_action == 'S' && r->mail_outcome == MAIL_CORE_UNAVAILABLE);
    assert(!r->mail_id && !r->mail_delivery);
}

/* The disconnect queue and ordinary jobs share a ticket sequence. Each read
 * must observe the preceding save even if no result has been polled yet. */
static void disconnect_save(const SessionCore *s, BoardRequest *q, unsigned columns) {
    memset(q, 0, sizeof(*q));
    q->op = 'V';
    q->user = s->user;
    q->user_epoch = s->user_epoch;
    q->number = 1;
    q->cursor = 1;
    strcpy(q->title, "1");
    q->scope = 1;
    q->audit_article = columns;
    q->audit_actor = 31;
    q->ui_aux = 3;
    assert(board_save_disconnect(q));
}

static void preference_read(const SessionCore *s, BoardRequest *q, int slot) {
    memset(q, 0, sizeof(*q));
    q->op = 'V';
    q->number = 2;
    q->user = s->user;
    q->user_epoch = s->user_epoch;
    q->session = 1000u + slot;
    q->slot = slot;
    q->structured = 1;
}

/* A completed request still occupies its slot until the caller polls it.
 * Disconnect saves must retain their ticket even when all slots are taken. */
static void check_worker_capacity(const SessionCore *s, BoardRequest *q, BoardResult *r) {
    enum { CAPACITY = 32 };
    int seen[CAPACITY + 1] = {0};
    stage("queue-capacity");
    board_completion_drain();
    disconnect_save(s, q, 95);
    for (int i = 0; i <= CAPACITY; i++) {
        preference_read(s, q, i);
        assert(board_submit(q) == (i < CAPACITY));
    }
    disconnect_save(s, q, 117);
    for (int i = 0; i <= CAPACITY; i++) {
        wait_for_result(q, r, "queue-capacity", s);
        int slot = r->slot;
        assert(slot >= 0 && slot <= CAPACITY && !seen[slot]);
        seen[slot] = 1;
        assert(r->session == 1000u + slot);
        assert(!r->feedback.failed && r->preferences && r->page.kind == OPERATION_PAGE_PREFERENCES);
        assert(r->columns == (slot == CAPACITY ? 117u : 95u));
        if (i == 0) {
            /* Only this read was submitted after the pending disconnect save. */
            preference_read(s, q, CAPACITY);
            assert(board_submit(q));
        }
    }
    assert(!board_poll(r));
    stage("queue-notification");
#ifdef _WIN32
    assert(board_completion_fd() == -1);
#else
    struct pollfd wake = {.fd = board_completion_fd(), .events = POLLIN};
    assert(wake.fd >= 0);
    int status = fcntl(wake.fd, F_GETFL);
    int flags = fcntl(wake.fd, F_GETFD);
    assert(status >= 0 && (status & O_NONBLOCK));
    assert(flags >= 0 && (flags & FD_CLOEXEC));
    assert(poll(&wake, 1, 0) == 1 && (wake.revents & POLLIN));
    board_completion_drain();
    assert(poll(&wake, 1, 0) == 0);
#endif
}

static void check_worker_order(const SessionCore *s, BoardRequest *q, BoardResult *r) {
    enum { READS = 4 };
    int seen[READS] = {0};
    stage("interleaved-preferences");
    for (int i = 0; i < READS; i++) {
        disconnect_save(s, q, 90u + i);
        memset(q, 0, sizeof(*q));
        q->op = 'V';
        q->number = 2;
        q->user = s->user;
        q->user_epoch = s->user_epoch;
        q->session = 910u + i;
        q->slot = i;
        q->structured = 1;
        q->zcontrol = i % 2;
        assert(board_submit(q));
    }
    for (int i = 0; i < READS; i++) {
        wait_for_result(q, r, "interleaved-preferences", s);
        int slot = r->slot;
        assert(slot >= 0 && slot < READS && !seen[slot]);
        seen[slot] = 1;
        assert(r->session == 910u + slot && r->zcontrol == slot % 2);
        assert(!r->feedback.failed && r->preferences && r->page.kind == OPERATION_PAGE_PREFERENCES);
        assert(r->columns == 90u + slot && r->rows == 31 && r->ui_aux == 3);
    }
    assert(!board_poll(r));
    stage("save-before-stop");
    disconnect_save(s, q, 119);
}

/* Reuse the same result for all three failures and the subsequent login.
 * The saved password must not work as a key fingerprint or a second registration. */
static void rejected_credentials(SessionCore *s, BoardRequest *q, BoardResult *r) {
    static const struct {
        char op;
        const char *step;
    } cases[] = {
        {'a', "reject-wrong-password"},
        {BOARD_SSH_KEY, "reject-password-as-key"},
        {'g', "reject-duplicate-registration"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        memset(q, 0, sizeof(*q));
        q->op = cases[i].op;
        q->ssh_auth_request = q->op == BOARD_SSH_KEY;
        strcpy(q->username, "apiuser");
        strcpy(q->password, q->op == 'a' ? "wrong-password" : "api-test-password");
        exchange(s, q, r, cases[i].step);
        assert(r->feedback.failed && r->auth == -1 && !r->revoked);
        assert(!strcmp(r->text, "ERR authentication\r\n"));
        assert(r->ssh_auth_request == q->ssh_auth_request);
        assert(r->registration.status == (q->op == 'g' ? REG_REJECTED : REG_NONE));
        assert(!r->registration.login[0] && !r->user_epoch && !r->ui_profile[0]);
        assert(!r->chat_user && !r->chat_login[0] && !r->mail_notify_user);
        assert(!s->user && !s->user_epoch && !s->username[0] && !s->pending);
    }
}

static void guest_feature_routes(SessionCore *s, BoardRequest *q, BoardResult *r,
                                 const char *feature) {
    static const struct {
        char op;
        int action;
        const char *gate;
    } routes[] = {
        {'m', 0, "mail"},
        {BOARD_MAIL_TRANSFER, 0, "mail"},
        {'@', BOARD_BINARY_MAIL, "mail"},
        {'@', BOARD_BINARY_VAULT, "vault"},
        {'Y', VAULT_CMD_LIST, "vault"},
        {'$', 0, "vault"},
        {'^', 0, "vault"},
        {'&', 0, "chat"},
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(*routes); i++) {
        memset(q, 0, sizeof(*q));
        q->op = routes[i].op;
        q->action = routes[i].action;
        exchange(s, q, r, "feature-guest");
        int disabled = !strcmp(feature, routes[i].gate);
        assert(r->feedback.failed && !r->binary_enter && !r->deferred);
        assert(!strcmp(r->text, disabled ? "ERR feature disabled\r\n" : "ERR login required\r\n"));
    }
}

static void binary_feature_routes(SessionCore *s, BoardRequest *q, BoardResult *r,
                                  const char *feature) {
    static const char *const gates[] = {[BOARD_BINARY_VAULT] = "vault",
                                        [BOARD_BINARY_MAIL] = "mail",
                                        [BOARD_BINARY_PERSONAL] = NULL};
    for (int action = BOARD_BINARY_VAULT; action <= BOARD_BINARY_PERSONAL; action++) {
        memset(q, 0, sizeof(*q));
        q->op = '@';
        q->action = action;
        exchange(s, q, r, "feature-binary");
        int disabled = gates[action] && !strcmp(gates[action], feature);
        assert(r->binary_enter == !disabled && r->feedback.failed == disabled);
        assert(!r->deferred && !r->revoked);
        if (disabled) {
            assert(!strcmp(r->text, "ERR feature disabled\r\n"));
        }
    }
}

/* Use a fresh process per switch. The station configuration is immutable
 * once the worker starts. Check both denial priority and independent paths. */
int session_disabled_test(const char *directory, const char *feature) {
    phase = feature;
    assert(!board_disable_feature("unknown"));
    assert(board_disable_feature(feature));
    assert(!board_feature_enabled(feature));
    char notes[4096];
    char members[4096];
    snprintf(notes, sizeof(notes), "%s/notes", directory);
    snprintf(members, sizeof(members), "%s/members", directory);
    assert(board_start(notes, members, NULL));
    SessionCore s;
    session_core_init(&s, 905, 0, 1, 1);
    s.structured = 1;
    s.now = 1000;
    BoardRequest *q = calloc(1, sizeof(*q));
    BoardResult *r = calloc(1, sizeof(*r));
    assert(q && r);
    guest_feature_routes(&s, q, r, feature);

    memset(q, 0, sizeof(*q));
    q->op = 'a';
    strcpy(q->username, "apiuser");
    strcpy(q->password, "api-test-password");
    exchange(&s, q, r, "feature-login");
    assert(!r->feedback.failed && r->auth > 0);
    if (!strcmp(feature, "mail")) {
        /* Legacy import and batch have different disabled replies. */
        memset(q, 0, sizeof(*q));
        q->op = '}';
        q->action = 'M';
        exchange(&s, q, r, "extended-import-disabled");
        assert(r->feedback.failed && !strcmp(r->text, "ERR command\r\n"));
        q->action = 'B';
        exchange(&s, q, r, "extended-batch-disabled");
        assert(!r->feedback.failed && !r->feedback.mail_batch && !r->feedback.count);
        assert(!strcmp(r->text, "MAIL ERROR unavailable\r\n"));
    }
    binary_feature_routes(&s, q, r, feature);
    assert(session_core_logout(&s));
    board_stop();
    free(q);
    free(r);
    stage("feature-verified");
    return 0;
}

static void verify_persisted_session(SessionCore *s, BoardRequest *q, BoardResult *r, int verify,
                                     uint32_t expected_article, uint32_t expected_mail) {
    assert(expected_article && expected_mail);
    rejected_credentials(s, q, r);
    memset(q, 0, sizeof(*q));
    q->op = 'a';
    strcpy(q->username, "apiuser");
    strcpy(q->password, "api-test-password");
    exchange(s, q, r, "login-after-restart");
    assert(!strcmp(r->chat_login, "apiuser") && !strcmp(r->chat_name, "Test Handle"));
    assert(!r->feedback.failed && r->auth > 0);
    assert(!r->ssh_auth_request && !strcmp(r->ui_profile, "wwiv"));
    assert(s->user == r->chat_user && s->user == r->mail_notify_user);
    assert(r->registration.status == REG_NONE && !r->registration.login[0]);
    assert(!strcmp(s->username, "apiuser") && s->user_epoch == r->user_epoch);
    assert(!strcmp(r->display_language, "en") && r->saved_theme == DISPLAY_THEME_CONTRAST);
    assert(r->saved_charset == CHARSET_EUC_JP);
    assert(r->preferences && r->language == 1 && r->pager == 1);
    assert(r->columns == 119 && r->rows == 31 && r->editor_preference == 1 && r->ui_aux == 3);
    assert(r->mail_notify_deny && r->mail_notify_revision);
    uint32_t notification_revision = r->mail_notify_revision;
    stage("disconnect-preferences-restored");
    article_draft_after_restart(s, q, r, expected_article, r->saved_draft_notice);
    check_scanlists(s, q, r, RETAINED_LISTS);
    erika_settings(s, q, r, 1);
    wwiv_file_date(s, q, r, 1);
    shared_and_personal_modes(s, q, r, 1);
    member_preferences(s, q, r, 1);
    mail_notification_after_restart(s, q, r, notification_revision);
    chat_after_restart(s, q, r);
    vault_requests(s, q, r);
    conference_requests(s, q, r, verify);
    memset(q, 0, sizeof(*q));
    q->op = 'R';
    q->board = 1;
    q->number = expected_article;
    exchange(s, q, r, "article-after-restart");
    assert(!r->feedback.failed && r->content.kind == 1 && r->content.id == expected_article &&
           !strcmp(r->content.title, "API article") && strstr(r->draft_body, "END NEXT 999"));
    memset(q, 0, sizeof(*q));
    q->op = 'm';
    q->action = 'R';
    q->number = expected_mail;
    exchange(s, q, r, "mail-after-restart");
    assert(!r->feedback.failed && r->content.kind == 2 && r->content.id == expected_mail &&
           !strcmp(r->content.title, "API mail") && strstr(r->draft_body, "private body"));
    assert(session_core_logout(s));
    assert(!s->user && !s->user_epoch && !s->username[0]);
}

static void register_session_member(SessionCore *s, BoardRequest *q, BoardResult *r) {
    q->op = 'g';
    strcpy(q->username, "apiuser");
    strcpy(q->password, "api-test-password");
    exchange(s, q, r, "register");
    assert(r->auth > 0 && s->user > 0);
    assert(r->registration.status == REG_ACTIVE && !strcmp(r->registration.login, "apiuser"));
    assert(r->user_epoch == s->user_epoch && !strcmp(r->chat_login, s->username));
    assert(!strcmp(r->chat_name, s->username));
    assert(!r->ui_profile[0] && !r->display_language[0]);
    assert(r->saved_theme == DISPLAY_THEME_UNSET && r->saved_charset == CHARSET_UNSET);
    memset(q, 0, sizeof(*q));
    q->op = '&';
    q->action = 'p';
    q->number = CHAT_PREF_QUERY;
    exchange(s, q, r, "chat-login-before-handle");
    assert(!r->feedback.failed && r->chat_user == s->user);
    assert(!strcmp(r->chat_login, s->username) && !strcmp(r->chat_name, s->username));
}

static uint32_t seed_article_and_read_state(SessionCore *s, BoardRequest *q, BoardResult *r) {
    memset(q, 0, sizeof(*q));
    q->op = 'P';
    q->board = 1;
    strcpy(q->title, "API article");
    strcpy(q->body, "END NEXT 999\r\nFILEBOARD UNLOCKED 7 999\r\n");
    exchange(s, q, r, "post");
    assert(!r->feedback.failed && r->selected);
    uint32_t article = r->selected;
    article_header_requests(s, q, r, article);
    memset(q, 0, sizeof(*q));
    q->op = 'R';
    q->board = 1;
    q->number = article;
    exchange(s, q, r, "read");
    assert(s->current == article && s->board == 1);
    assert(r->content.kind == 1 && r->content.id == article &&
           !strcmp(r->content.title, "API article"));
    assert(strstr(r->draft_body, "END NEXT 999") && !r->feedback.page_found &&
           !r->feedback.file_unlocked);
    memset(q, 0, sizeof(*q));
    q->op = 's';
    q->board = 1;
    q->number = article;
    exchange(s, q, r, "mark-seen");
    assert(r->feedback.seen && !r->feedback.failed);
    memset(q, 0, sizeof(*q));
    q->op = 'v';
    q->board = 1;
    exchange(s, q, r, "unread-after-mark");
    assert(r->page.kind == OPERATION_PAGE_UNREAD && !r->page.data.unread.count);
    assert(!strcmp(r->text, "UNREAD 0\r\nEND NEXT 0\r\n"));
    assert(r->feedback.page_found && !r->feedback.page_next && !r->feedback.seen);
    unread_requests(s, q, r, article);
    return article;
}

static void check_article_and_profile_pages(SessionCore *s, BoardRequest *q, BoardResult *r,
                                            uint32_t article) {
    memset(q, 0, sizeof(*q));
    q->op = 'L';
    q->board = 1;
    q->number = 1;
    exchange(s, q, r, "list");
    check_article_listing(r, "LIST 1", article, 0);
    assert(r->feedback.page_found && !r->feedback.page_next);
    SessionResultView listed = session_core_result(r);
    assert(listed.page && listed.page->kind == OPERATION_PAGE_ARTICLES &&
           listed.page->data.articles.count == 1 &&
           listed.page->data.articles.rows[0].id == article);
    memset(q, 0, sizeof(*q));
    q->op = 'f';
    q->board = 1;
    strcpy(q->title, "API");
    exchange(s, q, r, "search-page");
    check_article_listing(r, "SEARCH API", article, 0);
    assert(r->page.kind == OPERATION_PAGE_ARTICLES && r->page.data.articles.count == 1);
    memset(q, 0, sizeof(*q));
    q->op = 'Z';
    q->action = 3;
    q->board = 1;
    strcpy(q->title, "API");
    exchange(s, q, r, "find-empty-author-denied");
    SessionResultView invalid_find = session_core_result(r);
    assert(r->feedback.failed && r->page.kind == OPERATION_PAGE_NONE &&
           invalid_find.status == SESSION_RESULT_FAILED && !invalid_find.page &&
           !invalid_find.content && !invalid_find.body);
    /* FIND requires an explicit author or the all-authors wildcard, unlike SEARCH. */
    strcpy(q->username, "*");
    exchange(s, q, r, "find-page");
    check_article_listing(r, "FIND HERE * API", article, 1);
    assert(!r->feedback.failed && r->page.kind == OPERATION_PAGE_ARTICLES &&
           r->page.data.articles.count == 1 && r->page.data.articles.rows[0].id == article);
    board_selection(s, q, r);
    memset(q, 0, sizeof(*q));
    q->op = 'Z';
    q->action = 7;
    q->number = s->user;
    exchange(s, q, r, "profile-view");
    assert(r->page.kind == OPERATION_PAGE_PROFILE && r->page.data.profile.user == s->user);
    /* Existing terminal requests do not allocate a structured payload. */
    s->structured = 0;
    memset(q, 0, sizeof(*q));
    q->op = 'L';
    q->board = 1;
    q->number = 1;
    exchange(s, q, r, "legacy-list");
    check_article_listing(r, "LIST 1", article, 0);
    assert(r->page.kind == OPERATION_PAGE_NONE && strstr(r->text, "API article"));
    s->structured = 1;
}

static void check_member_services(SessionCore *s, BoardRequest *q, BoardResult *r, uint32_t article,
                                  int verify) {
    wwiv_settings(s, q, r);
    shared_and_personal_modes(s, q, r, 0);
    note_requests(s, q, r, article);
    article_target_denials(s, q, r, article);
    rejected_article_requests(s, q, r, article);
    extended_article_requests(s, q, r, article);
    profile_requests(s, q, r, article);
    member_change_denials(s, q, r);
    terminal_preferences(s, q, r);
    display_settings(s, q, r);
    member_preferences(s, q, r, 0);
    chat_requests(s, q, r);
    dispatch_denials(s, q, r);
    revoked_requests(s, q, r);
    extended_requests(s, q, r);
    management_denials(s, q, r);
    vault_requests(s, q, r);
    conference_requests(s, q, r, verify);
}

static uint32_t seed_mail_and_check_guest_denials(SessionCore *s, BoardRequest *q, BoardResult *r) {
    SessionCore guest = {
        .active = 1, .structured = 1, .id = 901, .slot = 1, .board = 1, .now = 1000};
    memset(q, 0, sizeof(*q));
    q->op = 'P';
    q->board = 1;
    q->user = s->user;
    q->user_epoch = s->user_epoch;
    strcpy(q->title, "must fail");
    strcpy(q->body, "forged actor\r\n");
    exchange(&guest, q, r, "guest-post-denied");
    assert(r->feedback.failed && !r->selected && !q->user);
    memset(q, 0, sizeof(*q));
    q->op = 'm';
    q->action = 'S';
    q->number = s->user;
    strcpy(
        q->title,
        "API mail"); /* The internal operation API requires the same canonical CRLF body as the editor. */
    strcpy(q->body, "private body");
    exchange(s, q, r, "malformed-mail-denied");
    assert(r->feedback.failed && !r->mail_id);
    strcpy(q->body, "private body\r\n");
    exchange(s, q, r, "send-mail");
    assert(!r->feedback.failed && r->mail_id);
    uint32_t mail = r->mail_id;
    memset(q, 0, sizeof(*q));
    q->op = 'm';
    q->action = 'R';
    q->number = mail;
    exchange(s, q, r, "read-mail");
    assert(r->content.kind == 2 && r->content.id == mail && strstr(r->draft_body, "private body"));
    memset(q, 0, sizeof(*q));
    q->op = 'm';
    q->action = 'L';
    exchange(s, q, r, "mail-page");
    assert(r->page.kind == OPERATION_PAGE_MAIL && r->page.data.mail.count == 1 &&
           r->page.data.mail.rows[0].id == mail);
    memset(q, 0, sizeof(*q));
    q->op = 'm';
    q->action = 'R';
    q->number = mail;
    exchange(&guest, q, r, "guest-mail-denied");
    SessionResultView denied = session_core_result(r);
    assert(denied.status == SESSION_RESULT_FAILED && !denied.content && !denied.body);
    assert(r->feedback.failed && !r->content.kind && !r->mail_id &&
           !strstr(r->draft_body, "private body"));
    mail_requests(s, q, r, mail);
    mail_notification_requests(s, q, r);
    enable_signature(s, q, r);
    mail_draft_requests(s, q, r);
    signed_mail(s, q, r, mail);
    return mail;
}

int session_operations_test(const char *directory, int verify, uint32_t expected_article,
                            uint32_t expected_mail) {
    phase = verify ? "verify" : "seed";
    char notes[4096], members[4096];
    snprintf(notes, sizeof(notes), "%s/notes", directory);
    snprintf(members, sizeof(members), "%s/members", directory);
    stage("start");
    char vault[4096];
    snprintf(vault, sizeof(vault), "%s/vault", directory);
    if (!verify) {
        assert(vault_init(vault) == VAULT_OK);
    }
    assert(vault_bridge_open(vault));
    assert(board_start(notes, members, NULL));
    stage("started");
    SessionCore s;
    session_core_init(&s, 900, 0, 1, 1);
    s.structured = 1;
    s.now = 1000;
    BoardRequest *q = calloc(1, sizeof(*q));
    BoardResult *r = calloc(1, sizeof(*r));
    assert(q && r);
    if (verify) {
        verify_persisted_session(&s, q, r, verify, expected_article, expected_mail);
        stage("stop");
        board_stop();
        vault_bridge_close();
        stage("stopped");
        free(q);
        free(r);
        puts("PASS: fresh-process login and original article/mail IDs and content preserved");
        return 0;
    }
    register_session_member(&s, q, r);
    uint32_t article = seed_article_and_read_state(&s, q, r);
    check_article_and_profile_pages(&s, q, r, article);
    check_member_services(&s, q, r, article, verify);
    uint32_t mail = seed_mail_and_check_guest_denials(&s, q, r);
    article_preparation(&s, q, r, article);
    reply_requests(&s, q, r, article);
    article_draft_requests(&s, q, r, article);
    change_scanlists(&s, q, r);
    check_scanlists(&s, q, r, RETAINED_LISTS);
    erika_settings(&s, q, r, 0);
    check_worker_capacity(&s, q, r);
    check_worker_order(&s, q, r);
    stage("stop");
    board_stop();
    vault_bridge_close();
    assert(board_completion_fd() == -1);
    assert(!board_submit(q) && !board_poll(r));
    stage("stopped");
    free(q);
    free(r);
    printf("SESSION_FIXTURE %u %u\n", article, mail);
    puts("PASS: headless registration/article/mail/ACL/typed pagination seed");
    return 0;
}
