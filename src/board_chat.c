#define _POSIX_C_SOURCE 200809L
#include "board_chat.h"
#include "board_request.h"
#include "identity_legacy.h"
#include "member_core.h"
#include "members.h"
#include "profile_store.h"
#include <stdio.h>
#include <string.h>

static void kick_chat_member(const MemberActor *actor, const char *login, BoardResult *r) {
    MemberChatKick removal;
    MemberOutcome result = member_core_chat_kick(actor, login, &removal);
    if (result != MEMBER_CORE_OK) {
        r->chat_action = '!';
        if (result == MEMBER_CORE_NOT_FOUND) {
            board_fail(r, "ERR member not found\r\n");
        } else {
            board_member_failed(result, r);
        }
        return;
    }
    r->chat_action = 'K';
    r->chat_kick_user = removal.user;
    strcpy(r->chat_login, removal.name);
    strcpy(r->text, removal.name);
}

/* Only P carries slash commands. Ordinary messages query the current
 * preferences even when the message body looks like a command. */
static int decode_preference(const BoardRequest *q, ChatPreferenceAction *action,
                             const char **login) {
    *action = CHAT_PREF_QUERY;
    *login = NULL;
    if (q->action == 'p') {
        if (q->number > CHAT_PREF_UNMUTE) {
            return 0;
        }
        *action = (ChatPreferenceAction)q->number;
        if (*action == CHAT_PREF_MUTE || *action == CHAT_PREF_UNMUTE) {
            *login = q->body;
        }
        return 1;
    }
    if (q->action != 'P' || !strcmp(q->body, "/MUTES")) {
        return 1;
    }
    static const char mute[] = "/MUTE ";
    static const char unmute[] = "/UNMUTE ";
    if (!strcmp(q->body, "/TALK ON")) {
        *action = CHAT_PREF_RECEIVE_ON;
    } else if (!strcmp(q->body, "/TALK OFF")) {
        *action = CHAT_PREF_RECEIVE_OFF;
    } else if (!strncmp(q->body, mute, sizeof(mute) - 1)) {
        *action = CHAT_PREF_MUTE;
        *login = q->body + sizeof(mute) - 1;
    } else if (!strncmp(q->body, unmute, sizeof(unmute) - 1)) {
        *action = CHAT_PREF_UNMUTE;
        *login = q->body + sizeof(unmute) - 1;
    } else {
        return 0;
    }
    return 1;
}

/* Preserve the target generation for the later delivery check. */
static void fill_chat_result(const BoardRequest *q, BoardResult *r) {
    r->chat_user = q->user;
    r->chat_action = q->action;
    r->chat_target = q->chat_target;
    r->chat_generation = q->chat_generation;
    snprintf(r->chat_login, sizeof(r->chat_login), "%s", members_name(q->user));
    const char *name = profile_value(q->user, 0);
    snprintf(r->chat_name, sizeof(r->chat_name), "%s", *name ? name : r->chat_login);
    snprintf(r->text, sizeof(r->text), "%s", q->body);
}

void board_chat_execute(const BoardRequest *q, BoardResult *r) {
    Principal principal = {0};
    IdentityProvider identity = identity_legacy_provider();
    if (!identity.resolve(identity.context, q->user, q->user_epoch, &principal)) {
        board_fail(r, "ERR login required\r\n");
        return;
    }
    MemberActor actor = {q->user, q->user_epoch};
    if (q->action == 'K') {
        kick_chat_member(&actor, q->body, r);
        return;
    }

    ChatPreferenceAction action;
    const char *login;
    if (!decode_preference(q, &action, &login)) {
        if (q->action == 'p') {
            board_fail(r, "ERR command\r\n");
        } else {
            r->chat_action = 'E';
        }
        return;
    }

    MemberOutcome result =
        member_core_chat_preferences(&actor, action, login, &r->chat_preferences);
    if (result == MEMBER_CORE_OK) {
        fill_chat_result(q, r);
    } else if (result == MEMBER_CORE_INVALID && q->action != 'p') {
        /* The legacy chat loop consumes E without treating it as a failed job. */
        r->chat_action = 'E';
    } else {
        board_member_failed(result, r);
    }
}
