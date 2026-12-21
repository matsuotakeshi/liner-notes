#include "chat_preference_protocol.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    static const struct {
        const char *line;
        ChatPreferenceAction action;
        size_t offset;
    } valid[] = {
        {"/MUTES", CHAT_PREF_QUERY, 0},
        {"/TALK ON", CHAT_PREF_RECEIVE_ON, 0},
        {"/TALK OFF", CHAT_PREF_RECEIVE_OFF, 0},
        {"/MUTE MixedCase", CHAT_PREF_MUTE, 6},
        {"/UNMUTE MixedCase", CHAT_PREF_UNMUTE, 8},
        {"/MUTE ", CHAT_PREF_MUTE, 6},
        {"/UNMUTE ", CHAT_PREF_UNMUTE, 8},
        {"/MUTE  user ", CHAT_PREF_MUTE, 6},
        {"/UNMUTE /TALK ON", CHAT_PREF_UNMUTE, 8},
    };
    for (size_t i = 0; i < sizeof(valid) / sizeof(*valid); i++) {
        const char *line = valid[i].line;
        ChatPreferenceCommand command = {CHAT_PREF_MUTE, "old"};
        assert(chat_preference_parse(line, NULL));
        assert(chat_preference_parse(line, &command));
        assert(command.action == valid[i].action);
        assert(command.login == (valid[i].offset ? line + valid[i].offset : NULL));
    }
    const char *invalid[] = {
        "",          "/TALK",        "/TALK 1",  "/TALK ON ", "/TALK OFF extra", "/MUTE", "/UNMUTE",
        "/MUTE\tid", "/MUTES extra", "/mute id", "/KICK id",  "/SAY /TALK OFF",  "//",    "/REPLY"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); i++) {
        ChatPreferenceCommand command = {CHAT_PREF_UNMUTE, "old"};
        assert(!chat_preference_parse(invalid[i], NULL));
        assert(!chat_preference_parse(invalid[i], &command));
        assert(command.action == CHAT_PREF_UNMUTE && !strcmp(command.login, "old"));
    }
    puts("PASS: chat preference recognition, exact arguments and talk routing");
    return 0;
}
