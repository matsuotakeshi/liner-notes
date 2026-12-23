#include "session_vs.h"

void vs_news_order(Session *s) {
    session_display_menu_or_notice(s, DISPLAY_VS_NEWS_ORDER,
                                   &(DisplayMenuView){.reading = {.related = vs_view(s)->related}});
}

void vs_batch_list(Session *s) {
    const BatchSelection *files = &vs_view(s)->common.files;
    if (!files->count) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_VS_BATCH_EMPTY, NULL);
        return;
    }
    for (unsigned i = 0; i < files->count; i++) {
        const DisplayListRow row = {.id = files->ids[i], .transfer_done = files->done[i]};
        session_display_menu_or_notice(s, DISPLAY_VS_BATCH_FILE, &(DisplayMenuView){.row = &row});
    }
}

static void news_menu(Session *s) {
    const VsUi *u = vs_view(s);
    const DisplayMenuView view = {
        .reading = {.related = u->related,
                    .news_start = u->await_start,
                    .news_response = !u->await_start && u->current,
                    .news_previous = !u->await_start && u->news_previous,
                    .news_base = !u->await_start && u->related && u->root}};
    session_display_menu_or_notice(s, DISPLAY_VS_NEWS_MENU, &view);
    vs_news_order(s);
}

static void pointer_menu(Session *s) {
    const VsUi *u = vs_view(s);
    const DisplayMenuView view = {.reading = {.scope_board = u->position_board},
                                  .list = {.scan_subtree = u->common.screen == NOTES_SCREEN}};
    session_display_menu_or_notice(s, DISPLAY_VS_POINTER, &view);
}

static int prompt_menu(Session *s, VsInput input) {
    switch (input) {
    case VS_DIRECT_MENU:
        session_display_menu_or_notice(s, DISPLAY_VS_DIRECT_MENU, NULL);
        return 1;
    case VS_MODE_MENU:
    case VS_MODE_NEWS:
        session_display_menu_or_notice(
            s, input == VS_MODE_MENU ? DISPLAY_SETTINGS_MENU : DISPLAY_VS_BOARD_PREFS, NULL);
        vs_news_order(s);
        return 1;
    case VS_POINTER_MENU:
        pointer_menu(s);
        return 1;
    case VS_POINTER_DATE:
        session_display_menu_or_notice(s, DISPLAY_VS_POINTER_DATE, NULL);
        return 1;
    case VS_FINDER:
        session_display_menu_or_notice(s, DISPLAY_VS_FILE_FINDER, NULL);
        return 1;
    case VS_BATCH:
        session_display_menu_or_notice(s, DISPLAY_FILE_BATCH_MENU, NULL);
        return 1;
    default:
        return 0;
    }
}

/* Only a rendered submenu includes the extension hint. */
static void display_submenu(Session *s, DisplayScreen screen, const DisplayMenuView *view) {
    if (!mmm_display_submenu(s, screen, view)) {
        session_display_menu_or_notice(s, screen, view);
    }
}

void vs_menu(Session *s, int requested) {
    const VsUi *u = vs_view(s);
    const MmmUi *m = &u->common;
    if (m->input != INPUT_NONE || u->automatic) {
        return;
    }
    if (!s->core.user) {
        session_display_menu_or_notice(s, DISPLAY_DIALOG_VS_SIGN_IN, NULL);
        return;
    }
    if (u->quiet && !requested) {
        return;
    }
    if (prompt_menu(s, u->input)) {
        return;
    }
    if (m->screen != MAIL_SCREEN && m->screen != OPEN_SCREEN && mmm_custom_submenu(s, m->screen)) {
        return;
    }
    switch (m->screen) {
    case MAIN_SCREEN:
        if (!mmm_custom_main(s)) {
            session_display_menu_or_notice(s, DISPLAY_MAIN_MENU, NULL);
        }
        vs_news_order(s);
        break;
    case NOTES_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_BOARD_LIST, NULL);
        break;
    case BOARD_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_BOARD_MENU, NULL);
        break;
    case OPEN_SCREEN:
        display_submenu(
            s, DISPLAY_READER_MENU,
            &(DisplayMenuView){
                .reading = {.body = 1, .related = u->read_related, .title = m->board_title}});
        break;
    case NEW_SCREEN:
        news_menu(s);
        break;
    case MAIL_SCREEN:
        display_submenu(s, DISPLAY_MAIL_MENU, &(DisplayMenuView){.mail_reading = u->mail_reading});
        break;
    case FILER_SCREEN:
    case CHAT_SCREEN:
    case MANAGE_SCREEN:
    case GAMES_SCREEN:
    case TALK_SCREEN:
        mmm_service_menu(s);
        break;
    default:
        break;
    }
}

void vs_help(Session *s, const char *topic) {
    const VsUi *u = vs_view(s);
    (void)topic;
    vs_menu(s, 1);
    if (!s->core.user || u->automatic || u->common.input != INPUT_NONE) {
        return;
    }
    if (u->input == VS_DIRECT_MENU) {
        session_display_emit(s, DISPLAY_VS_DIRECT_HELP);
    }
    if (u->input == VS_DIRECT_MENU || u->common.screen == OPEN_SCREEN ||
        u->common.screen == MAIN_SCREEN) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_VS_JUMP_HELP, NULL);
    }
    if (u->input == VS_IDLE && u->common.screen == MAIN_SCREEN) {
        session_display_menu_or_notice(s, DISPLAY_UI_HELP_DETAILS, NULL);
    }
}

int vs_prompt(Session *s) {
    const VsUi *u = vs_view(s);
    const MmmUi *m = &u->common;
    if (m->input == INPUT_EDITOR) {
        const int confirm = u->input == VS_EDITOR_MENU;
        session_display_menu_or_notice(
            s, confirm ? DISPLAY_EDITOR_CONFIRM_PROMPT : DISPLAY_EDITOR_PROMPT, NULL);
        return 1;
    }
    if (m->input != INPUT_NONE || m->screen == TALK_SCREEN) {
        return 0;
    }
    if (u->restore_mode || u->automatic) {
        return 1;
    }
    if (!s->core.user) {
        session_display_menu_or_notice(s, DISPLAY_ID_PROMPT, NULL);
        return 1;
    }
    static const DisplayScreen input[] = {[VS_DIRECT_MENU] = DISPLAY_VS_DIRECT_PROMPT,
                                          [VS_POST_BOARD] = DISPLAY_VS_POST_BOARD_PROMPT,
                                          [VS_POST_PARENT] = DISPLAY_VS_POST_PARENT_PROMPT,
                                          [VS_READ_START] = DISPLAY_READ_START_PROMPT,
                                          [VS_MODE_MENU] = DISPLAY_VS_USER_PROMPT,
                                          [VS_MODE_NEWS] = DISPLAY_VS_PREFERENCES_PROMPT,
                                          [VS_POINTER_MENU] = DISPLAY_VS_POINTER_PROMPT,
                                          [VS_POINTER_DATE] = DISPLAY_VS_POINTER_DATE_PROMPT,
                                          [VS_WITHDRAW_CONFIRM] = DISPLAY_DELETE_CONFIRM,
                                          [VS_FINDER] = DISPLAY_VS_FINDER_PROMPT,
                                          [VS_BATCH] = DISPLAY_FILE_BATCH_PROMPT};
    if (u->input != VS_IDLE && u->input <= VS_BATCH && input[u->input]) {
        session_display_menu_or_notice(s, input[u->input], NULL);
        return 1;
    }
    DisplayScreen screen = mmm_service_prompt(m->screen, DISPLAY_MAIN_PROMPT);
    DisplayMenuView view = {0};
    switch (m->screen) {
    case OPEN_SCREEN:
        view.reading.related = u->read_related;
        break;
    case NEW_SCREEN:
        screen = DISPLAY_VS_NEWS_PROMPT;
        view.reading.news_start = u->await_start;
        break;
    case NOTES_SCREEN:
        screen = DISPLAY_BOARD_SELECT_PROMPT;
        break;
    case BOARD_SCREEN:
        screen = DISPLAY_BOARD_AREA_PROMPT;
        break;
    default:
        break;
    }
    session_display_menu_or_notice(s, screen, &view);
    return 1;
}
