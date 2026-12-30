/** @file
 * @brief Translate display settings into session requests and immediate notices.
 * The runtime owns the converter. Only the worker commits member settings.
 */
#include "session_display.h"
#include "session.h"
#include <stdio.h>
#include <string.h>

DisplaySettingAction session_display_action(const char *value) {
    if (!strcmp(value, "LIST") || !strcmp(value, "list")) {
        return SETTING_LIST;
    }
    if (!strcmp(value, "SAVE") || !strcmp(value, "save")) {
        return SETTING_SAVE;
    }
    if (!strcmp(value, "RESET") || !strcmp(value, "reset")) {
        return SETTING_RESET;
    }
    return SETTING_VALUE;
}

int session_display_charset_save(Session *s, TerminalEncoding target, const DisplayMenuView *menu) {
    if (!s->core.user) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_CHARSET_LOGIN, menu);
        return 0;
    }
    BoardRequest request = {0};
    request.op = BOARD_SAVE_CHARSET;
    request.charset = target;
    if (session_submit(s, &request) != SESSION_OPERATION_ACCEPTED) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_UI_STORAGE, menu);
        return 0;
    }
    return 1;
}

/* ANSI suppression is local to this connection and never changes the saved theme. */
static int ansi_command(Session *s, const char *value) {
    int off = !strcmp(value, "ANSI OFF") || !strcmp(value, "ansi off");
    int restore = !strcmp(value, "ANSI RESET") || !strcmp(value, "ansi reset");
    if (!off && !restore && strcmp(value, "ANSI") && strcmp(value, "ansi")) {
        return 0;
    }
    if (off || restore) {
        s->connection.suppress_ansi = off;
    }
    DisplayScreen screen = s->connection.suppress_ansi ? DISPLAY_GUIDE_THEME_ANSI_OFF
                                                       : DISPLAY_GUIDE_THEME_ANSI_DEFAULT;
    session_display_menu_or_notice(s, screen, NULL);
    return 1;
}

static void save_theme(Session *s, DisplaySettingAction action) {
    if (!s->core.user) {
        if (!session_display_emit(s, DISPLAY_ERROR_LOGIN)) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_THEME_LOGIN, NULL);
        }
        return;
    }
    BoardRequest request = {0};
    request.op = BOARD_PREFERENCES;
    request.number = BOARD_PREF_SAVE_THEME;
    request.display_theme =
        action == SETTING_RESET ? DISPLAY_THEME_UNSET : s->connection.display_theme;
    if (session_submit(s, &request) != SESSION_OPERATION_ACCEPTED) {
        session_display_menu_or_notice(s, DISPLAY_THEME_SAVE_ERROR, NULL);
    }
}

int session_display_theme_command(Session *s, const char *value) {
    if (*s->connection.connector_token || !session_ui_command_ready(s) ||
        !session_ui_snapshot(s).menu) {
        return 0;
    }
    if (ansi_command(s, value)) {
        return 1;
    }
    DisplaySettingAction action = session_display_action(value);
    if (action == SETTING_SAVE || action == SETTING_RESET) {
        save_theme(s, action);
        return 1;
    }
    DisplayScreen screen = DISPLAY_THEME_SELECTED;
    DisplayTheme theme;
    if (action == SETTING_LIST) {
        screen = DISPLAY_THEME_LIST;
    } else if (*value) {
        if (display_theme_parse(value, &theme)) {
            s->connection.display_theme = theme;
        } else {
            screen = DISPLAY_THEME_ERROR;
        }
    }
    session_display_menu_or_notice(s, screen, NULL);
    return 1;
}

static void save_language(Session *s, Language legacy) {
    if (!s->core.user) {
        session_display_menu_or_notice(s, DISPLAY_LANGUAGE_LOGIN, NULL);
        return;
    }
    BoardRequest request = {0};
    request.op = BOARD_PREFERENCES;
    request.number = BOARD_PREF_LANGUAGE_SAVE;
    snprintf(request.title, sizeof(request.title), "%s", session_display_language(s, legacy));
    if (session_submit(s, &request) != SESSION_OPERATION_ACCEPTED) {
        session_display_menu_or_notice(s, DISPLAY_LANGUAGE_SAVE_ERROR, NULL);
    }
}

LanguageCommandResult session_display_language_command(Session *s, const char *arg,
                                                       Language *legacy) {
    if (!arg) {
        return LANGUAGE_SELECTED;
    }
    if (session_ui_snapshot(s).menu) {
        DisplaySettingAction action = session_display_action(arg);
        if (action == SETTING_LIST) {
            session_display_language_list(s);
            return LANGUAGE_HANDLED;
        }
        if (action == SETTING_SAVE) {
            save_language(s, *legacy);
            return LANGUAGE_HANDLED;
        }
    }
    return session_display_choose_language(s, arg, legacy) ? LANGUAGE_SELECTED : LANGUAGE_INVALID;
}
