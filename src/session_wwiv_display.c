#define _POSIX_C_SOURCE 200809L
#include "session_wwiv.h"
#include "terminal_pager.h"
#include <stdio.h>
#include <string.h>

/* Rendering observes the adapter state. Command handling owns all transitions. */
static void location_prompt(Session *s, uint32_t number, const char *name, int pds) {
    char prefix[20];
    char value[81];
    snprintf(prefix, sizeof(prefix), pds ? "(%u)-(" : "[%u][", number);
    unsigned columns = terminal_dimensions(s->connection.columns, s->connection.rows).columns;
    size_t width = columns - strlen(prefix) - 4;
    size_t bytes = terminal_wrap_prefix(name, strlen(name), width);
    memcpy(value, name, bytes);
    value[bytes] = 0;
    const DisplayListRow row = {.id = number, .title = value};
    session_display_menu_or_notice(s, pds ? DISPLAY_VAULT_PROMPT : DISPLAY_MAIN_PROMPT,
                                   &(DisplayMenuView){.row = &row});
}

void wwiv_editor_menu(Session *s) {
    const DisplayMenuView view = {.editor_attachments = mmm_view(s)->mail_to != 0};
    session_display_menu_or_notice(s, DISPLAY_EDITOR_HELP, &view);
}

static void reading_menu(Session *s, const WwivUi *u) {
    const MmmUi *m = &u->common;
    const DisplayMenuView view = {.reading = {.title = m->board_title,
                                              .body = m->screen == OPEN_SCREEN,
                                              .touring = u->scan != WWIV_IDLE,
                                              .all_boards = u->scan == WWIV_SCAN_ALL}};
    DisplayScreen menu = m->screen == NEW_SCREEN     ? DISPLAY_NEWS_MENU
                         : m->screen == INDEX_SCREEN ? DISPLAY_ARTICLE_INDEX_MENU
                                                     : DISPLAY_READER_MENU;
    if (mmm_display_submenu(s, menu, &view)) {
        return;
    }
    /* Only the index may use the board menu before the reader fallback. */
    if (menu == DISPLAY_ARTICLE_INDEX_MENU && mmm_display_submenu(s, DISPLAY_BOARD_MENU, &view)) {
        return;
    }
    if (menu != DISPLAY_READER_MENU && mmm_display_submenu(s, DISPLAY_READER_MENU, &view)) {
        return;
    }
    session_display_menu_or_notice(s, DISPLAY_READER_MENU, &view);
}

static void main_menu(Session *s, const WwivUi *u, int requested) {
    if (!requested && u->quiet) {
        return;
    }
    session_display_menu_or_notice(s, DISPLAY_MAIN_MENU,
                                   &(DisplayMenuView){.title_emphasis = u->ansi});
    mmm_extensions_hint(s);
    session_ui_menu_hint(s);
    uint64_t limit = s->connection.session_limit_at;
    if (!limit) {
        return;
    }
    uint64_t now = s->core.now;
    unsigned seconds = now < limit ? (unsigned)((limit - now + 999) / 1000) : 0;
    char duration[32];
    snprintf(duration, sizeof(duration), "%02u:%02u:%02u", seconds / 3600, seconds / 60 % 60,
             seconds % 60);
    const DisplayListRow row = {.title = duration};
    session_display_menu_or_notice(s, DISPLAY_WWIV_TIME_LEFT, &(DisplayMenuView){.row = &row});
}

void wwiv_menu(Session *s, int requested) {
    const WwivUi *u = wwiv_view(s);
    const MmmUi *m = &u->common;
    if (!s->core.user) {
        session_display_menu_or_notice(s, DISPLAY_SIGN_IN_MENU, NULL);
        session_ui_menu_hint(s);
        return;
    }
    if (m->input == INPUT_BODY || m->input == INPUT_EDITOR) {
        wwiv_editor_menu(s);
        return;
    }
    switch (m->screen) {
    case FILER_SCREEN:
        wwiv_pds_menu(s);
        return;
    case OPEN_SCREEN:
    case INDEX_SCREEN:
    case NEW_SCREEN:
        reading_menu(s, u);
        return;
    case MAIL_SCREEN: {
        const DisplayMenuView view = {.mail_sent = u->mail_sent};
        if (!mmm_display_submenu(s, DISPLAY_MAIL_MENU, &view)) {
            session_display_menu_or_notice(s, DISPLAY_MAIL_MENU, &view);
            mmm_extensions_hint(s);
        }
        return;
    }
    default:
        break;
    }
    if (mmm_custom_submenu(s, m->screen)) {
        return;
    }
    switch (m->screen) {
    case TERM_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_SETTINGS_MENU, NULL);
        break;
    case GAMES_SCREEN:
    case MANAGE_SCREEN:
    case TALK_SCREEN:
    case CHAT_SCREEN:
        mmm_service_menu(s);
        break;
    default:
        main_menu(s, u, requested);
        break;
    }
}

void wwiv_help(Session *s, const char *topic) {
    (void)topic;
    wwiv_menu(s, 1);
}

static DisplayScreen question_prompt(const WwivUi *u) {
    switch (u->question) {
    case WWIV_SEARCH:
        return DISPLAY_READ_START_PROMPT;
    case WWIV_RECIPIENT:
        return DISPLAY_DIALOG_MAIL_TO;
    case WWIV_WITHDRAW:
    case WWIV_DELETE_MAIL:
    case WWIV_RETRACT_MAIL:
    case WWIV_FILE_DELETE:
        return DISPLAY_DELETE_CONFIRM;
    case WWIV_PROTOCOL:
        return DISPLAY_PROTOCOL_PROMPT;
    case WWIV_FILE_ID:
        return DISPLAY_FILE_ID_PROMPT;
    case WWIV_PAGE_MORE:
        return DISPLAY_READER_MORE;
    case WWIV_FILE_DATE:
        return DISPLAY_DIALOG_NEWS_DATE;
    case WWIV_NO_QUESTION:
        if (u->password == 'o') {
            return DISPLAY_AUTH_PASSWORD_CURRENT;
        }
        if (u->password == 'p') {
            return DISPLAY_AUTH_PASSWORD_NEW;
        }
        if (u->password) {
            return DISPLAY_AUTH_PASSWORD_CONFIRM;
        }
        break;
    }
    return DISPLAY_SCREEN_COUNT;
}

int wwiv_prompt(Session *s) {
    const WwivUi *u = wwiv_view(s);
    const MmmUi *m = &u->common;
    if (wwiv_receipt_pending(s)) {
        return 1;
    }
    DisplayScreen prompt = DISPLAY_SCREEN_COUNT;
    if (m->input == INPUT_EDITOR) {
        prompt = DISPLAY_EDITOR_PROMPT;
    } else if (m->input == INPUT_BODY) {
        prompt = DISPLAY_EDITOR_BODY_PROMPT;
    } else if (m->input != INPUT_NONE) {
        return 0;
    } else {
        prompt = question_prompt(u);
    }
    if (prompt != DISPLAY_SCREEN_COUNT) {
        session_display_menu_or_notice(s, prompt, NULL);
        return 1;
    }
    switch (m->screen) {
    case FILER_SCREEN:
        if (u->pds_batch) {
            session_display_menu_or_notice(s, DISPLAY_FILE_BATCH_PROMPT, NULL);
        } else {
            location_prompt(s, u->dir_selected, *u->dir_label ? u->dir_label : "/", 1);
        }
        return 1;
    case MAIL_SCREEN:
        session_display_menu_or_notice(
            s, DISPLAY_MAIL_PROMPT,
            &(DisplayMenuView){.mail_reading = u->mail_id && !u->mail_sent,
                               .mail_sent = u->mail_sent});
        return 1;
    case OPEN_SCREEN:
    case INDEX_SCREEN:
    case NEW_SCREEN:
        session_display_menu_or_notice(
            s, DISPLAY_READER_PROMPT,
            &(DisplayMenuView){.reading = {.touring = u->scan != WWIV_IDLE}});
        return 1;
    case MAIN_SCREEN:
    case BOARD_SCREEN:
    case NOTES_SCREEN:
        if (!s->core.user) {
            session_display_menu_or_notice(s, DISPLAY_ID_PROMPT, NULL);
        } else {
            location_prompt(s, s->core.board, *m->board_title ? m->board_title : "BBS", 0);
        }
        return 1;
    default:
        return 0;
    }
}
