/** @file
 * @brief Shared MMM-family commands and menu navigation.
 *
 * A profile selection can replace the active adapter. Do not keep a pointer
 * to its previous state across a command that handles the input.
 */
#include "session_mmm_internal.h"
#include "command_word.h"
#include "mmm_input.h"
#include "chat.h"
#include <string.h>

static void return_to_parent(Session *s) {
    MmmUi *m = mmm_state(s);
    m->row_count = 0;
    m->next = 0;
    if (m->screen == MASH_OTHERS_SCREEN) {
        m->screen = MAIN_SCREEN;
    } else if (m->screen == BOARD_SCREEN) {
        mmm_ui_boards(s, 0);
    } else if (mmm_pop_board_parent(m)) {
        mmm_ui_boards(s, 0);
    } else {
        m->screen = MAIN_SCREEN;
    }
}

void mmm_ui_choose_profile(Session *s, char *arg) {
    if (!*arg) {
        if (mmm_original_profile(s)) {
            session_ui_list_choices_with(s, mmm_ui_choice_panel);
        } else {
            session_ui_list_choices(s, 1);
        }
        return;
    }
    command_lowercase(arg);
    if (!strcmp(arg, "cancel")) {
        return;
    }
    int reset = !strcmp(arg, "reset");
    const char *name = reset ? NULL : session_ui_choice_name(s, arg);
    SessionUiChoice choice = session_ui_apply_choice(s, name, reset);
    if (choice == UI_CHOICE_SAVE_FAILED) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_UI_STORAGE, NULL);
    } else if (choice == UI_CHOICE_BUSY || choice == UI_CHOICE_UNAVAILABLE) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_UI_UNAVAILABLE, NULL);
    }
}

static void open_mail(Session *s) {
    MmmUi *m = mmm_state(s);
    m->screen = MAIL_SCREEN;
    m->service_next = 0;
    mmm_menu(s, 1);
    mmm_mail_list(s, MAIL_LIST_INBOX, 0);
}

void mmm_ui_open_setup(Session *s) {
    mmm_state(s)->screen = TERM_SCREEN;
    mmm_menu(s, 1);
    mmm_simple_operation(s, BOARD_PREFERENCES, 0, BOARD_PREF_LOAD, JOB_PREF);
}

static void number_menu(Session *s, uint32_t n) {
    MmmUi *m = mmm_state(s);
    if (!s->core.user) {
        return;
    }
    if (mmm_is_mash(s) && mash_menu_number(s, n)) {
        return;
    }
    if (m->screen == NOTES_SCREEN && n <= m->row_count) {
        m->action = OPEN_BOARD_MENU;
        mmm_ui_board(s, m->rows[n - 1]);
    } else if (m->screen == BOARD_SCREEN && n == 1) {
        mmm_index_page(s, 0);
    } else if (m->screen == BOARD_SCREEN && n == 2) {
        mmm_ui_prepare_post(s, 0);
    } else if (m->screen == BOARD_SCREEN && n == 3) {
        mmm_ui_subboards(s, s->core.board);
    } else {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MASH_NUMBER, NULL);
    }
}

/* Try the active dialect before shared services, then the general menu grammar. */
static int active_service_line(Session *s, char *text) {
    if (mmm_is_mash(s) && mash_service_line(s, text)) {
        return 1;
    }
    return mmm_view(s)->screen != MASH_OTHERS_SCREEN && mmm_service_line(s, text);
}

void mmm_command_usage(Session *s, MmmCommand cmd) {
    static const DisplayScreen usage[] = {
        [MMM_LOGIN] = DISPLAY_GUIDE_USAGE_MMM_LOGIN,
        [MMM_REGISTER] = DISPLAY_GUIDE_USAGE_MMM_REGISTER,
        [MMM_OFF] = DISPLAY_GUIDE_USAGE_MMM_OFF,
        [MMM_UI] = DISPLAY_GUIDE_USAGE_MMM_UI,
        [MMM_LOGOUT] = DISPLAY_GUIDE_USAGE_MMM_LOGOUT,
        [MMM_NOTES] = DISPLAY_GUIDE_USAGE_MMM_NOTES,
        [MMM_GO] = DISPLAY_GUIDE_USAGE_MMM_GO,
        [MMM_OPEN] = DISPLAY_GUIDE_USAGE_MMM_OPEN,
        [MMM_POST] = DISPLAY_GUIDE_USAGE_MMM_POST,
        [MMM_MAIL] = DISPLAY_GUIDE_USAGE_MMM_MAIL,
        [MMM_FILER] = DISPLAY_GUIDE_USAGE_MMM_FILER,
        [MMM_CHAT] = DISPLAY_GUIDE_USAGE_MMM_CHAT,
        [MMM_TERM] = DISPLAY_GUIDE_USAGE_MMM_TERM,
        [MMM_PROFILE] = DISPLAY_GUIDE_USAGE_MMM_PROFILE,
        [MMM_GAMES] = DISPLAY_GUIDE_USAGE_MMM_GAMES,
        [MMM_NEW] = DISPLAY_GUIDE_USAGE_MMM_NEW,
        [MMM_SEQUENCER] = DISPLAY_GUIDE_USAGE_MMM_SEQUENCER,
        [MMM_SCANLIST] = DISPLAY_GUIDE_USAGE_MMM_SCANLIST,
        [MMM_BOARDLABEL] = DISPLAY_GUIDE_USAGE_MMM_BOARDLABEL,
        [MMM_DRAFT] = DISPLAY_GUIDE_USAGE_MMM_DRAFT,
        [MMM_RETITLE] = DISPLAY_GUIDE_USAGE_MMM_RETITLE,
        [MMM_WITHDRAW] = DISPLAY_GUIDE_USAGE_MMM_WITHDRAW,
        [MMM_MANAGE] = DISPLAY_GUIDE_USAGE_MMM_MANAGE,
        [MMM_PFILE] = DISPLAY_GUIDE_USAGE_MMM_PFILE,
        [MMM_SIGNATURE] = DISPLAY_GUIDE_USAGE_MMM_SIGNATURE,
        [MMM_TALK] = DISPLAY_GUIDE_USAGE_MMM_TALK,
    };
    session_display_menu_or_notice(s, usage[cmd], NULL);
}

static int open_service(Session *s, MmmInput input) {
    MmmUi *m = mmm_state(s);
    switch (input.command) {
    case MMM_UI:
        mmm_ui_choose_profile(s, input.argument);
        break;
    case MMM_MAIL:
        open_mail(s);
        break;
    case MMM_FILER:
        mmm_ui_open_filer(s, input.argument);
        break;
    case MMM_CHAT:
        mmm_chat_control(s, MMM_CHAT_JOIN);
        break;
    case MMM_TERM:
        mmm_ui_open_setup(s);
        break;
    case MMM_PROFILE:
        mmm_profile(s, input.argument);
        break;
    case MMM_GAMES:
        mmm_games(s, 0);
        break;
    case MMM_MANAGE:
        if (s->core.admin || s->core.sigop) {
            m->screen = MANAGE_SCREEN;
            mmm_menu(s, 1);
        } else {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_MANAGE_DENIED, NULL);
        }
        break;
    case MMM_TALK:
        mmm_conference_enter(s, input.argument);
        break;
    case MMM_PFILE:
        mmm_pfile_command(s, input.argument);
        break;
    case MMM_SIGNATURE:
        mmm_signature_command(s, input.argument);
        break;
    default:
        return 0;
    }
    return 1;
}

static MmmInputMode command_mode(const Session *s) {
    if (!s->core.user) {
        return MMM_INPUT_GUEST;
    }
    if (mmm_view(s)->screen == MAIN_SCREEN && !mmm_is_mash(s)) {
        return MMM_INPUT_MAIN;
    }
    return MMM_INPUT_MEMBER;
}

/** Screen navigation consumes a selection before it can reach a service command. */
static int navigation_command(Session *s, MmmInput input) {
    MmmUi *m = mmm_state(s);
    switch (input.command) {
    case MMM_MENU:
        if (m->screen == NOTES_SCREEN) {
            mmm_ui_boards(s, 0);
        } else {
            mmm_menu(s, 1);
        }
        break;
    case MMM_HELP:
        mmm_shared_help(s, "");
        break;
    case MMM_HOME:
        m->screen = MAIN_SCREEN;
        mmm_reset_board_path(m);
        mmm_menu(s, 1);
        break;
    case MMM_UP:
        return_to_parent(s);
        break;
    case MMM_NUMBER:
        number_menu(s, input.number);
        break;
    default:
        return 0;
    }
    return 1;
}

/** Login, registration and sign-off share the same entry points across the MMM family. */
static int account_command(Session *s, MmmInput input) {
    switch (input.command) {
    case MMM_LOGIN:
    case MMM_REGISTER:
        if (s->core.user) {
            session_display_menu_or_notice(s, DISPLAY_DIALOG_LOG_OUT_FIRST, NULL);
            break;
        }
        if (input.command == MMM_LOGIN) {
            mmm_login_command(s, input.argument);
        } else {
            mmm_ui_auth_start(s, input.argument, AUTH_REGISTER);
        }
        break;
    case MMM_OFF:
        if (!*input.argument || !strcmp(input.argument, "-n")) {
            mmm_off(s, *input.argument != 0);
        } else {
            mmm_bad_service_command(s);
        }
        break;
    case MMM_LOGOUT:
        if (session_logout(s)) {
            mmm_menu(s, 1);
        }
        break;
    default:
        return 0;
    }
    return 1;
}

void mmm_ui_shared_command(Session *s, char *text) {
    MmmUi *m = mmm_state(s);
    if (s->core.user && active_service_line(s, text)) {
        return;
    }
    MmmInput input = mmm_parse(text, command_mode(s));
    if (input.usage && input.command > MMM_AMBIGUOUS) {
        mmm_command_usage(s, input.command);
        return;
    }
    if (s->core.user && m->screen == NOTES_SCREEN && (!strcmp(text, "L") || !strcmp(text, "l"))) {
        if (m->next) {
            mmm_ui_boards(s, m->next);
        } else {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_BOARD_END, NULL);
        }
        return;
    }
    if (input.command == MMM_AMBIGUOUS) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_COMMAND_AMBIGUOUS, NULL);
        return;
    }
    if (navigation_command(s, input) || account_command(s, input) || open_service(s, input) ||
        mmm_notes_command(s, input)) {
        return;
    }
    if (!s->core.user) {
        mmm_menu(s, 1);
    } else {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_COMMAND_UNKNOWN, NULL);
    }
}

int mmm_direct_extension(Session *s, const char *key, char *argument, char *line) {
    if (!strcmp(key, "UI")) {
        mmm_ui_choose_profile(s, argument);
    } else if (!strcmp(key, "DRAFT")) {
        mmm_ui_note_draft_command(s, argument);
    } else if (!strcmp(key, "LOGOUT") || !strcmp(key, "TALK")) {
        /* Let the active service parse the original line, including its separators. */
        mmm_ui_shared_command(s, line);
    } else {
        return 0;
    }
    return 1;
}
