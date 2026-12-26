/* The member journal test supplies a temporary store with 160 named accounts. */
#include "members.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void check_snapshot(void) {
    ChatPreferences prefs;
    int deny;
    uint32_t revision;
    members_chat_preferences(1, &prefs);
    assert(prefs.revision == 38 && prefs.deny);
    assert(!strcmp(prefs.muted[31], "user160"));
    for (int id = 3; id <= 33; id++) {
        char name[33];
        snprintf(name, sizeof(name), "user%d", id);
        assert(!strcmp(prefs.muted[33 - id], name));
    }
    members_mail_notify(1, &deny, &revision);
    assert(deny && revision == 3);
    members_chat_preferences(161, &prefs);
    assert(!prefs.revision && !prefs.deny && !prefs.muted[31][0]);
    members_mail_notify(0, &deny, &revision);
    assert(!deny && !revision);
}

/* Changing a deny flag cannot free a mute slot or advance the other revision. */
static void check_reenabled(void) {
    ChatPreferences prefs;
    int deny;
    uint32_t revision;
    members_chat_preferences(1, &prefs);
    assert(!prefs.deny && prefs.revision == 39);
    assert(!strcmp(prefs.muted[31], "user160") && !strcmp(prefs.muted[0], "user33"));
    members_mail_notify(1, &deny, &revision);
    assert(!deny && revision == 4);
}

int main(int argc, char **argv) {
    assert(argc == 2 && members_open(argv[1]));
    ChatPreferences prefs;
    int deny;
    uint32_t revision;
    members_chat_preferences(1, &prefs);
    assert(prefs.revision == 3 && !prefs.deny);
    members_mail_notify(1, &deny, &revision);
    assert(!deny && revision == 2);
    assert(members_chat_update(1, CHAT_PREF_RECEIVE_ON, NULL) == 1);
    assert(members_set_mail_notify(1, 0));
    assert(!members_set_mail_notify(1, 2));
    assert(!members_chat_update(1, CHAT_PREF_MUTE, "user1"));
    assert(!members_chat_update(1, CHAT_PREF_MUTE, "User2"));
    assert(!members_chat_update(1, CHAT_PREF_MUTE, "user161"));
    for (int id = 2; id <= 33; id++) {
        char name[33];
        snprintf(name, sizeof(name), "user%d", id);
        assert(members_chat_update(1, CHAT_PREF_MUTE, name) == 1);
    }
    assert(!members_chat_update(1, CHAT_PREF_MUTE, "user160"));
    assert(members_chat_update(1, CHAT_PREF_MUTE, "user2") == 1);
    assert(members_chat_update(1, CHAT_PREF_UNMUTE, "user2") == 1);
    assert(members_chat_update(1, CHAT_PREF_UNMUTE, "user2") == 1);
    assert(members_chat_update(1, CHAT_PREF_MUTE, "user160") == 1);
    assert(members_chat_update(1, CHAT_PREF_RECEIVE_OFF, NULL) == 1);
    assert(members_set_mail_notify(1, 1));
    assert(members_set_mail_notify(1, 1));
    assert(members_chat_update(1, CHAT_PREF_RECEIVE_OFF, NULL) == 1);
    check_snapshot();
    members_close();
    assert(members_open(argv[1]));
    assert(members_chat_update(1, CHAT_PREF_MUTE, "user160") == 1);
    check_snapshot();
    assert(members_chat_update(1, CHAT_PREF_UNMUTE, "user2") == 1);
    assert(members_chat_update(1, CHAT_PREF_RECEIVE_ON, NULL) == 1);
    assert(members_chat_update(1, CHAT_PREF_RECEIVE_ON, NULL) == 1);
    assert(!members_chat_update(1, CHAT_PREF_MUTE, "user2"));
    members_mail_notify(1, &deny, &revision);
    assert(deny && revision == 3);
    assert(members_set_mail_notify(1, 0));
    assert(members_set_mail_notify(1, 0));
    check_reenabled();
    members_close();
    assert(members_open(argv[1]));
    check_reenabled();
    members_close();
    return 0;
}
