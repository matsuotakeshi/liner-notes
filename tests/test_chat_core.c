#include "chat_core.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    ChatEvent events[512];
    unsigned count;
    int reject;
} Sink;
typedef struct {
    ChatEvent last;
    unsigned writes;
    int fail;
    int enabled;
    Sink *observe;
    unsigned before;
} Store;
static ChatCore first;
static ChatCore second;
static Sink alice;
static Sink bob;
static Sink carol;
static int notify(void *context, const ChatEvent *event) {
    Sink *sink = context;
    if (sink->reject) {
        return 0;
    }
    assert(sink->count < 512);
    sink->events[sink->count++] = *event;
    return 1;
}
static int save(void *context, const ChatEvent *event) {
    Store *store = context;
    assert(event->kind == 'S');
    if (store->observe) {
        assert(store->observe->count == store->before); /* durable before delivery */
    }
    store->writes++;
    store->last = *event;
    return !store->fail;
}
static int enabled(void *context) {
    return ((Store *)context)->enabled;
}
static void reset(void) {
    memset(&first, 0, sizeof(first));
    memset(&second, 0, sizeof(second));
    memset(&alice, 0, sizeof(alice));
    memset(&bob, 0, sizeof(bob));
    memset(&carol, 0, sizeof(carol));
}
static void isolation(void) {
    reset();
    ChatPreferences prefs = {0};
    assert(!chat_core_register(&first, 1, 0, "guest", "Guest", notify, &alice, &prefs));
    assert(chat_core_join(&first, 1, 1, "alice", "Alice", notify, &alice));
    assert(chat_core_join(&second, 1, 2, "bob", "Bob", notify,
                          &bob)); /* same connection ID, different core */
    assert(!chat_core_register(&first, 1, 2, "bob", "Bob", notify, &bob, &prefs));
    alice.count = bob.count = 0;
    assert(chat_core_say(&first, 1, "only first", 1000) == 1);
    assert(alice.count == 1 && bob.count == 0);
    assert(chat_core_say(&second, 1, "only second", 1000) == 1);
    assert(bob.count == 1 && alice.count == 1);
    assert(chat_core_say(&first, 1, "fast", 1100) == -1);
    chat_core_disconnect(&first, 1);
    assert(!chat_core_say(&first, 1, "stale", 2000));
    assert(chat_core_say(&second, 1, "still online", 2000) == 1);
    chat_core_disconnect(&second, 1);
    assert(!first.history_count && !second.history_count);
}
static void persistence(void) {
    reset();
    Store store = {0};
    store.enabled = 1;
    first.persistence = (ChatPersistence){&store, save, enabled};
    assert(chat_core_join(&first, 1, 1, "alice", "Alice", notify, &alice));
    store.observe = &alice;
    store.before = alice.count;
    store.fail = 1;
    unsigned count = first.history_count;
    assert(chat_core_say(&first, 1, "not committed", 1000) == -4);
    assert(first.history_count == count && alice.count == store.before && store.writes == 1);
    assert(chat_core_say(&first, 1, "rate still applies", 1100) == -1);
    store.fail = 0;
    assert(chat_core_say(&first, 1, "committed", 1500) == 1);
    assert(store.writes == 2 && !strcmp(store.last.text, "committed"));
    assert(alice.count == store.before + 1);
    chat_core_leave(&first, 1);
    assert(first.history_count == 1 && first.history[0].kind == 'S');
    assert(chat_core_restore_public(&second, &store.last));
    assert(!bob.count);
    assert(chat_core_join(&second, 2, 2, "bob", "Bob", notify, &bob));
    assert(bob.count == 2 && bob.events[0].replay && bob.events[0].connection == 0);
    assert(!strcmp(bob.events[0].text, "committed"));
    ChatEvent invalid = store.last;
    invalid.kind = 'I';
    assert(!chat_core_restore_public(&second, &invalid));
    invalid.kind = 'O';
    assert(!chat_core_restore_public(&second, &invalid));
    invalid.kind = 'S';
    invalid.user = 0;
    assert(!chat_core_restore_public(&second, &invalid));
    invalid.user = 1;
    strcpy(invalid.text, "\033bad");
    assert(!chat_core_restore_public(&second, &invalid));
    invalid = store.last;
    memset(invalid.name, 'x', sizeof(invalid.name));
    assert(!chat_core_restore_public(&second, &invalid));
    chat_core_leave(&second, 2);
    assert(!second.history_count);
    memset(&second, 0, sizeof(second));
    for (unsigned i = 0; i < CHAT_HISTORY + 5; i++) {
        ChatEvent event = store.last;
        snprintf(event.text, sizeof(event.text), "%u", i);
        assert(chat_core_restore_public(&second, &event));
    }
    assert(second.history_count == CHAT_HISTORY && !strcmp(second.history[0].text, "5"));
}
static void privacy_and_preferences(void) {
    reset();
    ChatPreferences prefs = {0};
    Store store = {0};
    first.persistence = (ChatPersistence){&store, save, enabled};
    assert(chat_core_register(&first, 1, 1, "alice", "Alice", notify, &alice, &prefs));
    assert(chat_core_register(&first, 2, 2, "bob", "Bob", notify, &bob, &prefs));
    assert(chat_core_register(&first, 3, 2, "bob", "Bob2", notify, &carol, &prefs));
    assert(chat_core_private(&first, 1, 2, "private", 1000) == 1);
    assert(alice.count == 1 && bob.count == 1 && !carol.count && !store.writes &&
           !first.history_count);
    assert(alice.events[0].kind == 'O' && bob.events[0].kind == 'I');
    prefs.revision = 2;
    prefs.deny = 1;
    chat_core_apply_preferences(&first, 2, &prefs);
    assert(chat_core_private(&first, 1, 2, "denied", 2000) == -3);
    assert(chat_core_private(&first, 1, 3, "all connections", 2000) == -3);
    ChatPreferences stale = {0};
    stale.revision = 1;
    chat_core_apply_preferences(&first, 2, &stale);
    assert(chat_core_private(&first, 1, 2, "stale", 2000) == -3);
    prefs.revision = 3;
    prefs.deny = 0;
    chat_core_apply_preferences(&first, 2, &prefs);
    assert(chat_core_mute(&first, 2, "alice", 1));
    assert(chat_core_private(&first, 1, 2, "muted", 2000) == -3);
    assert(chat_core_mute(&first, 2, "alice", 0));
    bob.reject = 1;
    assert(chat_core_private(&first, 1, 2, "busy", 2000) == -2);
    assert(alice.count == 1);
    bob.reject = 0;
    assert(chat_core_private(&first, 1, 2, "retry without rate penalty", 2000) == 1);
    assert(chat_core_private(&first, 1, 2, "rate", 2100) == -1);
    assert(chat_core_join_config(&first, 1, 1, "alice", "Alice", notify, &alice, &prefs));
    assert(chat_core_say(&first, 1, "public shares rate", 2200) == -1);
    assert(chat_core_say(&first, 1, "public", 2500) == 1);
    assert(store.writes == 1);
    assert(chat_core_private(&first, 1, 2, "private shares rate", 2600) == -1);
    assert(chat_core_private(&first, 2, 1, "independent sender", 2600) == 1);
    for (unsigned i = 0; i < first.history_count; i++) {
        assert(first.history[i].kind != 'I' && first.history[i].kind != 'O');
    }
    chat_core_leave(&first, 1);
    assert(chat_core_target(&first, 1, 2)); /* outside room still registered */
    chat_core_disconnect(&first, 2);
    assert(!chat_core_target(&first, 1, 2));
    assert(chat_core_private(&first, 1, 2, "gone", 3000) == -2);
}
static void presence_and_call(void) {
    reset();
    ChatPreferences prefs = {0};
    assert(chat_core_register(&first, 1, 1, "alice", "Alice", notify, &alice, &prefs));
    assert(chat_core_register(&first, 2, 2, "bob", "Bob", notify, &bob, &prefs));
    assert(chat_core_register(&first, 3, 3, "carol", "Carol", notify, &carol, &prefs));
    chat_core_admin(&first, 2, 1);
    chat_core_admin(&first, 3, 1);
    carol.reject = 1;
    assert(chat_core_call(&first, 1, "help", 1000) == 1);
    assert(!alice.count && bob.count == 1 && !carol.count && bob.events[0].kind == 'C');
    assert(chat_core_call(&first, 1, "too soon", 30999) == -1);
    assert(chat_core_call(&first, 1, "ready", 31000) == 1);
    assert(!chat_core_memo(&first, 1, "\033bad"));
    assert(chat_core_memo(&first, 1, "接続者メモ"));
    chat_core_online(&first, 1);
    assert(alice.count == 4 && alice.events[3].kind == 'E');
    assert(!strcmp(alice.events[0].text, "接続者メモ"));
    alice.count = 0;
    chat_core_who(&first, 1);
    assert(alice.count == 1 && alice.events[0].kind == 'E');
    alice.count = 0;
    chat_core_disconnect(&first, 2);
    assert(alice.count == 1 && alice.events[0].kind == 'X');
}
static void presence_snapshots(void) {
    reset();
    ChatPreferences prefs = {0};
    assert(chat_core_join(&first, 7, 1, "alice", "Alice", notify, &alice));
    assert(chat_core_register(&first, 9, 2, "bob", "Bob", notify, &bob, &prefs));
    assert(chat_core_memo(&first, 9, "memo"));
    ChatPresence presence;
    assert(!chat_core_presence(&first, 7, 2, 0, &presence) && !presence.count);
    assert(!chat_core_presence(&first, 9, 2, 1, &presence) && !presence.count);
    assert(chat_core_presence(&first, 7, 1, 1, &presence) && presence.count == 1);
    assert(presence.rows[0].connection == 7 && !strcmp(presence.rows[0].login, "alice"));
    assert(chat_core_presence(&first, 7, 1, 0, &presence) && presence.count == 2);
    assert(!strcmp(presence.rows[1].memo, "memo"));
}

static void bound_telegram(void) {
    reset();
    ChatPreferences prefs = {0};
    assert(chat_core_register(&first, 1, 1, "alice", "Alice", notify, &alice, &prefs));
    assert(chat_core_register(&first, 2, 2, "bob", "Bob", notify, &bob, &prefs));
    ChatPresence peers;
    assert(chat_core_presence(&first, 1, 1, 0, &peers) && peers.count == 2);
    uint64_t old = peers.rows[1].generation;
    assert(old && peers.rows[1].accepts_telegram);
    assert(chat_core_target_generation(&first, 1, 2) == old);
    assert(chat_core_private_scoped(&first, 1, 2, 0, "missing destination", 1000) == -2);
    chat_core_disconnect(&first, 2);
    assert(chat_core_register(&first, 2, 3, "carol", "Carol", notify, &carol, &prefs));
    assert(chat_core_private_scoped(&first, 1, 2, old, "never deliver", 1000) == -2);
    assert(!carol.count);
    assert(chat_core_presence(&first, 1, 1, 0, &peers) && peers.rows[1].generation != old);
    uint64_t current = peers.rows[1].generation;
    assert(chat_core_receive(&first, 2, 0));
    assert(chat_core_presence(&first, 1, 1, 0, &peers) && !peers.rows[1].accepts_telegram);
    assert(chat_core_private_scoped(&first, 1, 2, current, "refused", 1000) == -3);
    assert(chat_core_receive(&first, 2, 1));
    assert(chat_core_private_scoped(&first, 1, 2, current, "deliver", 1000) == 1);
    assert(carol.count == 1 && !strcmp(carol.events[0].text, "deliver"));
}

static void text_boundaries(void) {
    static const char *const valid[] = {" ",
                                        "~",
                                        "\xc2\xa0",
                                        "\xdf\xbf",
                                        "\xe0\xa0\x80",
                                        "\xed\x9f\xbf",
                                        "\xee\x80\x80",
                                        "\xf0\x90\x80\x80",
                                        "\xf4\x8f\xbf\xbf",
                                        "a日本語"};
    static const char *const invalid[] = {"",
                                          "a\tb",
                                          "a\rb",
                                          "a\nb",
                                          "\x1f",
                                          "\x7f",
                                          "\xc2\x80",
                                          "\xc2\x9f",
                                          "\x80",
                                          "\xc0\xaf",
                                          "\xc1\xbf",
                                          "\xc2",
                                          "\xe0\x9f\xbf",
                                          "\xed\xa0\x80",
                                          "\xed\xbf\xbf",
                                          "\xef\xbf",
                                          "\xf0\x8f\xbf\xbf",
                                          "\xf0\x90\x80",
                                          "\xf4\x90\x80\x80",
                                          "\xf5\x80\x80\x80",
                                          "a\xe1\x80!",
                                          "\xf0\x90!\x80",
                                          "ok\x1b"};
    for (size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); i++) {
        assert(chat_core_text_valid(valid[i]));
    }
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        assert(!chat_core_text_valid(invalid[i]));
    }
    char text[CHAT_TEXT + 2];
    memset(text, 'a', sizeof(text));
    memcpy(text + CHAT_TEXT - 3, "語", 4);
    assert(chat_core_text_valid(text));
    text[CHAT_TEXT - 1] = 0;
    assert(!chat_core_text_valid(text));
    memcpy(text + CHAT_TEXT - 3, "語", 4);
    text[CHAT_TEXT] = 'b';
    text[CHAT_TEXT + 1] = 0;
    assert(!chat_core_text_valid(text));
}

/* Full selections allow an existing mute even after the target disconnects.
 * New local mutes use the first hole, independently of journal replay order. */
static void mute_capacity(void) {
    reset();
    ChatPreferences prefs = {0};
    assert(sizeof(prefs.muted) / sizeof(prefs.muted[0]) == 32);
    for (unsigned i = 0; i < 32; i++) {
        snprintf(prefs.muted[i], sizeof(prefs.muted[i]), "offline%u", i);
    }
    assert(chat_core_register(&first, 1, 1, "alice", "Alice", notify, &alice, &prefs));
    assert(chat_core_register(&first, 2, 2, "bob", "Bob", notify, &bob, &(ChatPreferences){0}));
    assert(!chat_core_mute(&first, 1, "bob", 1));
    assert(chat_core_mute(&first, 1, "offline31", 1));
    assert(chat_core_mute(&first, 1, "offline17", 0));
    assert(chat_core_mute(&first, 1, "offline0", 0));
    assert(!chat_core_mute(&first, 1, "offline0", 1));
    assert(!chat_core_mute(&first, 1, "alice", 1));
    assert(!chat_core_mute(&first, 1, "", 1));
    assert(chat_core_mute(&first, 1, "bob", 1));
    assert(chat_core_mute(&first, 1, "bob", 1));
    chat_core_settings(&first, 1);
    assert(alice.count == 33 && alice.events[0].kind == 'A');
    assert(alice.events[1].kind == 'M' && !strcmp(alice.events[1].login, "bob"));
    assert(!strcmp(alice.events[31].login, "offline31") && alice.events[32].kind == 'E');
    chat_core_disconnect(&first, 2);
    assert(chat_core_mute(&first, 1, "bob", 1));
    assert(chat_core_mute(&first, 1, "bob", 0));
    assert(chat_core_mute(&first, 1, "bob", 0));
    assert(!chat_core_mute(&first, 1, "bob", 1));
}

/* Registration inherits only newer settings. Applying an equal revision
 * explicitly refreshes all sessions, including locally edited preferences. */
static void mute_revisions(void) {
    reset();
    static ChatPresence peers;
    ChatPreferences prefs = {.revision = 4};
    strcpy(prefs.muted[31], "alice");
    assert(
        chat_core_register(&first, 1, 1, "alice", "Alice", notify, &alice, &(ChatPreferences){0}));
    assert(chat_core_register(&first, 2, 2, "bob", "Bob", notify, &bob, &prefs));
    prefs.muted[31][0] = 0;
    prefs.revision = 3;
    assert(chat_core_register(&first, 3, 2, "bob", "Bob", notify, &carol, &prefs));
    chat_core_apply_preferences(&first, 2, &prefs);
    assert(chat_core_presence(&first, 1, 1, 0, &peers) && peers.count == 3);
    assert(!peers.rows[1].accepts_telegram && !peers.rows[2].accepts_telegram);
    assert(chat_core_private(&first, 1, 3, "blocked", 1000) == -3);
    assert(chat_core_mute(&first, 3, "alice", 0));
    assert(chat_core_presence(&first, 1, 1, 0, &peers));
    assert(!peers.rows[1].accepts_telegram && peers.rows[2].accepts_telegram);
    prefs.revision = 4;
    chat_core_apply_preferences(&first, 2, &prefs);
    assert(chat_core_presence(&first, 1, 1, 0, &peers));
    assert(peers.rows[1].accepts_telegram && peers.rows[2].accepts_telegram);
    assert(chat_core_private(&first, 1, 2, "accepted", 1000) == 1);
    chat_core_disconnect(&first, 3);
    prefs.deny = 1;
    assert(chat_core_register(&first, 3, 2, "bob", "Bob", notify, &carol, &prefs));
    assert(chat_core_presence(&first, 1, 1, 0, &peers) && peers.count == 3);
    assert(peers.rows[1].accepts_telegram && !peers.rows[2].accepts_telegram);
    assert(chat_core_private(&first, 1, 3, "denied", 2000) == -3);
}

static void last_leave_and_replay(void) {
    reset();
    Store store = {.enabled = 1};
    first.persistence = (ChatPersistence){&store, save, enabled};
    ChatPreferences prefs = {0};
    assert(chat_core_register(&first, 3, 3, "carol", "Carol", notify, &carol, &prefs));
    assert(chat_core_join(&first, 1, 1, "alice", "Alice", notify, &alice));
    assert(chat_core_say(&first, 1, "first", 0) == 1);
    assert(chat_core_mute(&first, 3, "alice", 1));
    prefs.revision = 1;
    strcpy(prefs.muted[0], "alice");
    assert(chat_core_join_config(&first, 3, 3, "carol", "Carol", notify, &carol, &prefs));
    assert(carol.count == 2 && carol.events[0].kind == 'J' && carol.events[0].replay);
    assert(carol.events[1].kind == 'J' && !carol.events[1].replay);
    assert(chat_core_say(&first, 1, "second", 500) == 1 && carol.count == 2);
    chat_core_leave(&first, 1);
    assert(first.history_count == 5 && carol.count == 3 && carol.events[2].kind == 'L');
    assert(!chat_core_target(&first, 3, 1));
    chat_core_leave(&first, 3);
    assert(carol.count == 4 && carol.events[3].kind == 'L');
    assert(first.history_count == 2 && store.writes == 2);
    assert(!strcmp(first.history[0].text, "first") && !strcmp(first.history[1].text, "second"));
    for (unsigned i = first.history_count; i < CHAT_HISTORY; i++) {
        assert(!first.history[i].kind && !first.history[i].text[0]);
    }
    assert(chat_core_join(&first, 2, 2, "bob", "Bob", notify, &bob));
    assert(chat_core_target(&first, 2, 3));
    assert(bob.count == 3 && bob.events[0].replay && bob.events[1].replay);
    assert(!strcmp(bob.events[0].text, "first") && !strcmp(bob.events[1].text, "second"));
    store.enabled = 0;
    chat_core_disconnect(&first, 2);
    assert(!first.history_count && carol.count == 5 && carol.events[4].kind == 'L');
}

static void live_history_capacity(void) {
    reset();
    assert(chat_core_join(&first, 1, 1, "alice", "Alice", notify, &alice));
    for (unsigned i = 0; i < CHAT_HISTORY + 2; i++) {
        char text[32];
        snprintf(text, sizeof(text), "%u", i);
        assert(chat_core_say(&first, 1, text, 500u * i) == 1);
    }
    assert(first.history_count == CHAT_HISTORY && !strcmp(first.history[0].text, "2"));
    assert(chat_core_join(&first, 2, 2, "bob", "Bob", notify, &bob));
    assert(bob.count == CHAT_HISTORY + 1 && bob.events[CHAT_HISTORY].kind == 'J');
    for (unsigned i = 0; i < CHAT_HISTORY; i++) {
        char expected[32];
        snprintf(expected, sizeof(expected), "%u", i + 2);
        assert(bob.events[i].kind == 'S' && bob.events[i].replay);
        assert(!strcmp(bob.events[i].text, expected));
    }
}

static void delivery_precedence(void) {
    reset();
    assert(chat_core_join(&first, 1, 1, "alice", "Alice", notify, &alice));
    assert(chat_core_join(&first, 2, 2, "bob", "Bob", notify, &bob));
    uint64_t generation = chat_core_target_generation(&first, 1, 2);
    assert(generation);
    assert(chat_core_say(&first, 1, "public", 1000) == 1);
    assert(chat_core_receive(&first, 2, 0));
    assert(chat_core_private_scoped(&first, 1, 2, 0, "", 1001) == -2);
    assert(chat_core_private_scoped(&first, 1, 2, generation, "", 1001) == -3);
    assert(chat_core_receive(&first, 2, 1));
    assert(chat_core_private(&first, 1, 2, "", 1001) == 0);
    assert(chat_core_private(&first, 1, 2, "private", 1499) == -1);
    assert(chat_core_private(&first, 1, 2, "private", 1500) == 1);
    assert(chat_core_say(&first, 1, "public", 1999) == -1);
    assert(chat_core_say(&first, 1, "public", 2000) == 1);
    assert(chat_core_call(&first, 1, "no admin", 2000) == 0);
    assert(chat_core_call(&first, 1, "retry", 31999) == -1);
    assert(chat_core_call(&first, 1, "retry", 32000) == 0);
}

int main(void) {
    text_boundaries();
    mute_capacity();
    mute_revisions();
    last_leave_and_replay();
    live_history_capacity();
    delivery_precedence();
    bound_telegram();
    presence_snapshots();
    isolation();
    persistence();
    privacy_and_preferences();
    presence_and_call();
    puts(
        "PASS chat core: context isolation, durable-before-delivery, replay, private routing, preferences, presence, SYSOP cooldown");
    return 0;
}
