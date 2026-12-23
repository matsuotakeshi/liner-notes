#define _POSIX_C_SOURCE 200809L
#include "session_net_cock.h"
#include "date_display.h"
#include <string.h>

static void date_text(uint64_t stamp, char out[32]) {
    struct tm civil;
    if (!date_display_known(stamp, &civil) ||
        !strftime(out, 32, "%y/%m/%d %H:%M", &civil))
        strcpy(out, "--/--/-- --:--");
}

void net_cock_login_detail(Session *s, const OperationResult *r) {
    char before[32], now[32];
    date_text(s->core.previous_login, before);
    date_text(nc_view(s)->common.login_at, now);
    const MemberRights rights = {.level = r->member_level};
    const DisplayMenuView login = {.previous_login = before,
                                   .current_login = now,
                                   .rights = &rights,
                                   .unread_mail = r->mail_notice != 0};
    session_display_menu_or_notice(s, DISPLAY_NET_LOGIN_DETAIL, &login);
}

void net_cock_article_header(Session *s, const OperationContent *c) {
    char date[32];
    date_text(c->at, date);
    const DisplayListRow row = {.id = c->id,
                                .parent = c->parent,
                                .title = c->title,
                                .author = c->author,
                                .date = date,
                                .size = (uint32_t)c->size};
    const DisplayMenuView heading = {
        .row = &row,
        .reading = {.title = nc_view(s)->common.board_title, .parent = c->parent != 0}};
    session_display_wrapped_menu(s, DISPLAY_READER_HEADING, &heading);
}

void net_cock_article_list(Session *s, const ArticlePage *page) {
    DisplayListRow rows[DISPLAY_LIST_MAX];
    char dates[DISPLAY_LIST_MAX][32];
    int names = nc_view(s)->page == NC_LIST_NAMES;
    for (unsigned i = 0; i < page->count; i++) {
        const ArticleSummary *article = &page->rows[i];
        date_text(article->created, dates[i]);
        rows[i] = (DisplayListRow){.article = article,
                                   .date = dates[i],
                                   .author = names ? article->author : NULL};
    }
    char text[DISPLAY_OUTPUT_MAX];
    if (session_display_render_list(s, DISPLAY_ARTICLE_ROWS, (DisplayListView){.next = page->next},
                                    rows, page->count, 1, text, sizeof(text))) {
        session_menu_wrap(s, text);
    } else {
        session_display_unavailable(s);
    }
}

static DisplayScreen question_prompt(const Session *s, const NetCockUi *u) {
    switch (u->input) {
    case NC_TITLE_EDIT:
        return DISPLAY_EDIT_ARTICLE_TITLE;
    case NC_SUBSCRIPTION:
        return DISPLAY_NET_SUBSCRIBE_PROMPT;
    case NC_DELETE:
        return DISPLAY_DELETE_CONFIRM;
    case NC_PASSWORD_OLD:
        return DISPLAY_AUTH_PASSWORD_CURRENT;
    case NC_PASSWORD_NEW:
        return DISPLAY_AUTH_PASSWORD_NEW;
    case NC_PASSWORD_CONFIRM:
        return DISPLAY_AUTH_PASSWORD_CONFIRM;
    case NC_MAIL_TO:
        return DISPLAY_DIALOG_MAIL_TO;
    case NC_VAULT_UPLOAD:
        return DISPLAY_FILE_DESCRIPTION;
    default:
        break;
    }
    if (!s->core.user) {
        return DISPLAY_ID_PROMPT;
    }
    if (u->in_batch) {
        return DISPLAY_FILE_BATCH_PROMPT;
    }
    if (u->input == NC_BOARD_SELECT) {
        return DISPLAY_BOARD_SELECT_PROMPT;
    }
    /* The index uses the reader prompt in NET-COCK only. */
    MmmScreen area = u->common.screen == INDEX_SCREEN ? OPEN_SCREEN : u->common.screen;
    DisplayScreen fallback = u->mode ? DISPLAY_COMMAND_PROMPT : DISPLAY_MAIN_PROMPT;
    return mmm_service_prompt(area, fallback);
}

int net_cock_prompt(Session *s) {
    const NetCockUi *u = nc_view(s);
    const MmmUi *m = &u->common;
    DisplayScreen prompt;
    if (m->input == INPUT_TITLE) {
        prompt = DISPLAY_EDITOR_TITLE_PROMPT;
    } else if (m->input == INPUT_BODY) {
        prompt = DISPLAY_EDITOR_BODY_PROMPT;
    } else if (m->input == INPUT_EDITOR) {
        prompt = u->input == NC_BODY_EDIT ? DISPLAY_EDITOR_PROMPT : DISPLAY_EDITOR_CONFIRM_PROMPT;
    } else if (m->input != INPUT_NONE || m->screen == TALK_SCREEN) {
        return 0;
    } else if (u->restore_mode || u->continuous) {
        return 1;
    } else {
        prompt = question_prompt(s, u);
    }
    session_display_menu_or_notice(s, prompt, NULL);
    return 1;
}

static void command_help(Session *s) {
    session_display_menu_or_notice(s, DISPLAY_NET_COMMAND_HELP, NULL);
    mmm_extensions_hint(s);
    session_ui_menu_hint(s);
}

/* Use the same numbering as command input, including administrator entries. */
static void numbered_menu(Session *s, NetMenu menu) {
    static const DisplayScreen categories[] = {[NC_MAIN_MENU] = DISPLAY_MAIN_MENU,
                                               [NC_USER_MENU] = DISPLAY_SETTINGS_MENU,
                                               [NC_BOARD_MENU] = DISPLAY_NET_BOARDS_CATEGORY,
                                               [NC_MAIL_MENU] = DISPLAY_NET_MAIL_CATEGORY,
                                               [NC_CHAT_MENU] = DISPLAY_NET_CHAT_CATEGORY,
                                               [NC_REGISTER_MENU] =
                                                   DISPLAY_NET_REGISTRATION_CATEGORY};
    unsigned char numbers[NC_MESEDIT + 1] = {0};
    for (unsigned number = 1;; number++) {
        NetCommand command = net_cock_menu_command(menu, number, 1, s->core.admin);
        if (command == NC_UNKNOWN) {
            break;
        }
        numbers[command] = (unsigned char)number;
    }
    session_display_menu_or_notice(s, categories[menu], &(DisplayMenuView){.net_numbers = numbers});
    if (menu == NC_MAIN_MENU) {
        mmm_extensions_hint(s);
        session_ui_menu_hint(s);
    }
}

void net_cock_menu(Session *s, int requested) {
    const NetCockUi *u = nc_view(s);
    if (!s->core.user) {
        session_display_menu_or_notice(s, DISPLAY_SIGN_IN_MENU, NULL);
        return;
    }
    if (u->in_batch) {
        session_display_menu_or_notice(s, DISPLAY_FILE_BATCH_MENU, NULL);
        return;
    }
    if (u->input == NC_BOARD_SELECT || u->common.screen == NOTES_SCREEN) {
        const DisplayMenuView view = {.reading = {.parent = u->common.parent != 0,
                                                  .more = u->common.next != 0,
                                                  .children = u->common.listed_groups}};
        session_display_menu_or_notice(s, DISPLAY_BOARD_LIST, &view);
        return;
    }
    if (mmm_custom_submenu(s, u->common.screen)) {
        return;
    }
    switch (u->common.screen) {
    case MAIN_SCREEN:
        if (!u->mode) {
            numbered_menu(s, u->menu);
        } else if (requested) {
            command_help(s);
        }
        return;
    case OPEN_SCREEN:
    case INDEX_SCREEN:
        session_display_menu_or_notice(
            s, DISPLAY_READER_MENU,
            &(DisplayMenuView){.reading = {.children = u->common.board_has_children}});
        return;
    case MAIL_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_MAIL_MENU, NULL);
        return;
    case FILER_SCREEN:
    case CHAT_SCREEN:
    case GAMES_SCREEN:
    case MANAGE_SCREEN:
    case TALK_SCREEN:
        mmm_service_menu(s);
        return;
    default:
        return;
    }
}

void net_cock_write_menu(Session *s) {
    session_display_menu_or_notice(s, DISPLAY_EDITOR_CONFIRM, NULL);
}

void net_cock_batch_list(Session *s) {
    const DisplayMenuView view = {.row_count = nc_view(s)->common.files.count};
    session_display_menu_or_notice(s, DISPLAY_BATCH_STATUS, &view);
    mmm_batch_rows(s, DISPLAY_BATCH_STATUS_ROW, view.row_count, NULL);
    net_cock_menu(s, 1);
}

void net_cock_help(Session *s, const char *topic) {
    (void)topic;
    net_cock_menu(s, 1);
}
