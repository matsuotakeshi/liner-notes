#include "session_mmm_internal.h"
#include <string.h>

/* Page and editor prompts take precedence over the current question. */
int ktbbs_prompt(Session *s) {
    const KtbbsUi *k = ktbbs_view(s);
    const MmmUi *m = &k->shared;
    static const DisplayScreen questions[] = {
        [KT_ARTICLE_BOARD] = DISPLAY_KT_ARTICLE_BOARD,
        [KT_FILE_BOARD] = DISPLAY_KT_FILE_BOARD,
        [KT_LIST_START] = DISPLAY_KT_LIST_START,
        [KT_READ_START] = DISPLAY_KT_READ_START,
        [KT_READ_ID] = DISPLAY_KT_READ_ID,
        [KT_REPLY_ID] = DISPLAY_KT_REPLY_ID,
        [KT_SEARCH_KIND] = DISPLAY_KT_SEARCH_KIND,
        [KT_SEARCH_TEXT] = DISPLAY_KT_SEARCH_TEXT,
        [KT_NEWS_DATE] = DISPLAY_DIALOG_NEWS_DATE,
        [KT_MAIL_LIST] = DISPLAY_KT_MAIL_LIST,
        [KT_MAIL_TO] = DISPLAY_DIALOG_MAIL_TO,
        [KT_FILE_TEXT] = DISPLAY_KT_FILE_TEXT,
        [KT_FILE_ID] = DISPLAY_KT_FILE_ID,
        [KT_FILE_UPLOAD] = DISPLAY_KT_FILE_UPLOAD,
        [KT_TELEGRAM_TO] = DISPLAY_KT_TELEGRAM_TO,
        [KT_TELEGRAM_TEXT] = DISPLAY_DIALOG_TELEGRAM_TEXT,
        [KT_DELETE_ID] = DISPLAY_KT_DELETE_ID,
        [KT_DELETE_CONFIRM] = DISPLAY_WITHDRAW_CONFIRM,
        [KT_MAIL_DELETE_CONFIRM] = DISPLAY_KT_MAIL_DELETE_CONFIRM,
        [KT_FILE_NEWS] = DISPLAY_KT_FILE_NEWS,
    };
    DisplayScreen prompt;
    if (m->input == INPUT_KTBBS_CONFIRM) {
        prompt = DISPLAY_EDITOR_TITLE_CONFIRM;
    } else if (m->input == INPUT_BODY) {
        prompt = DISPLAY_EDITOR_BODY_PROMPT;
    } else if (m->input == INPUT_EDITOR) {
        prompt = DISPLAY_EDITOR_PROMPT;
    } else if (m->input != INPUT_NONE) {
        return 0;
    } else if (k->page.body) {
        prompt = DISPLAY_READER_MORE;
    } else if (k->question != KT_READY) {
        prompt = questions[k->question];
    } else if (m->screen == NEW_SCREEN && m->stream_paused) {
        prompt = DISPLAY_DIALOG_NEWS_CONTINUE;
    } else if (!s->core.user) {
        prompt = DISPLAY_ID_PROMPT;
    } else {
        mmm_area_prompt(s, m->screen);
        return 1;
    }
    session_display_menu_or_notice(s, prompt, NULL);
    return 1;
}

enum { KT_PANEL_ROWS = 48 };

typedef struct {
    SessionMenuGroup groups[16];
    SessionMenuItem items[KT_PANEL_ROWS * 2];
    size_t count;
    size_t used;
} KtbbsPanel;

/* Keys and labels borrow the rendered text until session_menu_groups returns. */
static int panel_item(KtbbsPanel *panel, const SessionMenuItem *item) {
    if (!item->key) {
        return 1;
    }
    if (!strcmp(item->key, "-")) {
        if (panel->count == sizeof(panel->groups) / sizeof(panel->groups[0])) {
            return 0;
        }
        panel->groups[panel->count++] =
            (SessionMenuGroup){item->en, item->ja, panel->items + panel->used, 0};
        return 1;
    }
    if (!panel->count || panel->used == sizeof(panel->items) / sizeof(panel->items[0])) {
        return 0;
    }
    panel->items[panel->used++] = *item;
    panel->groups[panel->count - 1].count++;
    return 1;
}

static void ktbbs_layout(Session *s, DisplayScreen screen) {
    char text[8192];
    char *title = NULL;
    SessionPanelRow rows[KT_PANEL_ROWS] = {0};
    KtbbsPanel panel = {0};
    size_t count = 0;
    const DisplayMenuView view = {.reading = {.children = mmm_view(s)->board_has_children}};
    if (!session_display_render_menu(s, screen, &view, 0, text, sizeof(text)) ||
        !session_menu_panel_rows(text, rows, &count, KT_PANEL_ROWS, &title)) {
        goto invalid;
    }
    /* Keep resource order even when the renderer reduces the column count. */
    for (size_t i = 0; i < count; i++) {
        if (!panel_item(&panel, &rows[i].items[0]) || !panel_item(&panel, &rows[i].items[1])) {
            goto invalid;
        }
    }
    if (panel.count) {
        session_menu_groups(s, title, title, panel.groups, panel.count);
        return;
    }
invalid:
    session_impl_queue_text(s, message_text(mmm_view(s)->language, MSG_MENU_UNAVAILABLE));
}

void ktbbs_menu(Session *s, int requested) {
    if (!s->core.user) {
        session_display_menu_or_notice(s, DISPLAY_SIGN_IN_MENU, NULL);
        return;
    }
    const KtbbsUi *k = ktbbs_view(s);
    if (mmm_custom_submenu(s, k->shared.screen)) {
        return;
    }
    switch (k->shared.screen) {
    case MAIN_SCREEN:
        if ((!k->expert || requested) && !mmm_custom_main(s)) {
            session_ui_menu_hint(s);
            mmm_extensions_hint(s);
            ktbbs_layout(s, DISPLAY_PANEL_KT_MAIN);
        }
        break;
    case NOTES_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_GUIDE_KT_BOARDS, NULL);
        break;
    case BOARD_SCREEN:
        ktbbs_layout(s, DISPLAY_PANEL_KT_BOARD);
        break;
    case INDEX_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_GUIDE_KT_INDEX, NULL);
        break;
    case OPEN_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_GUIDE_KT_READ, NULL);
        break;
    case MAIL_SCREEN:
        mmm_extensions_hint(s);
        session_display_menu_or_notice(s, DISPLAY_GUIDE_KT_MAIL, NULL);
        break;
    case FILER_SCREEN:
        mmm_extensions_hint(s);
        ktbbs_layout(s, DISPLAY_PANEL_KT_FILE);
        break;
    case CHAT_SCREEN:
        ktbbs_layout(s, DISPLAY_PANEL_KT_CHAT);
        session_display_menu_or_notice(s, DISPLAY_GUIDE_KT_CHAT, NULL);
        break;
    case TERM_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_GUIDE_KT_SETTINGS, NULL);
        break;
    case GAMES_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_GUIDE_KT_GAMES, NULL);
        break;
    case NEW_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_NEWS_MENU, NULL);
        break;
    case MANAGE_SCREEN:
    case TALK_SCREEN:
        mmm_service_menu(s);
        break;
    case KTBBS_ENTER_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_KT_ENTER_MENU, NULL);
        break;
    case KTBBS_EXT_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_EXTENSIONS_MENU, NULL);
        break;
    default:
        break;
    }
}

void ktbbs_help(Session *s, const char *topic) {
    (void)topic;
    ktbbs_menu(s, 1);
    session_display_menu_or_notice(s, DISPLAY_UI_HELP_DETAILS, NULL);
}
