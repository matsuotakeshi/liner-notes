#define _POSIX_C_SOURCE 200809L
#include "session_wani_bbs.h"
#include "wani_bbs_input.h"
#include "date_display.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

void wani_date(uint64_t timestamp, char date[21]) {
    strcpy(date, "--");
    struct tm civil;
    if (date_display_known(timestamp, &civil)) {
        strftime(date, 21, "%Y-%m-%d %H:%M", &civil);
    }
}

void wani_article_list(Session *s, const ArticlePage *page, int continuation) {
    const WaniUi *u = wani_view(s);
    const MmmUi *m = &u->common;
    DisplayListView list = {.parent = u->view == WANI_PAGES ? u->root : 0,
                            .next = m->next,
                            .unread_only = u->unread,
                            .flat = u->mode == WANI_VIEW_FLAT};
    if (u->read_first) {
        list.continuation = continuation;
        const DisplayMenuView heading = {.list = list, .row_count = u->row_count};
        session_display_menu_or_notice(s, DISPLAY_ARTICLE_LIST_HEADING, &heading);
        return;
    }
    DisplayListRow rows[DISPLAY_LIST_MAX];
    char dates[DISPLAY_LIST_MAX][21];
    for (unsigned i = 0; i < u->row_count; i++) {
        const ArticleSummary *article = &page->rows[i];
        wani_date(article->created, dates[i]);
        rows[i] = (DisplayListRow){.article = article,
                                   .number = u->page_ordinal + i,
                                   .author = article->author,
                                   .date = dates[i]};
    }
    if (!session_display_emit_list(s, DISPLAY_ARTICLE_ROWS, list, rows, u->row_count)) {
        session_impl_queue_text(s, message_text(m->language, MSG_MENU_UNAVAILABLE));
    }
}

void wani_article_header(Session *s, const OperationContent *entry) {
    const WaniUi *u = wani_view(s);
    char date[21];
    wani_date(entry->at, date);
    DisplayListRow row = {
        .id = entry->id, .title = entry->title, .author = entry->author, .date = date};
    DisplayMenuView view = {
        .row = &row,
        .reading = {.flat = u->mode == WANI_VIEW_FLAT, .pages = entry->id != entry->root},
        .list = {.parent = entry->root}};
    session_display_menu_or_notice(s, DISPLAY_READER_HEADING, &view);
}

void wani_reply_heading(Session *s) {
    const WaniUi *u = wani_view(s);
    const DisplayListRow suggested = {.title = u->reply_title};
    const DisplayMenuView menu = {.row = &suggested,
                                  .reading = {.flat = u->mode == WANI_VIEW_FLAT}};
    session_display_menu_or_notice(s, DISPLAY_WANI_REPLY_TITLE, &menu);
}

static void directory_prompt(Session *s, const WaniUi *u) {
    const MmmUi *m = &u->common;
    char path[128];
    static const char *const paths[] = {[NOTES_SCREEN] = "/board",
                                        [FILER_SCREEN] = "/pool",
                                        [GAMES_SCREEN] = "/game",
                                        [TERM_SCREEN] = "/system",
                                        [MANAGE_SCREEN] = "/system/manage",
                                        [MAIL_SCREEN] = "/system/mail",
                                        [CHAT_SCREEN] = "/chat"};
    int board = m->screen == BOARD_SCREEN || m->screen == INDEX_SCREEN || m->screen == OPEN_SCREEN;
    const char *directory =
        (unsigned)m->screen < sizeof(paths) / sizeof(*paths) ? paths[m->screen] : NULL;
    if (board) {
        snprintf(path, sizeof(path), "/board/%u", s->core.board);
        directory = path;
    } else if (m->screen == FILER_SCREEN && *m->file_path) {
        snprintf(path, sizeof(path), "/pool/%s", m->file_path);
        directory = path;
    }
    DisplayMenuView menu = {.directory_path = directory ? directory : "/",
                            .directory_index = board && u->view == WANI_INDEX,
                            .reading = {.body = board && u->view == WANI_ARTICLE,
                                        .pages = board && u->view == WANI_PAGES}};
    session_display_menu_or_notice(s, DISPLAY_WANI_DIRECTORY_PROMPT, &menu);
}

int wani_prompt(Session *s) {
    const WaniUi *u = wani_view(s);
    const MmmUi *m = &u->common;
    DisplayScreen prompt;
    if (m->input == INPUT_EDITOR) {
        prompt = u->editor_cancel ? DISPLAY_EDITOR_CANCEL_PROMPT : DISPLAY_EDITOR_PROMPT;
    } else if (m->input != INPUT_NONE || m->screen == TALK_SCREEN) {
        return 0;
    } else if (!s->core.user) {
        prompt = DISPLAY_ID_PROMPT;
    } else if (u->password_step) {
        static const DisplayScreen prompts[] = {DISPLAY_AUTH_PASSWORD_CURRENT,
                                                DISPLAY_AUTH_PASSWORD_NEW,
                                                DISPLAY_AUTH_PASSWORD_CONFIRM};
        prompt = prompts[u->password_step - 1];
    } else if (u->topic_step) {
        prompt = u->topic_step == WANI_TOPIC_POST_TEXT ? DISPLAY_WANI_TOPIC_TEXT
                                                       : DISPLAY_WANI_TOPIC_NUMBER;
    } else {
        directory_prompt(s, u);
        return 1;
    }
    session_display_menu_or_notice(s, prompt, NULL);
    return 1;
}

static void wani_scan_help(Session *s) {
    session_display_menu_or_notice(s, DISPLAY_WANI_TRAVERSAL_HELP, NULL);
}

void wani_topic_help(Session *s) {
    session_display_menu_or_notice(s, DISPLAY_WANI_TOPIC_HELP,
                                   &(DisplayMenuView){.list = {.next = wani_view(s)->topic.next}});
}

static void service_menu(Session *s, DisplayScreen screen, const MmmUi *m, uint32_t parent) {
    const DisplayMenuView menu = {.reading = {.title = m->board_title,
                                              .children = m->board_has_children,
                                              .more = m->next != 0,
                                              .parent = parent != 0}};
    session_display_menu_or_notice(s, screen, &menu);
    mmm_extensions_hint(s);
}

void wani_menu(Session *s, int requested) {
    (void)requested;
    const WaniUi *u = wani_view(s);
    if (!s->core.user) {
        session_display_menu_or_notice(s, DISPLAY_SIGN_IN_MENU, NULL);
        return;
    }
    MmmScreen screen = u->common.screen;
    switch (screen) {
    case MAIN_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_MAIN_MENU, NULL);
        mmm_extensions_hint(s);
        session_ui_menu_hint(s);
        break;
    case NOTES_SCREEN:
        service_menu(s, DISPLAY_BOARD_LIST, &u->common, u->common.parent);
        break;
    case BOARD_SCREEN:
    case INDEX_SCREEN:
    case OPEN_SCREEN: {
        DisplayMenuView view = {.reading = {.title = u->common.board_title,
                                            .children = u->common.board_has_children,
                                            .more = u->common.next != 0,
                                            .parent = u->parent != 0,
                                            .flat = u->mode == WANI_VIEW_FLAT,
                                            .body = u->view == WANI_ARTICLE,
                                            .pages = u->view == WANI_PAGES,
                                            .touring = u->traversal}};
        DisplayScreen menu = screen == OPEN_SCREEN    ? DISPLAY_READER_MENU
                             : screen == INDEX_SCREEN ? DISPLAY_ARTICLE_INDEX_MENU
                                                      : DISPLAY_BOARD_MENU;
        if (mmm_display_submenu(s, menu, &view) ||
            (menu != DISPLAY_BOARD_MENU && mmm_display_submenu(s, DISPLAY_BOARD_MENU, &view))) {
            return;
        }
        session_display_menu_or_notice(s, DISPLAY_BOARD_MENU, &view);
        break;
    }
    case FILER_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_FILES_MENU,
                                       &(DisplayMenuView){.file_path = u->common.file_path});
        mmm_extensions_hint(s);
        break;
    case MAIL_SCREEN:
    case TERM_SCREEN:
    case CHAT_SCREEN:
    case GAMES_SCREEN: {
        static const DisplayScreen menus[] = {[MAIL_SCREEN] = DISPLAY_MAIL_MENU,
                                              [TERM_SCREEN] = DISPLAY_SETTINGS_MENU,
                                              [CHAT_SCREEN] = DISPLAY_CHAT_MENU,
                                              [GAMES_SCREEN] = DISPLAY_GAMES_MENU};
        service_menu(s, menus[screen], &u->common, u->common.note_parent);
        break;
    }
    case MANAGE_SCREEN:
        wani_manage_menu(s);
        break;
    case TALK_SCREEN:
        if (!mmm_custom_submenu(s, screen)) {
            mmm_conference_menu(s);
        }
        break;
    case NEW_SCREEN:
    case MASH_OTHERS_SCREEN:
        mmm_custom_submenu(s, screen);
        break;
    default:
        break;
    }
}

void wani_manage_menu(Session *s) {
    if (!s->core.admin && !s->core.sigop) {
        session_display_menu_or_notice(s, DISPLAY_WANI_MANAGE_DENIED, NULL);
        return;
    }
    if (!mmm_custom_submenu(s, MANAGE_SCREEN)) {
        session_display_menu_or_notice(s, DISPLAY_MANAGEMENT_MENU, NULL);
    }
}

void wani_help(Session *s, const char *topic) {
    if (s->core.user && wani_equal(topic, "topic")) {
        wani_topic_help(s);
    } else if (s->core.user && (wani_equal(topic, "open") || wani_equal(topic, "read") ||
                                wani_equal(topic, "seqset"))) {
        wani_scan_help(s);
    } else {
        wani_menu(s, 1);
    }
}
