/* MASH menu selections and shortcuts. Shared MMM operations retain their
 * normal request and permission checks regardless of how they are selected. */
#include "session_mmm_internal.h"
#include "board_features.h"
#include <stdio.h>
#include <string.h>

int mash_menu_number(Session *s, uint32_t n) {
    const MmmUi *m = mmm_view(s);
    if (m->screen != MAIN_SCREEN && m->screen != MASH_OTHERS_SCREEN) {
        return 0;
    }
    const char *entry = mash_menu_command(m->screen == MASH_OTHERS_SCREEN, n);
    if (entry) {
        char line[24];
        snprintf(line, sizeof(line), "%s", entry);
        mmm_ui_shared_command(s, line);
    } else if (n == 11 && m->screen == MAIN_SCREEN) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MASH_SITE_MENU, NULL);
    } else {
        mmm_bad_service_command(s);
    }
    return 1;
}

static int mash_shortcut(Session *s, MashCommand shortcut) {
    MmmUi *m = mmm_state(s);
    switch (shortcut) {
    case MASH_BBS:
    case MASH_MAP:
        mmm_ui_root_boards(s);
        break;
    case MASH_SETUP:
        mmm_ui_open_setup(s);
        break;
    case MASH_MY_PROFILE:
        mmm_profile(s, "");
        break;
    case MASH_WHO:
    case MASH_CHAT:
        if (board_feature_enabled("chat")) {
            mmm_chat_control(s, shortcut == MASH_WHO ? MMM_CHAT_ONLINE : MMM_CHAT_JOIN);
        } else {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_CHAT_DISABLED, NULL);
        }
        break;
    case MASH_OTHERS:
        m->screen = MASH_OTHERS_SCREEN;
        mmm_menu(s, 1);
        break;
    case MASH_BYE:
        mmm_off(s, 0);
        break;
    case MASH_VERSION:
        session_display_version(s);
        break;
    case MASH_MANUAL:
        session_display_menu_or_notice(s, DISPLAY_DIALOG_MASH_NAVIGATION, NULL);
        break;
    case MASH_COMMANDS:
        session_display_menu_or_notice(s, DISPLAY_MASH_COMMAND_LIST, NULL);
        break;
    default:
        return 0;
    }
    return 1;
}

static void mash_usage(Session *s, MashCommand cmd) {
    static const DisplayScreen usage[] = {
        [MASH_BBS] = DISPLAY_GUIDE_USAGE_MASH_BBS,
        [MASH_SETUP] = DISPLAY_GUIDE_USAGE_MASH_SETUP,
        [MASH_PROFILES] = DISPLAY_GUIDE_USAGE_MASH_PROFILES,
        [MASH_MY_PROFILE] = DISPLAY_GUIDE_USAGE_MASH_MY_PROFILE,
        [MASH_WHO] = DISPLAY_GUIDE_USAGE_MASH_WHO,
        [MASH_MAP] = DISPLAY_GUIDE_USAGE_MASH_MAP,
        [MASH_MANUAL] = DISPLAY_GUIDE_USAGE_MASH_MANUAL,
        [MASH_COMMANDS] = DISPLAY_GUIDE_USAGE_MASH_COMMANDS,
        [MASH_OTHERS] = DISPLAY_GUIDE_USAGE_MASH_OTHERS,
        [MASH_NEWS] = DISPLAY_GUIDE_USAGE_MASH_NEWS,
        [MASH_SEQUENCER] = DISPLAY_GUIDE_USAGE_MASH_SEQUENCER,
        [MASH_BYE] = DISPLAY_GUIDE_USAGE_MASH_BYE,
        [MASH_WIRE] = DISPLAY_GUIDE_USAGE_MASH_WIRE,
        [MASH_SYSOP] = DISPLAY_GUIDE_USAGE_MASH_SYSOP,
        [MASH_VERSION] = DISPLAY_GUIDE_USAGE_MASH_VERSION,
        [MASH_CHAT] = DISPLAY_GUIDE_USAGE_MASH_CHAT,
    };
    session_display_menu_or_notice(s, usage[cmd], NULL);
}

static int mash_command(Session *s, const char *text) {
    MashInput input = mash_parse(text);
    if (input.command == MASH_UNKNOWN) {
        return 0;
    }
    const char *arg = input.argument;
    if (!strcmp(arg, "-?")) {
        mash_usage(s, input.command);
        return 1;
    }
    MmmUi *m = mmm_state(s);
    switch (input.command) {
    case MASH_PROFILES:
        if (*arg) {
            mmm_profile(s, arg);
        } else {
            m->screen = TERM_SCREEN;
            session_display_menu_or_notice(s, DISPLAY_GUIDE_MASH_PROFILE, NULL);
        }
        return 1;
    case MASH_NEWS: {
        MmmOpen news;
        if (mash_news_open(arg, &news)) {
            m->topics = 1;
            mmm_open_board(s, news);
            return 1;
        }
        break;
    }
    case MASH_SEQUENCER: {
        char sequence[MASH_SEQUENCE_BYTES + 1];
        if (mash_sequence_argument(arg, sequence)) {
            mmm_sequencer_command(s, sequence);
            return 1;
        }
        break;
    }
    case MASH_SYSOP:
        if (board_feature_enabled("chat")) {
            mmm_sysop_call(s, arg);
            return 1;
        }
        break;
    case MASH_WIRE:
        mmm_mash_wire(s, arg);
        return 1;
    default:
        if (!*arg) {
            return mash_shortcut(s, input.command);
        }
        break;
    }
    mmm_bad_service_command(s);
    return 1;
}

int mash_service_line(Session *s, const char *text) {
    switch (mmm_view(s)->screen) {
    case CHAT_SCREEN:
        if (!strcmp(text, "/w")) {
            mmm_chat_control(s, MMM_CHAT_ONLINE);
            return 1;
        }
        /* A leading space turns even a wire shortcut into ordinary chat text. */
        return (*text == '!' || *text == '$') && mash_command(s, text);
    case MAIN_SCREEN:
    case MASH_OTHERS_SCREEN:
    case NOTES_SCREEN:
    case BOARD_SCREEN:
        return mash_command(s, text);
    default:
        return 0;
    }
}
