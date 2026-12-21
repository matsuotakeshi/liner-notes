#define _POSIX_C_SOURCE 200809L
#include "board_dispatch.h"
#include "board.h"
#include "board_worker.h"
#include "board_request.h"
#include "board_article.h"
#include "board_authentication.h"
#include "board_chat.h"
#include "board_mail.h"
#include "board_management.h"
#include "board_member.h"
#include "board_traversal.h"
#include "board_vault.h"
#include "board_policy.h"
#include "activity.h"
#include "vs_core.h"
#include "wani_core.h"
#include "net_cock_core.h"
#include "wwiv_core.h"
#include "erika_k_core.h"
#include "catalog.h"
#include "storage_health.h"
#include "link_adapter.h"
#include "members.h"
#include "moderation.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Startup options are immutable while requests are being served. */
static unsigned disabled_features;

static unsigned feature_bit(const char *name) {
    if (!strcmp(name, "chat")) {
        return 1u;
    }
    if (!strcmp(name, "mail")) {
        return 2u;
    }
    if (!strcmp(name, "vault")) {
        return 4u;
    }
    return 0;
}

int board_disable_feature(const char *name) {
    unsigned bit = feature_bit(name);
    if (!bit) {
        return 0;
    }
    disabled_features |= bit;
    return 1;
}

int board_feature_enabled(const char *name) {
    unsigned bit = feature_bit(name);
    return bit && !(disabled_features & bit);
}

/* Binary mail uses the mail switch. Personal transfers do not require the vault. */
static int request_feature_enabled(const BoardRequest *q) {
    if (q->op == 'm' || q->op == BOARD_MAIL_TRANSFER ||
        (q->op == '@' && q->action == BOARD_BINARY_MAIL)) {
        return board_feature_enabled("mail");
    }
    if (q->op == '&') {
        return board_feature_enabled("chat");
    }
    if (q->op == '@' && q->action == BOARD_BINARY_PERSONAL) {
        return 1;
    }
    return !strchr("@Y$^", q->op) || board_feature_enabled("vault");
}

static int request_available(const BoardRequest *q, BoardResult *r) {
    switch (storage_health()) {
    case STORAGE_READY:
        break;
    case STORAGE_EXTRAS_FAILURE:
        board_fail(r, "ERR extras storage\r\n");
        return 0;
    case STORAGE_MEMBER_FAILURE:
        board_fail(r, "ERR member storage unavailable\r\n");
        return 0;
    case STORAGE_BOARD_FAILURE:
    default:
        board_fail(r, "ERR board policy storage\r\n");
        return 0;
    }
    if (!request_feature_enabled(q)) {
        board_fail(r, "ERR feature disabled\r\n");
        return 0;
    }
    return 1;
}

/* Extended operations share a login check, but not a uniform role or
 * feature gate. In particular, a board manager may change guest posting. */
static void dispatch_extended(const BoardRequest *q, BoardResult *r) {
    if (!q->user) {
        board_fail(r, "ERR login required\r\n");
        return;
    }
    switch (q->action) {
    case 'J':
        r->service_action = 'J';
        r->service_number = q->number;
        r->service_next = (unsigned)members_level(q->user);
        break;
    case 'v':
    case 'N':
    case 'n':
        board_member_settings(q, r);
        break;
    case 'M':
    case 'B':
        board_mail_resources(q, r);
        break;
    case 'p':
    case 'o':
    case 'D':
    case 'G':
    case 'g':
        board_management_change(q, r);
        break;
    default:
        /* The legacy administrator gate also precedes unknown-action errors. */
        if (!moderation_admin(q->user)) {
            board_fail(r, "ERR admin required\r\n");
        } else if (q->action == 'A' || q->action == 'a') {
            board_member_application(q, r);
        } else {
            board_fail(r, "ERR command\r\n");
        }
        break;
    }
}

/* These services have their own checks. A rejected request is still handled
 * and must never fall through to the board operations below. */
static int dispatch_service(const BoardRequest *q, BoardResult *r) {
    switch (q->op) {
    case '}':
        dispatch_extended(q, r);
        break;
    case '(':
        board_management_execute(q, r);
        break;
    case BOARD_LINK:
        board_link_execute(q, r);
        break;
    case BOARD_VS:
        board_vs_execute(q, r);
        break;
    case BOARD_CONFERENCE:
        board_dispatch_conference(q, r);
        break;
    case BOARD_NET_COCK:
        board_net_cock_execute(q, r);
        break;
    case BOARD_WANI:
        board_wani_execute(q, r);
        break;
    case BOARD_WWIV:
        board_wwiv_execute(q, r);
        break;
    case BOARD_ERIKA:
        board_erika_execute(q, r);
        break;
    case BOARD_NOTE_VIEW:
        board_note_execute(q, r);
        break;
    case '?':
        if (q->action != 'M') {
            return 0;
        }
        board_mail_sysop(q, r);
        break;
    case '!':
        activity_execute(q, r);
        break;
    default:
        return board_member_service(q, r);
    }
    return 1;
}

static void execute_mail_request(const BoardRequest *q, BoardResult *r) {
    if (!members_name(q->user)) {
        board_fail(r, "ERR login required\r\n");
        return;
    }
    board_mail_execute(q, r);
}

static void dispatch_operation(const BoardRequest *q, BoardResult *r) {
    switch (q->op) {
    case BOARD_MAIL_TRANSFER:
    case 'm':
        execute_mail_request(q, r);
        return;
    case '&':
        board_chat_execute(q, r);
        return;
    case '@':
    case 'Y':
    case '$':
    case '^':
        board_vault_execute(q, r);
        return;
    case 'Z':
        if (!board_article_extra(q, r)) {
            board_member_extra(q, r);
        }
        return;
    default:
        if (!board_member_execute(q, r)) {
            board_article_execute(q, r);
        }
    }
}

void board_dispatch_request(const BoardRequest *q, BoardResult *r) {
    memset(r, 0, sizeof(*r));
    r->structured = q->structured;
    r->session = q->session;
    r->slot = q->slot;
    r->zcontrol = q->zcontrol;
    r->saved_charset = CHARSET_UNSET;
    r->feedback.charset_reply = q->op == BOARD_SAVE_CHARSET;
    r->feedback.display_theme_reply =
        q->op == BOARD_PREFERENCES && q->number == BOARD_PREF_SAVE_THEME;
    policy_context(q->board_grants);
    /* Reply routing is required even when storage or session validation fails. */
    if (!request_available(q, r)) {
        return;
    }
    if (board_authentication_execute(q, r)) {
        return;
    }
    if (q->user && (moderation_suspended(q->user) || q->user_epoch != moderation_epoch(q->user))) {
        board_fail_revoked(r);
        return;
    }
    if (dispatch_service(q, r)) {
        return;
    }
    if (strchr("hri", q->op) && !catalog_manage(q->board, q->user)) {
        board_fail(r, "ERR admin required\r\n");
        return;
    }
    if (moderation_broken()) {
        board_fail(r, "ERR moderation storage unavailable\r\n");
        return;
    }
    dispatch_operation(q, r);
}

void board_process_disconnect(const BoardRequest *q) {
    BoardResult *result = calloc(1, sizeof(*result));
    if (result) {
        board_dispatch_request(q, result);
        if (!result->feedback.preferences_saved && !result->revoked) {
            fprintf(stderr, "disconnect preferences: %s", result->text);
        }
        free(result);
    } else {
        fprintf(stderr, "disconnect preferences: allocation failed\n");
    }
}
