/* MMM-family chat input, connection selection and presentation.
 * The worker authorizes requests; Chat Core checks recipients and delivers messages. */
#define _POSIX_C_SOURCE 200809L
#include "session_mmm_internal.h"
#include "session_big_model.h"
#include "session_display.h"
#include "session_erika_k.h"
#include "session_vs.h"
#include "chat.h"
#include <string.h>

void mmm_filter_peers(ChatPresence *list, unsigned long self) {
    unsigned kept = 0;
    for (unsigned i = 0; i < list->count; i++) {
        const ChatPresenceRow *peer = &list->rows[i];
        if (*peer->login && peer->connection != self) {
            list->rows[kept++] = *peer;
        }
    }
    list->count = kept;
}

const ChatPresenceRow *mmm_displayed_peer(const ChatPresence *list, unsigned long id,
                                          int telegram) {
    for (unsigned i = 0; i < list->count; i++) {
        const ChatPresenceRow *peer = &list->rows[i];
        if (peer->connection == id && (!telegram || peer->accepts_telegram)) {
            return peer;
        }
    }
    return NULL;
}

int mmm_collect_peers(const Session *s, ChatPresence *list) {
    if (!chat_presence(s->core.id, s->core.user, 0, list)) {
        return 0;
    }
    mmm_filter_peers(list, s->core.id);
    return 1;
}

void mmm_list_peers(Session *s, ChatPresence *list) {
    if (!mmm_collect_peers(s, list)) {
        return;
    }
    if (!session_display_emit_peers(s, list->rows, list->count, NULL)) {
        session_display_unavailable(s);
    }
}

void mmm_submit_chat_preference(Session *s, OperationRequest *request, ChatPreferenceAction setting,
                                const ChatPresenceRow *peer) {
    if (!request) {
        return;
    }
    request->action = 'p';
    request->number = setting;
    if (peer) {
        strcpy(request->body, peer->login);
    }
    mmm_submit(s, request, JOB_CHAT);
}

void mmm_set_telegram_reception(Session *s, int enabled) {
    OperationRequest *request = mmm_request(s, '&');
    ChatPreferenceAction setting = enabled ? CHAT_PREF_RECEIVE_ON : CHAT_PREF_RECEIVE_OFF;
    mmm_submit_chat_preference(s, request, setting, NULL);
}

/** Only a telegram has a recipient. Copy the selected address as a unit before
 * handing ownership of the request to the session. */
static void submit_chat(Session *s, int action, const char *text, const MmmTelegramTarget *target) {
    OperationRequest *q = mmm_request(s, '&');
    if (!q) {
        return;
    }
    q->action = action;
    if (target) {
        q->chat_target = target->connection;
        q->chat_generation = target->generation;
    }
    _Static_assert(sizeof(q->body) > CHAT_TEXT, "chat text must fit the operation body");
    strcpy(q->body, text);
    mmm_submit(s, q, JOB_CHAT);
}

MmmTelegramTarget mmm_telegram_select(const Session *s, unsigned long connection) {
    return (MmmTelegramTarget){connection, chat_target_generation(s->core.id, connection)};
}

void mmm_telegram_send(Session *s, MmmTelegramTarget target, const char *text) {
    submit_chat(s, 'D', text, &target);
}

/** Each dialect has already split the command. Reject invalid text before any lookup. */
static int telegram_fields(const char *number, const char *body, uint32_t *id) {
    return mmm_number(number, id) && chat_text_valid(body);
}

int mmm_telegram_listed(Session *s, const ChatPresence *peers, const char *number,
                        const char *body) {
    uint32_t id;
    if (!telegram_fields(number, body, &id)) {
        return 0;
    }
    const ChatPresenceRow *peer = mmm_displayed_peer(peers, id, 1);
    if (!peer) {
        return 0;
    }
    mmm_telegram_send(s, mmm_telegram_target(peer), body);
    return 1;
}

int mmm_telegram_live(Session *s, const char *number, const char *body) {
    uint32_t id;
    if (!telegram_fields(number, body, &id)) {
        return 0;
    }
    mmm_telegram_send(s, mmm_telegram_select(s, id), body);
    return 1;
}

void mmm_chat_control(Session *s, MmmChatControl control) {
    switch (control) {
    case MMM_CHAT_JOIN:
        mmm_simple_operation(s, '&', 'J', 0, JOB_CHAT);
        break;
    case MMM_CHAT_ONLINE:
        mmm_simple_operation(s, '&', 'O', 0, JOB_CHAT);
        break;
    case MMM_CHAT_EMPTY_CALL:
        mmm_simple_operation(s, '&', 'C', 0, JOB_CHAT);
        break;
    case MMM_CHAT_TALK_ON:
    case MMM_CHAT_TALK_OFF:
        /* BIG-Model uses the uppercase preference action with its original body. */
        submit_chat(s, 'P', control == MMM_CHAT_TALK_ON ? "/TALK ON" : "/TALK OFF", NULL);
        break;
    }
}

int mmm_chat_message(Session *s, MmmChatMessage kind, const char *text) {
    if (!chat_text_valid(text)) {
        return 0;
    }
    switch (kind) {
    case MMM_CHAT_SAY:
        submit_chat(s, 'S', text, NULL);
        return 1;
    case MMM_CHAT_CALL:
        submit_chat(s, 'C', text, NULL);
        return 1;
    }
    return 0;
}

/* Resolve the live connection only after checking both fields. A busy
 * request is reported by submission and must not cause a second notice. */
static void send_wire(Session *s, const char *argument, MmmNumberField field) {
    uint32_t id;
    const char *body = mmm_number_tail(argument, field, &id);
    if (!body || !chat_text_valid(body) ||
        (field == MMM_FIELD_MASH_WIRE && !board_feature_enabled("chat"))) {
        mmm_bad_service_command(s);
        return;
    }
    mmm_telegram_send(s, mmm_telegram_select(s, id), body);
}

void mmm_mash_wire(Session *s, const char *argument) {
    send_wire(s, argument, MMM_FIELD_MASH_WIRE);
}

/* Other sessions can receive a leave event synchronously. Keep each
 * dialect's local room flag at its original value during that callback. */
void mmm_chat_leave(Session *s, MmmChatLeaveOrder order) {
    if (order == MMM_CHAT_CLEAR_FIRST) {
        mmm_state(s)->chatting = 0;
    }
    chat_leave(s->core.id);
    if (order == MMM_CHAT_NOTIFY_FIRST) {
        mmm_state(s)->chatting = 0;
    }
}

void mmm_chat_line(Session *s, const char *text) {
    if (!strcmp(text, "/leave") || !strcmp(text, ".") || !strcmp(text, "/")) {
        mmm_state(s)->screen = MAIN_SCREEN;
        mmm_chat_leave(s, MMM_CHAT_CLEAR_FIRST);
        mmm_menu(s, 1);
        return;
    }
    if (!strcmp(text, "?")) {
        mmm_menu(s, 1);
        return;
    }
    if (!strcmp(text, "/who")) {
        mmm_chat_control(s, MMM_CHAT_ONLINE);
        return;
    }
    if (!strncmp(text, "/wire ", 6)) {
        send_wire(s, text + 6, MMM_FIELD_NUMBER);
    } else if (!strncmp(text, "/say ", 5) && chat_text_valid(text)) {
        /* The MMM byte limit includes the prefix. Send the suffix literally. */
        submit_chat(s, 'S', text + 5, NULL);
    } else if (*text == '/' || !mmm_chat_message(s, MMM_CHAT_SAY, text)) {
        mmm_bad_service_command(s);
    }
}

int mmm_chat_event(Session *s, const ChatEvent *e) {
    const MmmUi *m = mmm_view(s);
    if (erika_active(s) && e->kind == 'I') {
        return erika_chat_notice(s, e);
    }
    if (e->kind == 'I' || e->kind == 'C') {
        if (vs_active(s)) {
            if (s->core.pending || m->screen == NEW_SCREEN || vs_chat_busy(s)) {
                return e->kind == 'I' && vs_defer_telegram(s, e);
            }
        } else if (session_secret(s) || m->input || m->application.step || s->core.pending) {
            return 0;
        }
    }
    if (strchr("LJS", e->kind) && !m->chatting) {
        return 1;
    }
    /* MASH telegrams also have a sender acknowledgement outside the room. */
    if (e->kind == 'O' && !m->chatting && s->ui_binding.active != session_ui_mash() &&
        !big_model_active(s)) {
        return 1;
    }
    if (!strchr("WISCJLOE", e->kind) || (e->kind == 'E' && !e->presence_end)) {
        return 1;
    }
    char text[DISPLAY_OUTPUT_MAX];
    if (session_display_render_chat_event(s, e, text, sizeof(text))) {
        session_impl_queue_text(s, text);
    } else if (e->kind != 'E') {
        return 0;
    }
    if (!e->replay && e->connection != s->core.id &&
        (e->kind == 'I' || e->kind == 'S' || e->kind == 'C')) {
        mmm_prompt(s);
    }
    return s->core.active;
}

void mmm_sysop_call(Session *s, const char *reason) {
    char local[CHAT_TEXT + 3];
    if (!*reason) {
        if (!session_display_label(s, DISPLAY_GUIDE_SYSOP_CALL_DEFAULT, local, sizeof(local)) ||
            !mmm_chat_message(s, MMM_CHAT_CALL, local)) {
            session_display_unavailable(s);
        }
    } else if (!mmm_chat_message(s, MMM_CHAT_CALL, reason)) {
        mmm_bad_service_command(s);
    }
}

static void show_telegram_reception(Session *s, const ChatPreferences *settings) {
    session_display_menu_or_notice(
        s, settings->deny ? DISPLAY_GUIDE_TELEGRAMS_OFF : DISPLAY_GUIDE_TELEGRAMS_ON, NULL);
}

void mmm_chat_result(Session *s, const OperationResult *r, uint64_t now) {
    MmmUi *m = mmm_state(s);
    int ok = 0;
    const int action = r->chat_action;
    switch (action) {
    case 'J':
        m->chatting = 1;
        m->screen = CHAT_SCREEN;
        ok = session_chat_join_room(s, r);
        if (ok) {
            mmm_menu(s, 1);
        } else {
            m->chatting = 0;
            m->screen = MAIN_SCREEN;
        }
        break;
    case 'O':
        if (!session_display_emit(s, DISPLAY_ONLINE_HEADING) && big_model_active(s)) {
            session_display_menu_or_notice(s, DISPLAY_DIALOG_BIG_CONNECTIONS, NULL);
        }
        chat_online(s->core.id);
        ok = 1;
        break;
    case 'S':
    case 'D':
        ok = session_chat_send(s, r, now);
        if (action == 'D' && erika_active(s)) {
            erika_telegram_result(s, ok);
            return;
        }
        break;
    case 'p':
        if (erika_active(s)) {
            show_telegram_reception(s, &r->chat_preferences);
            return;
        }
        if (s->ui_binding.active == session_ui_net_cock()) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_CHAT_PREF_SAVED, NULL);
            return;
        }
        break;
    case 'P':
        if (big_model_active(s)) {
            show_telegram_reception(s, &r->chat_preferences);
            return;
        }
        break;
    case 'C':
        ok = chat_call(s->core.id, r->text, now);
        if (ok > 0) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_SYSOP_NOTIFIED, NULL);
        } else if (!ok) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_SYSOP_ABSENT, NULL);
            return;
        }
        break;
    }
    if (ok <= 0) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_CHAT_UNAVAILABLE, NULL);
    }
}
