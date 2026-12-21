#define _POSIX_C_SOURCE 200809L
#include "board_authentication.h"
#include "board_request.h"
#include "authentication_core.h"
#include "authentication_form.h"
#include "member_core.h"
#include "members.h"
#include <openssl/crypto.h>
#include <stdio.h>
#include <string.h>

/* Preserve an allocated ID on partial failure. Only session setup may
 * promote the receipt from reserved to active. */
static void initial_registration_receipt(RegistrationReceipt *receipt,
                                         AuthenticationOutcome outcome, const char *account_name) {
    receipt->automatic = members_auto_ids();
    strcpy(receipt->login, account_name);
    if (*receipt->login) {
        receipt->status = outcome == AUTH_APPLICATION_PENDING ? REG_PENDING : REG_RESERVED;
    } else if (outcome == AUTH_REGISTRATION_CLOSED) {
        receipt->status = REG_CLOSED;
    } else if (outcome == AUTH_APPLICATION_INVALID) {
        receipt->status = REG_INVALID;
    } else if (outcome == AUTH_REJECTED) {
        receipt->status = REG_REJECTED;
    } else {
        receipt->status = REG_STORAGE;
    }
}

/* UI lookup is required. The other preferences have independent defaults. */
static int load_login_preferences(const MemberActor *actor, BoardResult *r) {
    MemberOutcome preference = member_core_ui_get(actor, r->ui_profile);
    if (preference != MEMBER_CORE_OK) {
        board_member_result(preference, r);
        return 0;
    }
    if (member_core_language_get(actor, r->display_language) != MEMBER_CORE_OK) {
        r->display_language[0] = 0;
    }
    if (member_core_theme_get(actor, &r->saved_theme) != MEMBER_CORE_OK) {
        r->saved_theme = DISPLAY_THEME_UNSET;
    }
    if (member_core_charset_get(actor, &r->saved_charset) != MEMBER_CORE_OK) {
        r->saved_charset = CHARSET_UNSET;
    }
    return 1;
}

static void authenticated_session_result(const AuthenticationSession *a, AuthenticationMode mode,
                                         BoardResult *r) {
    MemberActor actor = {a->user, a->epoch};
    if (!load_login_preferences(&actor, r)) {
        return;
    }
    if (mode == AUTH_REGISTER) {
        r->registration.status = REG_ACTIVE;
    }
    r->auth = (int)a->user;
    r->user_epoch = a->epoch;
    r->mail_notice = a->mail_unread;
    r->mail_draft_notice = a->mail_draft;
    board_publish_mail_notify(
        r, (MemberMailNotify){.user = a->user, .revision = a->mail_revision, .deny = a->mail_deny});
    r->chat_admin = a->admin;
    r->chat_user = a->user;
    r->chat_preferences = a->chat;
    strcpy(r->chat_login, a->login);
    strcpy(r->chat_name, a->handle);
    r->menu_mode = a->menu_mode;
    r->preferences = a->preferences;
    r->language = a->language;
    r->pager = a->pager;
    r->saved_draft_notice = a->saved_draft;
    r->unread_articles_notice = a->unread_articles;
    r->unread_boards_notice = a->unread_boards;
    r->birthday = a->birthday;
    snprintf(r->text, sizeof(r->text), "LOGGED IN %s\r\n", a->login);
}

/* Keep the legacy distinction between an authentication failure (-1)
 * and a storage failure that leaves the session identity untouched (0). */
static void authentication_failure(AuthenticationOutcome outcome, const char *account_name,
                                   BoardResult *r) {
    switch (outcome) {
    case AUTH_APPLICATION_STORAGE:
        r->feedback.failed = 1;
        snprintf(r->text, sizeof(r->text), "ERR application storage; account %s reserved\r\n",
                 account_name);
        break;
    case AUTH_REGISTRATION_CLOSED:
        board_fail(r, "ERR registration closed\r\n");
        break;
    case AUTH_APPLICATION_INVALID:
        board_fail(r, "ERR application values\r\n");
        break;
    case AUTH_MODERATION_STORAGE:
        board_fail(r, "ERR moderation storage unavailable\r\n");
        break;
    case AUTH_BOARD_STORAGE:
        r->auth = 0;
        board_fail(r, "ERR board policy storage\r\n");
        break;
    case AUTH_EXTRAS_STORAGE:
        r->auth = 0;
        board_fail(r, "ERR extras storage\r\n");
        break;
    case AUTH_MEMBER_STORAGE:
        r->auth = 0;
        board_fail(r, "ERR member storage unavailable\r\n");
        break;
    default:
        board_fail(r, "ERR authentication\r\n");
        break;
    }
}

/* The form borrows the decoder's storage only for the synchronous Core call.
 * Even a malformed form goes through Core for the normal policy/error ordering. */
static AuthenticationOutcome register_account(const BoardRequest *q, AuthenticationResult *result) {
    AuthenticationDecodedForm decoded;
    authentication_form_decode(q->body, &decoded);
    const AuthenticationRequest request = {.mode = AUTH_REGISTER,
                                           .login = q->username,
                                           .password = q->password,
                                           .form = &decoded.form};
    AuthenticationOutcome outcome = authentication_core(&request, result);
    OPENSSL_cleanse(&decoded, sizeof(decoded));
    return outcome;
}

int board_authentication_execute(const BoardRequest *q, BoardResult *r) {
    AuthenticationResult result;
    AuthenticationOutcome outcome;
    AuthenticationMode mode;
    switch (q->op) {
    case 'a':
    case BOARD_SSH_KEY: {
        mode = q->op == BOARD_SSH_KEY ? AUTH_SSH_KEY : AUTH_LOGIN;
        const AuthenticationRequest request = {
            .mode = mode, .login = q->username, .password = q->password};
        outcome = authentication_core(&request, &result);
        break;
    }
    case 'g':
        mode = AUTH_REGISTER;
        outcome = register_account(q, &result);
        initial_registration_receipt(&r->registration, outcome, result.account_name);
        break;
    default:
        return 0;
    }
    r->auth = -1;
    switch (outcome) {
    case AUTHENTICATED:
        authenticated_session_result(&result.session, mode, r);
        break;
    case AUTH_APPLICATION_PENDING:
        if (result.automatic_id) {
            snprintf(r->text, sizeof(r->text), "APPLICATION SAVED %s\r\n", result.account_name);
        } else {
            strcpy(r->text, "APPLICATION SAVED\r\n");
        }
        break;
    default:
        authentication_failure(outcome, result.account_name, r);
        break;
    }
    return 1;
}
