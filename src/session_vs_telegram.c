/* VS addresses telegrams by displayed connection and defers incoming text
 * while the terminal is busy. Chat Core owns delivery and recipient checks. */
#define _POSIX_C_SOURCE 200809L
#include "session_vs.h"
#include "mmm_input.h"
#include "chat.h"
#include <openssl/crypto.h>
#include <string.h>

static void send_telegram(Session *s, const ChatPresence *peers, char *argument) {
    VsCommand target = vs_command(argument);
    uint32_t id;
    if (mmm_number(target.key, &id) && chat_text_valid(target.argument)) {
        const ChatPresenceRow *peer = mmm_displayed_peer(peers, id, 1);
        if (peer) {
            mmm_telegram_send(s, mmm_telegram_target(peer), target.argument);
            return;
        }
    }
    session_display_menu_or_notice(s, DISPLAY_GUIDE_VS_SELECT_CONNECTION, NULL);
}

int vs_telegram_command(Session *s, VsCommand command) {
    VsUi *u = s->ui_binding.state;
    int list = !strcmp(command.key, "/W");
    if (!list && strcmp(command.key, "/T")) {
        return 0;
    }
    if (list || !*command.argument) {
        mmm_list_peers(s, &u->peers);
    } else {
        send_telegram(s, &u->peers, command.argument);
    }
    return 1;
}

/* Arrival and replay must both respect VS input and the current transport owner. */
int vs_chat_busy(const Session *s) {
    const MmmUi *m = &vs_view(s)->common;
    return !vs_ready(s) || m->input != INPUT_NONE || m->application.step || session_secret(s) ||
           s->connection.door || s->connection.zmodem || s->connection.zmodem_start ||
           s->connection.binary;
}

static int telegram_owner(const Session *s, const VsTelegramQueue *queue) {
    return queue->user == s->core.user && queue->epoch == s->core.user_epoch;
}

static void wipe_events(VsTelegramQueue *queue) {
    OPENSSL_cleanse(queue->events, sizeof(queue->events));
}

int vs_defer_telegram(Session *s, const ChatEvent *event) {
    VsUi *u = s->ui_binding.state;
    VsTelegramQueue *queue = &u->telegrams;
    if (!telegram_owner(s, queue)) {
        wipe_events(queue);
        queue->count = 0;
        queue->user = s->core.user;
        queue->epoch = s->core.user_epoch;
    }
    if (queue->count == sizeof(queue->events) / sizeof(queue->events[0])) {
        return 0;
    }
    queue->events[queue->count++] = *event;
    return 1;
}

void vs_flush_telegrams(Session *s) {
    VsUi *u = s->ui_binding.state;
    VsTelegramQueue *queue = &u->telegrams;
    if (!queue->count || vs_chat_busy(s)) {
        return;
    }

    /* Detach before replay. Stale recipients get neither output nor a prompt. */
    unsigned count = queue->count;
    queue->count = 0;
    if (telegram_owner(s, queue)) {
        for (unsigned i = 0; i < count; i++) {
            ChatEvent *event = &queue->events[i];
            event->replay = 1;
            mmm_chat_event(s, event);
        }
        mmm_prompt(s);
    }
    wipe_events(queue);
}
