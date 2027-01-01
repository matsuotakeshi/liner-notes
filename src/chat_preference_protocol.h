#ifndef LINER_CHAT_PREFERENCE_PROTOCOL_H
#define LINER_CHAT_PREFERENCE_PROTOCOL_H

/** @file
 * @brief Legacy chat preference syntax shared by session routing and worker decoding.
 */
#include "chat_preferences.h"
#include <string.h>

/** A decoded command borrows its target from the input line. */
typedef struct {
    /** Requested operation, including query for /MUTES. */
    ChatPreferenceAction action;
    const char *login; /**< NULL except for mute and unmute. */
} ChatPreferenceCommand;

/**
 * @brief Recognize a case-sensitive chat preference command without changing settings.
 * @param[in] line Non-NULL, NUL-terminated command line. The caller retains ownership.
 * @param[out] out Optional result. Pass NULL for routing only. Unchanged on mismatch.
 * @return One for a recognized command, zero otherwise.
 * @note Mute and unmute borrow the entire suffix after the first space, including
 * an empty target. Keep line alive while using the result. Member Core validates
 * the target. Recognition alone grants no permission.
 */
static inline int chat_preference_parse(const char *line, ChatPreferenceCommand *out) {
    static const char mute[] = "/MUTE ";
    static const char unmute[] = "/UNMUTE ";
    ChatPreferenceCommand command = {.action = CHAT_PREF_QUERY};
    if (!strcmp(line, "/TALK ON")) {
        command.action = CHAT_PREF_RECEIVE_ON;
    } else if (!strcmp(line, "/TALK OFF")) {
        command.action = CHAT_PREF_RECEIVE_OFF;
    } else if (!strncmp(line, mute, sizeof(mute) - 1)) {
        command.action = CHAT_PREF_MUTE;
        command.login = line + sizeof(mute) - 1;
    } else if (!strncmp(line, unmute, sizeof(unmute) - 1)) {
        command.action = CHAT_PREF_UNMUTE;
        command.login = line + sizeof(unmute) - 1;
    } else if (strcmp(line, "/MUTES")) {
        return 0;
    }
    if (out) {
        *out = command;
    }
    return 1;
}

#endif
