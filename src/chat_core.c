#include "chat_core.h"
#include "utf8_plain.h"
#include <string.h>

enum { CHAT_SEND_INTERVAL_MS = 500, CHAT_CALL_INTERVAL_MS = 30000 };

static int required_text(const char *text, size_t maximum) {
    return utf8_plain_bounded(text, maximum, UTF8_SINGLE_LINE) && *text;
}

int chat_core_text_valid(const char *text) {
    return required_text(text, CHAT_TEXT);
}

static ChatPeer *find_peer(ChatCore *core, unsigned long id) {
    for (int i = 0; i < CONNECTION_MAX; i++) {
        if (core->peers[i].used && core->peers[i].identity.connection == id) {
            return &core->peers[i];
        }
    }
    return NULL;
}

/* Live settings use the first match. An empty login looks up the first
 * free slot. The member journal has its own replay order for numeric IDs. */
static int mute_index(const ChatPreferences *prefs, const char *login) {
    for (int i = 0; i < CHAT_MUTE_CAPACITY; i++) {
        if (!strcmp(prefs->muted[i], login)) {
            return i;
        }
    }
    return -1;
}

static int accepts_private(const ChatPeer *recipient, const char *login) {
    return !recipient->prefs.deny && mute_index(&recipient->prefs, login) < 0;
}

int chat_core_receive(ChatCore *core, unsigned long id, int enabled) {
    ChatPeer *peer = find_peer(core, id);
    if (!peer) {
        return 0;
    }
    peer->prefs.deny = !enabled;
    return 1;
}

static int registered_login(const ChatCore *core, const char *login) {
    for (int i = 0; i < CONNECTION_MAX; i++) {
        if (core->peers[i].used && !strcmp(core->peers[i].identity.login, login)) {
            return 1;
        }
    }
    return 0;
}

int chat_core_mute(ChatCore *core, unsigned long id, const char *login, int enabled) {
    ChatPeer *peer = find_peer(core, id);
    if (!peer || !*login || strlen(login) >= sizeof(peer->prefs.muted[0]) ||
        !strcmp(login, peer->identity.login)) {
        return 0;
    }
    ChatPreferences *prefs = &peer->prefs;
    int index = mute_index(prefs, login);
    if (index >= 0) {
        if (!enabled) {
            prefs->muted[index][0] = 0;
        }
        return 1;
    }
    if (!enabled) {
        return 1;
    }
    /* Only new entries require a currently registered target. */
    if (!registered_login(core, login)) {
        return 0;
    }
    int empty = mute_index(prefs, "");
    if (empty < 0) {
        return 0;
    }
    strcpy(prefs->muted[empty], login);
    return 1;
}

void chat_core_settings(ChatCore *core, unsigned long id) {
    ChatPeer *peer = find_peer(core, id);
    if (!peer) {
        return;
    }
    ChatEvent event = {0};
    event.kind = 'A';
    event.replay = 1;
    strcpy(event.text, peer->prefs.deny ? "OFF" : "ON");
    peer->notify(peer->context, &event);
    for (size_t i = 0; i < CHAT_MUTE_CAPACITY; i++) {
        if (peer->prefs.muted[i][0]) {
            event.kind = 'M';
            strcpy(event.login, peer->prefs.muted[i]);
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
    return event->kind == 'S' && mute_index(&peer->prefs, event->login) >= 0;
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

void chat_core_apply_preferences(ChatCore *core, uint32_t user, const ChatPreferences *settings) {
    for (int i = 0; i < CONNECTION_MAX; i++) {
        ChatPeer *peer = &core->peers[i];
        if (peer->used && peer->identity.user == user &&
            peer->prefs.revision <= settings->revision) {
            peer->prefs = *settings;
        }
    }
}

int chat_core_join(ChatCore *core, unsigned long id, uint32_t user, const char *login,
                   const char *name, ChatNotify notify, void *context) {
    ChatPreferences defaults = {0};
    return chat_core_join_config(core, id, user, login, name, notify, context, &defaults);
}

/** An existing member session may supply a newer revision. Equal revisions
 * keep the caller's settings for this new connection, unlike an explicit refresh. */
static void inherit_preferences(const ChatCore *core, ChatPeer *peer,
                                const ChatPreferences *settings) {
    peer->prefs = *settings;
    for (int i = 0; i < CONNECTION_MAX; i++) {
        const ChatPeer *other = &core->peers[i];
        if (other->used && other->identity.user == peer->identity.user &&
            other->prefs.revision > peer->prefs.revision) {
            peer->prefs = other->prefs;
        }
    }
}

/* Consume a generation only for an available slot after input validation. */
static ChatPeer *allocate_peer(ChatCore *core) {
    if (core->next_generation == UINT64_MAX) {
        return NULL;
    }
    for (int i = 0; i < CONNECTION_MAX; i++) {
        ChatPeer *peer = &core->peers[i];
        if (!peer->used) {
            memset(peer, 0, sizeof(*peer));
            peer->generation = ++core->next_generation;
            peer->used = 1;
            return peer;
        }
    }
    return NULL;
}

typedef enum { CHAT_REGISTER, CHAT_ENTER_ROOM } RegistrationPurpose;

/**
 * @brief Resolve the connection once, before refreshing or allocating the slot.
 * @return A borrowed slot, or NULL without changing preferences or consuming a generation.
 * @note A room entry without a previous registration lasts only until the peer leaves.
 */
static ChatPeer *register_peer(ChatCore *core, unsigned long id, uint32_t user, const char *login,
                               const char *name, ChatNotify notify, void *context,
                               const ChatPreferences *settings, RegistrationPurpose purpose) {
    ChatPeer *peer = find_peer(core, id);
    if (peer && (peer->identity.user != user || (purpose == CHAT_ENTER_ROOM && peer->room))) {
        return NULL;
    }
    /* A preference refresh uses the original identity and callback. A room
     * entry also consumes a display name and a separate replay callback. */
    if (peer && purpose == CHAT_REGISTER) {
        chat_core_apply_preferences(core, user, settings);
        return peer;
    }
    if (!user || !notify || !required_text(name, sizeof(peer->identity.name) - 1)) {
        return NULL;
    }
    if (peer) {
        chat_core_apply_preferences(core, user, settings);
        peer->resident = 1;
    } else {
        if (!required_text(login, sizeof(peer->identity.login) - 1)) {
            return NULL;
        }
        peer = allocate_peer(core);
        if (!peer) {
            return NULL;
        }
        peer->resident = purpose == CHAT_REGISTER;
        peer->notify = notify;
        peer->context = context;
        peer->identity.user = user;
        peer->identity.connection = id;
        strcpy(peer->identity.login, login);
        inherit_preferences(core, peer, settings);
    }
    strcpy(peer->identity.name, name);
    return peer;
}

int chat_core_register(ChatCore *core, unsigned long id, uint32_t user, const char *login,
                       const char *name, ChatNotify notify, void *context,
                       const ChatPreferences *settings) {
    return register_peer(core, id, user, login, name, notify, context, settings, CHAT_REGISTER) !=
           NULL;
}

/** Replay uses the join callback, even when live delivery uses an earlier registration. */
static void replay_history(const ChatCore *core, const ChatPeer *peer, ChatNotify notify,
                           void *context) {
    for (unsigned i = 0; i < core->history_count; i++) {
        if (hides_speech(peer, &core->history[i])) {
            continue;
        }
        ChatEvent event = core->history[i];
        event.replay = 1;
        notify(context, &event);
    }
}

int chat_core_join_config(ChatCore *core, unsigned long id, uint32_t user, const char *login,
                          const char *name, ChatNotify notify, void *context,
                          const ChatPreferences *settings) {
    ChatPeer *peer =
        register_peer(core, id, user, login, name, notify, context, settings, CHAT_ENTER_ROOM);
    if (!peer) {
        return 0;
    }
    peer->room = 1;
    replay_history(core, peer, notify, context);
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

/* A resident receives its own leave event before a disconnect removes it.
 * A room-only peer is already gone when the remaining peers are notified. */
static void leave_room(ChatCore *core, ChatPeer *peer) {
    ChatEvent event = peer->identity;
    event.kind = 'L';
    peer->room = 0;
    if (!peer->resident) {
        memset(peer, 0, sizeof(*peer));
    }
    broadcast(core, &event);
    trim_vacant_history(core);
}

void chat_core_leave(ChatCore *core, unsigned long id) {
    ChatPeer *peer = find_peer(core, id);
    if (peer && peer->room) {
        leave_room(core, peer);
    }
}

void chat_core_disconnect(ChatCore *core, unsigned long id) {
    ChatPeer *peer = find_peer(core, id);
    if (!peer) {
        return;
    }
    if (peer->room) {
        leave_room(core, peer);
        if (peer->resident) {
            memset(peer, 0, sizeof(*peer));
        }
        return;
    }
    ChatEvent event = peer->identity;
    event.kind = 'X';
    memset(peer, 0, sizeof(*peer));
    for (int i = 0; i < CONNECTION_MAX; i++) {
        if (core->peers[i].used) {
            core->peers[i].notify(core->peers[i].context, &event);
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
    if (!peer || !utf8_plain_bounded(text, CHAT_MEMO_BYTES, UTF8_SINGLE_LINE)) {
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

/** Only the candidate filter is shared. A snapshot also verifies the requester. */
static int listed_in_presence(const ChatPeer *peer, int room_only) {
    return peer->used && (!room_only || peer->room);
}

/** Copy the connection generation and the private reception policy for this requester. */
static void presence_row(ChatPresenceRow *row, const ChatPeer *peer, const char *requester) {
    row->connection = peer->identity.connection;
    row->generation = peer->generation;
    row->accepts_telegram = accepts_private(peer, requester);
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

int chat_core_presence(ChatCore *core, unsigned long id, uint32_t user, int room_only,
                       ChatPresence *out) {
    out->count = 0;
    const ChatPeer *actor = find_peer(core, id);
    if (!actor || actor->identity.user != user || (room_only && !actor->room)) {
        return 0;
    }
    for (unsigned i = 0; i < CONNECTION_MAX; i++) {
        const ChatPeer *peer = &core->peers[i];
        if (!listed_in_presence(peer, room_only)) {
            continue;
        }
        presence_row(&out->rows[out->count++], peer, actor->identity.login);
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
        if (!listed_in_presence(listed, room_only)) {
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

/* Use only slots resolved during this call. Callbacks cannot reenter the core. */
static int deliver_private(ChatPeer *sender, ChatPeer *receiver, const char *text, uint64_t now) {
    if (!sender || !receiver || sender == receiver) {
        return -2;
    }
    if (!accepts_private(receiver, sender->identity.login)) {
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

int chat_core_private_scoped(ChatCore *core, unsigned long from, unsigned long to,
                             uint64_t generation, const char *text, uint64_t now) {
    ChatPeer *receiver = find_peer(core, to);
    if (!receiver || receiver->generation != generation) {
        return -2;
    }
    return deliver_private(find_peer(core, from), receiver, text, now);
}

int chat_core_private(ChatCore *core, unsigned long from, unsigned long to, const char *text,
                      uint64_t now) {
    return deliver_private(find_peer(core, from), find_peer(core, to), text, now);
}

int chat_core_restore_public(ChatCore *core, const ChatEvent *event) {
    if (!event || event->kind != 'S' || !event->user || event->user > MEMBER_MAX ||
        !required_text(event->login, sizeof(event->login) - 1) ||
        !required_text(event->name, sizeof(event->name) - 1) ||
        !chat_core_text_valid(event->text)) {
        return 0;
    }
    reserve_history_slot(core);
    ChatEvent copy = *event;
    copy.connection = 0;
    copy.replay = 0;
    core->history[core->history_count++] = copy;
    return 1;
}
