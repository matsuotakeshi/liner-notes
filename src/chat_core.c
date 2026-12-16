#include "chat_core.h"
#include <string.h>

enum { CHAT_SEND_INTERVAL_MS = 500, CHAT_CALL_INTERVAL_MS = 30000 };

/**
 * @brief Decode the next non-ASCII scalar without reading past the input.
 * @param[in] bytes Borrowed prefix starting with a non-ASCII byte.
 * @param[in] remaining Available bytes, at least one.
 * @param[out] scalar Set only for a complete, shortest-form UTF-8 sequence.
 * @return Bytes consumed, or zero for malformed input.
 */
static size_t decode_multibyte(const unsigned char *bytes, size_t remaining, uint32_t *scalar) {
    const unsigned lead = bytes[0];
    size_t width;
    uint32_t value;
    uint32_t minimum;
    if (lead >= 0xc2 && lead <= 0xdf) {
        width = 2;
        value = lead & 0x1f;
        minimum = 0x80;
    } else if (lead >= 0xe0 && lead <= 0xef) {
        width = 3;
        value = lead & 0x0f;
        minimum = 0x800;
    } else if (lead >= 0xf0 && lead <= 0xf4) {
        width = 4;
        value = lead & 0x07;
        minimum = 0x10000;
    } else {
        return 0;
    }
    if (width > remaining) {
        return 0;
    }
    for (size_t i = 1; i < width; i++) {
        if ((bytes[i] & 0xc0) != 0x80) {
            return 0;
        }
        value = (value << 6) | (bytes[i] & 0x3f);
    }
    if (value < minimum || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) {
        return 0;
    }
    *scalar = value;
    return width;
}

int chat_core_text_valid(const char *text) {
    const size_t size = strlen(text);
    if (!size || size > CHAT_TEXT) {
        return 0;
    }
    const unsigned char *bytes = (const unsigned char *)text;
    size_t offset = 0;
    while (offset < size) {
        uint32_t scalar = bytes[offset];
        size_t width = 1;
        if (scalar >= 0x80) {
            width = decode_multibyte(bytes + offset, size - offset, &scalar);
            if (!width) {
                return 0;
            }
        }
        if (scalar < 0x20 || (scalar >= 0x7f && scalar <= 0x9f)) {
            return 0;
        }
        offset += width;
    }
    return 1;
}

static ChatPeer *find_peer(ChatCore *core, unsigned long id) {
    for (int i = 0; i < CONNECTION_MAX; i++) {
        if (core->peers[i].used && core->peers[i].identity.connection == id) {
            return &core->peers[i];
        }
    }
    return NULL;
}

static int is_muted(const ChatPeer *peer, const char *login) {
    for (size_t i = 0; i < sizeof(peer->muted) / sizeof(peer->muted[0]); i++) {
        if (!strcmp(peer->muted[i], login)) {
            return 1;
        }
    }
    return 0;
}

int chat_core_receive(ChatCore *core, unsigned long id, int enabled) {
    ChatPeer *peer = find_peer(core, id);
    if (!peer) {
        return 0;
    }
    peer->deny = !enabled;
    return 1;
}

int chat_core_mute(ChatCore *core, unsigned long id, const char *login, int enabled) {
    ChatPeer *peer = find_peer(core, id);
    if (!peer || !*login || strlen(login) > 32 || !strcmp(login, peer->identity.login)) {
        return 0;
    }
    for (size_t i = 0; i < sizeof(peer->muted) / sizeof(peer->muted[0]); i++) {
        if (!strcmp(peer->muted[i], login)) {
            if (!enabled) {
                peer->muted[i][0] = 0;
            }
            return 1;
        }
    }
    if (!enabled) {
        return 1;
    }
    int known = 0;
    for (int i = 0; i < CONNECTION_MAX; i++) {
        if (core->peers[i].used && !strcmp(core->peers[i].identity.login, login)) {
            known = 1;
        }
    }
    if (!known) {
        return 0;
    }
    for (size_t i = 0; i < sizeof(peer->muted) / sizeof(peer->muted[0]); i++) {
        if (!peer->muted[i][0]) {
            strcpy(peer->muted[i], login);
            return 1;
        }
    }
    return 0;
}

void chat_core_settings(ChatCore *core, unsigned long id) {
    ChatPeer *peer = find_peer(core, id);
    if (!peer) {
        return;
    }
    ChatEvent event = {0};
    event.kind = 'A';
    event.replay = 1;
    strcpy(event.text, peer->deny ? "OFF" : "ON");
    peer->notify(peer->context, &event);
    for (size_t i = 0; i < sizeof(peer->muted) / sizeof(peer->muted[0]); i++) {
        if (peer->muted[i][0]) {
            event.kind = 'M';
            strcpy(event.login, peer->muted[i]);
            peer->notify(peer->context, &event);
        }
    }
    memset(&event, 0, sizeof(event));
    event.kind = 'E';
    peer->notify(peer->context, &event);
}

/** @brief Make room for one event, retaining the most recent entries in delivery order. */
static void reserve_history_slot(ChatCore *core) {
    if (core->history_count == CHAT_HISTORY) {
        memmove(core->history, core->history + 1, sizeof(core->history[0]) * (CHAT_HISTORY - 1));
        core->history_count--;
    }
}

/** @brief Presence events are never filtered by a speaker mute. */
static int hides_speech(const ChatPeer *peer, const ChatEvent *event) {
    return event->kind == 'S' && is_muted(peer, event->login);
}

static void broadcast(ChatCore *core, const ChatEvent *event) {
    reserve_history_slot(core);
    core->history[core->history_count++] = *event;
    for (int i = 0; i < CONNECTION_MAX; i++) {
        const ChatPeer *recipient = &core->peers[i];
        if (!recipient->used || (!recipient->room && event->kind != 'L')) {
            continue;
        }
        if (!hides_speech(recipient, event)) {
            recipient->notify(recipient->context, event);
        }
    }
}

static void copy_preferences(ChatPeer *peer, const ChatPreferences *settings) {
    peer->revision = settings->revision;
    peer->deny = settings->deny;
    memcpy(peer->muted, settings->muted, sizeof(peer->muted));
}

void chat_core_apply_preferences(ChatCore *core, uint32_t user, const ChatPreferences *settings) {
    for (int i = 0; i < CONNECTION_MAX; i++) {
        ChatPeer *peer = &core->peers[i];
        if (peer->used && peer->identity.user == user && peer->revision <= settings->revision) {
            copy_preferences(peer, settings);
        }
    }
}

int chat_core_join(ChatCore *core, unsigned long id, uint32_t user, const char *login,
                   const char *name, ChatNotify notify, void *context) {
    ChatPreferences defaults = {0};
    return chat_core_join_config(core, id, user, login, name, notify, context, &defaults);
}

int chat_core_register(ChatCore *core, unsigned long id, uint32_t user, const char *login,
                       const char *name, ChatNotify notify, void *context,
                       const ChatPreferences *settings) {
    ChatPeer *peer = find_peer(core, id);
    if (peer) {
        if (peer->identity.user != user) {
            return 0;
        }
        chat_core_apply_preferences(core, user, settings);
        return 1;
    }
    if (!user || !notify || strlen(login) > 32 || strlen(name) > 80 ||
        !chat_core_text_valid(login) || !chat_core_text_valid(name)) {
        return 0;
    }
    for (int i = 0; i < CONNECTION_MAX; i++) {
        if (!core->peers[i].used) {
            peer = &core->peers[i];
            break;
        }
    }
    if (!peer || core->next_generation == UINT64_MAX) {
        return 0;
    }
    memset(peer, 0, sizeof(*peer));
    peer->generation = ++core->next_generation;
    peer->used = 1;
    peer->resident = 1;
    peer->notify = notify;
    peer->context = context;
    peer->identity.user = user;
    peer->identity.connection = id;
    strcpy(peer->identity.login, login);
    strcpy(peer->identity.name, name);
    copy_preferences(peer, settings);
    /* Only a strictly newer active snapshot supersedes the supplied revision. */
    for (int i = 0; i < CONNECTION_MAX; i++) {
        if (core->peers[i].used && core->peers[i].identity.user == user &&
            core->peers[i].revision > peer->revision) {
            peer->revision = core->peers[i].revision;
            peer->deny = core->peers[i].deny;
            memcpy(peer->muted, core->peers[i].muted, sizeof(peer->muted));
        }
    }
    return 1;
}

int chat_core_join_config(ChatCore *core, unsigned long id, uint32_t user, const char *login,
                          const char *name, ChatNotify notify, void *context,
                          const ChatPreferences *settings) {
    ChatPeer *peer = find_peer(core, id);
    int resident = peer != NULL;
    if (peer && peer->room) {
        return 0;
    }
    if (!chat_core_register(core, id, user, login, name, notify, context, settings)) {
        return 0;
    }
    peer = find_peer(core, id);
    peer->resident = resident;
    peer->room = 1;
    strcpy(peer->identity.name, name);
    for (unsigned i = 0; i < core->history_count; i++) {
        if (hides_speech(peer, &core->history[i])) {
            continue;
        }
        ChatEvent event = core->history[i];
        event.replay = 1;
        notify(context, &event);
    }
    ChatEvent event = peer->identity;
    event.kind = 'J';
    broadcast(core, &event);
    return 1;
}

/** @brief After the last leave notification, keep only speech when logging is enabled.
 * The callback must not be queried while any participant remains in the room.
 */
static void trim_vacant_history(ChatCore *core) {
    for (int i = 0; i < CONNECTION_MAX; i++) {
        if (core->peers[i].used && core->peers[i].room) {
            return;
        }
    }
    unsigned kept = 0;
    if (core->persistence.enabled && core->persistence.enabled(core->persistence.context)) {
        for (unsigned i = 0; i < core->history_count; i++) {
            if (core->history[i].kind == 'S') {
                core->history[kept++] = core->history[i];
            }
        }
    }
    memset(core->history + kept, 0, (CHAT_HISTORY - kept) * sizeof(core->history[0]));
    core->history_count = kept;
}

void chat_core_leave(ChatCore *core, unsigned long id) {
    ChatPeer *peer = find_peer(core, id);
    if (!peer || !peer->room) {
        return;
    }
    ChatEvent event = peer->identity;
    event.kind = 'L';
    peer->room = 0;
    if (!peer->resident) {
        memset(peer, 0, sizeof(*peer));
    }
    broadcast(core, &event);
    trim_vacant_history(core);
}

void chat_core_disconnect(ChatCore *core, unsigned long id) {
    ChatPeer *peer = find_peer(core, id);
    if (!peer) {
        return;
    }
    const int was_in_room = peer->room;
    ChatEvent event = peer->identity;
    event.kind = 'X';
    chat_core_leave(core, id);
    memset(peer, 0, sizeof(*peer));
    if (!was_in_room) {
        for (int i = 0; i < CONNECTION_MAX; i++) {
            if (core->peers[i].used) {
                core->peers[i].notify(core->peers[i].context, &event);
            }
        }
    }
}

void chat_core_admin(ChatCore *core, unsigned long id, int enabled) {
    ChatPeer *peer = find_peer(core, id);
    if (peer) {
        peer->admin = enabled;
    }
}

int chat_core_memo(ChatCore *core, unsigned long id, const char *text) {
    ChatPeer *peer = find_peer(core, id);
    if (!peer || strlen(text) > 80 || (*text && !chat_core_text_valid(text))) {
        return 0;
    }
    strcpy(peer->identity.text, text);
    return 1;
}

int chat_core_call(ChatCore *core, unsigned long id, const char *text, uint64_t now) {
    ChatPeer *peer = find_peer(core, id);
    if (!peer || !chat_core_text_valid(text)) {
        return -2;
    }
    if (peer->called && now - peer->called_at < CHAT_CALL_INTERVAL_MS) {
        return -1;
    }
    peer->called = 1;
    peer->called_at = now;
    ChatEvent event = peer->identity;
    event.kind = 'C';
    strcpy(event.text, text);
    int delivered = 0;
    for (int i = 0; i < CONNECTION_MAX; i++) {
        if (core->peers[i].used && core->peers[i].admin &&
            core->peers[i].identity.connection != id &&
            core->peers[i].notify(core->peers[i].context, &event)) {
            delivered++;
        }
    }
    return delivered;
}

int chat_core_presence(ChatCore *core, unsigned long id, uint32_t user, int room_only,
                       ChatPresence *out) {
    out->count = 0;
    const ChatPeer *actor = find_peer(core, id);
    if (!actor || actor->identity.user != user || (room_only && !actor->room)) {
        return 0;
    }
    for (unsigned i = 0; i < CONNECTION_MAX; i++) {
        const ChatPeer *peer = &core->peers[i];
        if (!peer->used || (room_only && !peer->room)) {
            continue;
        }
        ChatPresenceRow *row = &out->rows[out->count++];
        row->connection = peer->identity.connection;
        row->generation = peer->generation;
        row->accepts_telegram = !peer->deny && !is_muted(peer, actor->identity.login);
        row->in_chat = peer->room;
        strcpy(row->login, peer->identity.login);
        strcpy(row->name, peer->identity.name);
        size_t length = strlen(peer->identity.text);
        if (length >= sizeof(row->memo)) {
            length = 0;
        }
        memcpy(row->memo, peer->identity.text, length);
        row->memo[length] = 0;
    }
    return 1;
}

/** @brief Report identities in slot order, followed by a single presence terminator.
 * A registered requester can ask for the room list from outside the room.
 */
static void notify_presence(ChatCore *core, unsigned long id, int room_only) {
    ChatPeer *peer = find_peer(core, id);
    if (!peer) {
        return;
    }
    for (int i = 0; i < CONNECTION_MAX; i++) {
        const ChatPeer *listed = &core->peers[i];
        if (!listed->used || (room_only && !listed->room)) {
            continue;
        }
        ChatEvent event = listed->identity;
        event.kind = 'W';
        event.replay = 1;
        peer->notify(peer->context, &event);
    }
    ChatEvent end = {.kind = 'E', .presence_end = 1};
    peer->notify(peer->context, &end);
}

void chat_core_online(ChatCore *core, unsigned long id) {
    notify_presence(core, id, 0);
}

void chat_core_who(ChatCore *core, unsigned long id) {
    notify_presence(core, id, 1);
}

static int send_too_soon(const ChatPeer *sender, uint64_t now) {
    return sender->said && now - sender->last < CHAT_SEND_INTERVAL_MS;
}

int chat_core_say(ChatCore *core, unsigned long id, const char *text, uint64_t now) {
    ChatPeer *peer = find_peer(core, id);
    if (!peer || !peer->room || !chat_core_text_valid(text)) {
        return 0;
    }
    if (send_too_soon(peer, now)) {
        return -1;
    }
    /* A public save failure still consumes the interval. */
    peer->last = now;
    peer->said = 1;
    ChatEvent event = peer->identity;
    event.kind = 'S';
    strcpy(event.text, text);
    if (core->persistence.save && !core->persistence.save(core->persistence.context, &event)) {
        return -4;
    }
    broadcast(core, &event);
    return 1;
}

uint64_t chat_core_target_generation(ChatCore *core, unsigned long from, unsigned long to) {
    ChatPeer *peer = find_peer(core, to);
    return peer && from != to && find_peer(core, from) ? peer->generation : 0;
}

int chat_core_target(ChatCore *core, unsigned long from, unsigned long to) {
    return chat_core_target_generation(core, from, to) != 0;
}

int chat_core_private_scoped(ChatCore *core, unsigned long from, unsigned long to,
                             uint64_t generation, const char *text, uint64_t now) {
    ChatPeer *sender = find_peer(core, from);
    ChatPeer *receiver = find_peer(core, to);
    if (!sender || !receiver || from == to || receiver->generation != generation) {
        return -2;
    }
    if (receiver->deny || is_muted(receiver, sender->identity.login)) {
        return -3;
    }
    if (!chat_core_text_valid(text)) {
        return 0;
    }
    if (send_too_soon(sender, now)) {
        return -1;
    }
    ChatEvent event = sender->identity;
    event.kind = 'I';
    strcpy(event.text, text);
    /* Private events never pass through broadcast() or its history ring. */
    if (!receiver->notify(receiver->context, &event)) {
        return -2;
    }
    /* A rejected private delivery can be retried immediately. */
    sender->last = now;
    sender->said = 1;
    event = receiver->identity;
    event.kind = 'O';
    strcpy(event.text, text);
    sender->notify(sender->context, &event);
    return 1;
}

int chat_core_private(ChatCore *core, unsigned long from, unsigned long to, const char *text,
                      uint64_t now) {
    return chat_core_private_scoped(core, from, to, chat_core_target_generation(core, from, to),
                                    text, now);
}

int chat_core_restore_public(ChatCore *core, const ChatEvent *event) {
    if (!event || event->kind != 'S' || !event->user || event->user > MEMBER_MAX ||
        !memchr(event->login, 0, sizeof(event->login)) ||
        !memchr(event->name, 0, sizeof(event->name)) ||
        !memchr(event->text, 0, sizeof(event->text)) || !chat_core_text_valid(event->login) ||
        !chat_core_text_valid(event->name) || !chat_core_text_valid(event->text)) {
        return 0;
    }
    reserve_history_slot(core);
    ChatEvent copy = *event;
    copy.connection = 0;
    copy.replay = 0;
    core->history[core->history_count++] = copy;
    return 1;
}
