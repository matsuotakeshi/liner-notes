#define _POSIX_C_SOURCE 200809L
#include "session_wani_bbs.h"
#include "wani_bbs_input.h"
#include "mmm_input.h"
#include "date_filter.h"
#include "editor_core.h"
#include "content_limits.h"
#include "session_policy_core.h"
#include "chat.h"
#include "vault_commands.h"
#include <openssl/crypto.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static WaniUi *wani(Session *s) {
    return s->ui_binding.state;
}
static const WaniUi *view(const Session *s) {
    return s->ui_binding.state;
}

int wani_secret(const Session *s) {
    return view(s)->password_step != 0;
}
int wani_ready(const Session *s) {
    return !view(s)->password_step && !view(s)->topic_step;
}

int wani_prompt(Session *s) {
    const WaniUi *u = view(s);
    const MmmUi *m = &u->common;
    if (m->input == INPUT_EDITOR) {
        session_display_menu_or_notice(
            s, u->editor_cancel ? DISPLAY_EDITOR_CANCEL_PROMPT : DISPLAY_EDITOR_PROMPT, NULL);
        return 1;
    }
    if (m->input != INPUT_NONE || m->screen == TALK_SCREEN)
        return 0;
    if (!s->core.user) {
        session_display_menu_or_notice(s, DISPLAY_ID_PROMPT, NULL);
        return 1;
    }
    if (u->password_step) {
        static const DisplayScreen prompts[] = {DISPLAY_AUTH_PASSWORD_CURRENT,
                                                DISPLAY_AUTH_PASSWORD_NEW,
                                                DISPLAY_AUTH_PASSWORD_CONFIRM};
        session_display_menu_or_notice(s, prompts[u->password_step - 1], NULL);
        return 1;
    }
    if (u->topic_step) {
        session_display_menu_or_notice(
            s, u->topic_step == 1 ? DISPLAY_WANI_TOPIC_TEXT : DISPLAY_WANI_TOPIC_NUMBER, NULL);
        return 1;
    }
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
    return 1;
}

static void wani_scan_help(Session *s) {
    session_display_menu_or_notice(s, DISPLAY_WANI_TRAVERSAL_HELP, NULL);
}

static void wani_topic_help(Session *s) {
    session_display_menu_or_notice(s, DISPLAY_WANI_TOPIC_HELP,
                                   &(DisplayMenuView){.list = {.next = view(s)->topic_next}});
}

void wani_menu(Session *s, int requested) {
    (void)requested;
    const WaniUi *u = view(s);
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
    case NOTES_SCREEN: {
        DisplayMenuView menu = {.reading = {.title = u->common.board_title,
                                            .children = u->common.board_has_children,
                                            .more = u->common.next != 0,
                                            .parent = u->common.parent != 0}};
        session_display_menu_or_notice(s, DISPLAY_BOARD_LIST, &menu);
        mmm_extensions_hint(s);
        break;
    }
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
        if (mmm_display_submenu(s, menu, &view))
            return;
        if (menu != DISPLAY_BOARD_MENU && mmm_display_submenu(s, DISPLAY_BOARD_MENU, &view))
            return;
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
        DisplayMenuView menu = {.reading = {.title = u->common.board_title,
                                            .children = u->common.board_has_children,
                                            .more = u->common.next != 0,
                                            .parent = u->common.note_parent != 0}};
        session_display_menu_or_notice(s, menus[screen], &menu);
        mmm_extensions_hint(s);
        break;
    }
    case MANAGE_SCREEN:
        wani_manage_menu(s);
        break;
    case TALK_SCREEN:
        if (!mmm_custom_submenu(s, screen))
            mmm_conference_menu(s);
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
    if (!mmm_custom_submenu(s, MANAGE_SCREEN))
        session_display_menu_or_notice(s, DISPLAY_MANAGEMENT_MENU, NULL);
}

void wani_help(Session *s, const char *topic) {
    if (s->core.user && wani_equal(topic, "topic"))
        wani_topic_help(s);
    else if (s->core.user && (wani_equal(topic, "open") || wani_equal(topic, "read") ||
                              wani_equal(topic, "seqset")))
        wani_scan_help(s);
    else
        wani_menu(s, 1);
}

static int request(Session *s, int action, uint32_t number, int scope, MmmJob job) {
    OperationRequest *q = mmm_request(s, BOARD_WANI);
    if (!q)
        return 0;
    q->action = action;
    q->number = number;
    q->scope = scope;
    return mmm_submit(s, q, job);
}

static void board_id(Session *s, uint32_t id) {
    char target[16];
    snprintf(target, sizeof(target), "#%u", id);
    mmm_ui_enter_board(s, target, OPEN_BOARD_MENU);
}

static void board_name(Session *s, const char *target, uint32_t parent) {
    uint32_t id;
    if (mmm_number(*target == '#' ? target + 1 : target, &id)) {
        board_id(s, id);
        return;
    }
    if (!*target || !mmm_ui_text_valid(target, 80)) {
        mmm_bad_service_command(s);
        return;
    }
    OperationRequest *q = mmm_request(s, BOARD_WANI);
    if (q) {
        q->action = WANI_RESOLVE;
        q->number = parent;
        strcpy(q->title, target);
        mmm_submit(s, q, JOB_WANI_RESOLVE);
    }
}

static void home(Session *s) {
    WaniUi *u = wani(s);
    u->common.screen = MAIN_SCREEN;
    u->common.parent = u->common.depth = u->common.row_count = u->common.next = 0;
    u->view = WANI_HOME_BOARD;
    u->traversal = 0;
    u->opening = 0;
}

static void list_articles(Session *s, WaniView target, uint32_t cursor, int descending, int first) {
    WaniUi *u = wani(s);
    OperationRequest *q = mmm_request(s, BOARD_WANI);
    if (!q)
        return;
    q->action = WANI_BROWSE;
    q->cursor = cursor;
    q->descending = descending;
    q->scope = target == WANI_PAGES ? 2 : u->mode == WANI_VIEW_MNOTES ? 1 : u->unread ? 3 : 0;
    q->number = u->root;
    q->notes_unread = u->unread && !descending;
    q->since = u->since;
    q->until = u->unread ? u->until : 0;
    if (target == WANI_INDEX && u->mode == WANI_VIEW_MNOTES && *u->query)
        strcpy(q->title, u->query);
    if (mmm_submit(s, q, JOB_WANI_PAGE)) {
        if (target == WANI_PAGES && !cursor)
            u->page_ordinal = 1;
        u->view = target;
        u->descending = descending;
        u->read_first = first;
    }
}

static void open_article(Session *s, uint32_t id, uint32_t root, WaniView back) {
    WaniUi *u = wani(s);
    OperationRequest *q = mmm_request(s, 'Z');
    if (!q)
        return;
    q->action = 5;
    q->number = id;
    q->scope = root ? 2 : 1;
    q->cursor = root;
    if (mmm_submit(s, q, JOB_READ))
        u->back_from_read = back;
}

static void search_articles(Session *s, const char *term, uint32_t cursor) {
    WaniUi *u = wani(s);
    if (!*term || !mmm_ui_text_valid(term, 80)) {
        mmm_bad_service_command(s);
        return;
    }
    if (u->mode == WANI_VIEW_MNOTES) {
        if (term != u->query)
            strcpy(u->query, term);
        u->unread = 0;
        list_articles(s, WANI_INDEX, cursor, 0, 0);
        return;
    }
    OperationRequest *q = mmm_request(s, 'Z');
    if (!q)
        return;
    q->action = 3;
    q->scope = ARTICLE_HERE;
    q->cursor = cursor;
    if (*term == '@' && term[1] && strlen(term + 1) <= 32 && !strpbrk(term + 1, " \t")) {
        strcpy(q->username, term + 1);
        strcpy(q->title, "*");
    } else {
        strcpy(q->username, "*");
        strcpy(q->title, term);
    }
    if (mmm_submit(s, q, JOB_WANI_PAGE)) {
        if (term != u->query)
            strcpy(u->query, term);
        u->view = WANI_INDEX;
        u->read_first = 0;
        u->descending = 0;
    }
}

static int update_sequence(Session *s) {
    WaniUi *u = wani(s);
    if (!u->until)
        return 0;
    OperationRequest *q = mmm_request(s, BOARD_WANI);
    if (!q)
        return 0;
    q->action = WANI_SEQUENCE_ADVANCE;
    q->until = u->until;
    u->until = 0;
    return mmm_submit(s, q, JOB_WANI_CONFIG);
}

static void next_target(Session *s) {
    WaniUi *u = wani(s);
    if (u->scan_at >= u->scan_count) {
        int advance = u->traversal && u->scan_mark;
        u->traversal = u->opening = u->unread = 0;
        u->common.screen = NOTES_SCREEN;
        if (advance)
            update_sequence(s);
        session_display_menu_or_notice(s, DISPLAY_WANI_TRAVERSAL_END, NULL);
        return;
    }
    u->opening = 1;
    board_id(s, u->scan[u->scan_at++]);
}

int wani_board_enter(Session *s) {
    return request(s, WANI_VIEW_GET, s->core.board, 0, JOB_WANI_MODE);
}

static int start_scan(Session *s, char *args, int mode) {
    WaniUi *u = wani(s);
    int subscribed = 0, option = 0;
    while (*args == '-') {
        WaniCommand c = wani_command(args);
        if (!strcmp(c.word, "-f") && !subscribed)
            subscribed = 1;
        else if (mode && !option && c.word[1] && !c.word[2] && strchr("six", c.word[1])) {
            option = 1;
            mode = c.word[1] == 'i' ? 2 : c.word[1] == 'x' ? 3 : 1;
        } else
            return 0;
        args = c.argument;
    }
    if ((subscribed && *args) || !mmm_ui_text_valid(args, 80))
        return 0;
    OperationRequest *q = mmm_request(s, BOARD_WANI);
    if (!q)
        return 1;
    q->action = subscribed ? WANI_SUBSCRIPTIONS : WANI_SCAN_TARGETS;
    strcpy(q->title, args);
    if (mmm_submit(s, q, JOB_WANI_SCAN)) {
        u->scan_kind = mode;
        u->traversal = 1;
        u->until = 0;
        u->scan_mark = !subscribed && !*args && mode != 2;
    }
    return 1;
}

static void finish_read(Session *s, int update, int interrupt) {
    WaniUi *u = wani(s);
    WaniView previous = u->view;
    u->range_active = 0;
    u->query[0] = 0;
    u->view = WANI_HOME_BOARD;
    u->common.screen = BOARD_SCREEN;
    if (interrupt) {
        u->traversal = 0;
        u->opening = 0;
        u->unread = 0;
        if (update)
            update_sequence(s);
    } else if (u->traversal) {
        if (!update)
            u->scan_mark = 0;
        next_target(s);
    } else if (previous == WANI_HOME_BOARD)
        mmm_ui_boards(s, 0);
}

static void wani_date(uint64_t timestamp, char date[21]) {
    strcpy(date, "--");
    struct tm civil;
    time_t value = (time_t)timestamp;
    if (timestamp && value >= 0 && (uint64_t)value == timestamp && localtime_r(&value, &civil))
        strftime(date, 21, "%Y-%m-%d %H:%M", &civil);
}

static void render_list(Session *s, const ArticlePage *page) {
    WaniUi *u = wani(s);
    MmmUi *m = &u->common;
    if (!page->count && page->next) {
        list_articles(s, u->view, page->next, u->descending, u->read_first);
        return;
    }
    if (!page->count && u->view == WANI_INDEX && u->traversal && u->unread) {
        if (u->scan_kind == 3) {
            u->unread = 0;
            list_articles(s, WANI_INDEX, 0, 0, 0);
        } else
            next_target(s);
        return;
    }
    if (u->read_first && u->view == WANI_PAGES && page->count) {
        u->row_count = 0;
        open_article(s, page->rows[0].id, u->root, WANI_PAGES);
        return;
    }
    u->row_count = 0;
    m->next = page->next;
    m->screen = INDEX_SCREEN;
    for (unsigned i = 0; i < page->count; i++) {
        const ArticleSummary *article = &page->rows[i];
        if (u->range_active &&
            (u->descending ? article->id < u->range_end : article->id > u->range_end)) {
            m->next = 0;
            break;
        }
        u->row_ids[u->row_count++] = article->id;
    }
    DisplayListView list = {.parent = u->view == WANI_PAGES ? u->root : 0,
                            .next = m->next,
                            .unread_only = u->unread,
                            .flat = u->mode == WANI_VIEW_FLAT};
    if (u->read_first) {
        list.continuation = !u->row_count && u->view == WANI_PAGES;
        const DisplayMenuView heading = {.list = list, .row_count = u->row_count};
        session_display_menu_or_notice(s, DISPLAY_ARTICLE_LIST_HEADING, &heading);
        if (u->row_count)
            open_article(s, u->row_ids[0], u->view == WANI_PAGES ? u->root : 0, u->view);
        else if (list.continuation) {
            u->unread = 0;
            list_articles(s, WANI_INDEX, 0, 0, 0);
        }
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
    if (!session_display_emit_list(s, DISPLAY_ARTICLE_ROWS, list, rows, u->row_count))
        session_impl_queue_text(s, message_text(m->language, MSG_MENU_UNAVAILABLE));
}

void wani_render_article(Session *s, const OperationContent *entry) {
    WaniUi *u = wani(s);
    u->view = WANI_ARTICLE;
    u->root = entry->root;
    u->article = entry->id;
    u->parent = entry->parent;
    memcpy(u->author, entry->author, sizeof(u->author));
    const size_t size = strlen(entry->title);
    size_t length = size > 76 ? 76 : size;
    while (length && ((unsigned char)entry->title[length] & 0xc0) == 0x80)
        length--;
    if (!strncmp(entry->title, "Re: ", 4))
        strcpy(u->reply_title, entry->title);
    else
        snprintf(u->reply_title, sizeof(u->reply_title), "Re: %.*s", (int)length, entry->title);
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

int wani_store_personal(Session *s, const char *body, size_t size) {
    MmmUi *m = &wani(s)->common;
    if (size > MMM_PFILE_MAX) {
        session_display_menu_or_notice(s, DISPLAY_WANI_PERSONAL_LIMIT, NULL);
        return 0;
    }
    OPENSSL_cleanse(m->pfile, sizeof(m->pfile));
    if (size)
        memcpy(m->pfile, body, size);
    session_display_menu_or_notice(s, DISPLAY_WANI_PERSONAL_REPLACED, NULL);
    return 1;
}

static void save_personal(Session *s, uint32_t id, int mail) {
    if (!id) {
        mmm_bad_service_command(s);
        return;
    }
    OperationRequest *q = mmm_request(s, mail ? 'm' : 'Z');
    if (q) {
        q->action = mail ? 'R' : 5;
        q->number = id;
        q->scope = mail ? 0 : 1;
        mmm_submit(s, q, JOB_WANI_PERSONAL);
    }
}

static void topic_result(Session *, const ConferenceReply *);

void wani_result(Session *s, MmmJob job, const OperationResult *r, SessionResultView result) {
    WaniUi *u = wani(s);
    MmmUi *m = &u->common;
    const OperationPage *page = result.page;
    if (job == JOB_WANI_MODE) {
        u->mode = r->service_number;
        u->view = WANI_HOME_BOARD;
        u->root = u->article = 0;
        u->row_count = 0;
        u->query[0] = 0;
        u->range_active = 0;
        u->unread = 0;
        if (u->opening) {
            u->opening = 0;
            if ((u->scan_kind == 0) != (u->mode == WANI_VIEW_FLAT)) {
                next_target(s);
                return;
            }
            u->unread = u->scan_kind != 2;
            list_articles(s, WANI_INDEX, 0, 0, 0);
        } else {
            wani_menu(s, 1);
        }
    } else if (job == JOB_WANI_PAGE && page && page->kind == OPERATION_PAGE_ARTICLES)
        render_list(s, &page->data.articles);
    else if (job == JOB_WANI_RESOLVE && r->service_number)
        board_id(s, r->service_number);
    else if (job == JOB_WANI_WINDOW) {
        u->since = r->since;
        u->until = r->until;
        if (u->traversal)
            next_target(s);
        else
            session_display_menu_or_notice(
                s, DISPLAY_WANI_SEQUENCE_POSITION,
                &(DisplayMenuView){.reading = {.sequence_at = r->since}});
    } else if (job == JOB_WANI_SCAN && page && page->kind == OPERATION_PAGE_MMM_SCANLIST) {
        const MmmScanList *list = &page->data.mmm_scanlist;
        if (u->traversal) {
            u->scan_count = list->count;
            u->scan_at = 0;
            for (unsigned i = 0; i < list->count; i++)
                u->scan[i] = list->rows[i].board;
            request(s, WANI_SEQUENCE_GET, 0, 0, JOB_WANI_WINDOW);
        } else
            for (unsigned i = 0; i < list->count; i++) {
                const DisplayListRow row = {.id = list->rows[i].board,
                                            .title = list->rows[i].title};
                session_display_menu_or_notice(s, DISPLAY_SUBSCRIPTION_ROW,
                                               &(DisplayMenuView){.row = &row});
            }
    } else if (job == JOB_WANI_CONFIG) {
        session_display_menu_or_notice(s, DISPLAY_WANI_SETTING_SAVED, NULL);
        if (r->service_action == WANI_VIEW_SET && m->screen == BOARD_SCREEN)
            wani_board_enter(s);

    } else if (job == JOB_WANI_PERSONAL && result.content &&
               (result.content->kind == 2 || result.content->state == ARTICLE_VISIBLE)) {
        wani_store_personal(s, result.body, result.content->size);
    } else if (job == JOB_WANI_PASSWORD)
        session_display_menu_or_notice(s, DISPLAY_AUTH_PASSWORD_CHANGED, NULL);
    else if (job == JOB_WANI_SIGNATURE && m->input == INPUT_EDITOR) {
        EditorDocument d = {m->title, m->body, m->undo_title, m->undo_body, &m->undo};
        if (!*r->draft_body ||
            editor_apply(&d, EDITOR_APPEND_BLOCK, 0, 0, r->draft_body) != EDITOR_OK)
            session_display_menu_or_notice(s, DISPLAY_WANI_SIGNATURE_INSERT_FAILED, NULL);
        else
            session_display_menu_or_notice(s, DISPLAY_WANI_SIGNATURE_INSERTED, NULL);
    } else if (job == JOB_WANI_TOPIC && page && page->kind == OPERATION_PAGE_CONFERENCE)
        topic_result(s, &page->data.conference);
    else if (job == JOB_MAIL && result.content && result.content->kind == 2) {
        u->article = result.content->id;
        u->parent = result.content->parent;
        memcpy(u->author, result.content->author, sizeof(u->author));
    }
}

static void password_input(Session *s, char *line) {
    WaniUi *u = wani(s);
    const int mode = u->password_step == 1 ? 'o' : u->password_step == 2 ? 'p' : 'c';
    size_t size = strlen(line);
    PasswordAction action =
        password_flow_action(mode, 1, !strcmp(line, "/CANCEL"), size,
                             !strcmp(line, u->old_password), !strcmp(line, u->new_password));
    if (action == PASSWORD_STORE_OLD) {
        strcpy(u->old_password, line);
        u->password_step = 2;
    } else if (action == PASSWORD_STORE_NEW) {
        strcpy(u->new_password, line);
        u->password_step = 3;
    } else {
        if (action == PASSWORD_CHANGE) {
            OperationRequest *q = mmm_request(s, 'k');
            if (q) {
                strcpy(q->password, u->old_password);
                strcpy(q->new_password, u->new_password);
                mmm_submit(s, q, JOB_WANI_PASSWORD);
            }
        } else if (action != PASSWORD_CANCEL)
            session_display_menu_or_notice(s, DISPLAY_AUTH_PASSWORD_CHANGE_FAILED, NULL);
        OPENSSL_cleanse(u->old_password, sizeof(u->old_password));
        OPENSSL_cleanse(u->new_password, sizeof(u->new_password));
        u->password_step = 0;
    }
    OPENSSL_cleanse(line, size);
}

static int insert_personal(EditorDocument *d, const char *personal, int quote) {
    if (!*personal)
        return 0;
    if (!quote)
        return editor_apply(d, EDITOR_APPEND_BLOCK, 0, 0, personal) == EDITOR_OK;
    char quoted[2 * MMM_PFILE_MAX + 1];
    size_t size = strlen(personal), cursor = 0, used = 0;
    EditorSpan line;
    int next;
    while ((next = editor_next_line(personal, size, &cursor, &line)) > 0) {
        if (line.size + 4 > sizeof(quoted) - used - 1)
            return 0;
        memcpy(quoted + used, "> ", 2);
        used += 2;
        memcpy(quoted + used, line.text, line.size);
        used += line.size;
        memcpy(quoted + used, "\r\n", 2);
        used += 2;
    }
    quoted[used] = 0;
    int ok = next == 0 && editor_apply(d, EDITOR_APPEND_BLOCK, 0, 0, quoted) == EDITOR_OK;
    OPENSSL_cleanse(quoted, sizeof(quoted));
    return ok;
}

static int editor_command(Session *s, char *text) {
    MmmUi *m = &wani(s)->common;
    EditorDocument d = {m->title, m->body, m->undo_title, m->undo_body, &m->undo};
    if (wani(s)->editor_cancel) {
        wani(s)->editor_cancel = 0;
        if (wani_equal(text, "y"))
            mmm_ui_editor(s, "q");
        return 1;
    }
    if (!strcmp(text, "?")) {
        const DisplayMenuView view = {.editor_draft = !m->pfile_editing && !m->signature_editing};
        session_display_menu_or_notice(s, DISPLAY_EDITOR_HELP, &view);
        return 1;
    }
    if (wani_equal(text, "Q")) {
        wani(s)->editor_cancel = 1;
        return 1;
    }
    if (!strcmp(text, "N")) {
        if (editor_remove_blank_lines(&d) != EDITOR_OK)
            mmm_bad_service_command(s);
        return 1;
    }
    if (!strcmp(text, "X")) {
        mmm_simple_operation(s, BOARD_NOTE_VIEW, 'g', 0, JOB_WANI_SIGNATURE);
        return 1;
    }
    if (!strcmp(text, "S")) {
        wani_store_personal(s, m->body, strlen(m->body));
        return 1;
    }
    if (!strcmp(text, "K")) {
        wani_store_personal(s, "", 0);
        return 1;
    }
    if (!strcmp(text, "F")) {
        const DisplayListRow row = {.size = (uint32_t)strlen(m->pfile)};
        session_display_menu_or_notice(s, DISPLAY_WANI_PERSONAL_SIZE,
                                       &(DisplayMenuView){.row = &row});
        return 1;
    }
    if (!strcmp(text, "R") || !strcmp(text, "Y")) {
        if (!insert_personal(&d, m->pfile, *text == 'Y'))
            session_display_menu_or_notice(s, DISPLAY_WANI_PERSONAL_INSERT_ERROR, NULL);
        return 1;
    }
    if (*text == 'E' || (*text && strchr("AUIDLPWQ", *text)))
        *text = *text == 'E' ? 'r' : (char)(*text - 'A' + 'a');
    return 0;
}

int wani_editor_line(Session *s, char **line) {
    WaniUi *u = wani(s);
    MmmUi *m = &u->common;
    if (m->input == INPUT_TITLE && u->returning) {
        u->returning = 0;
        if (!**line) {
            mmm_ui_editor(s, u->reply_title);
            return 1;
        }
    }
    if (m->input == INPUT_BODY && !strcmp(*line, "\004")) {
        m->input = INPUT_EDITOR;
        return 1;
    }
    if (m->input == INPUT_EDITOR)
        return editor_command(s, *line);
    return 0;
}

static void open_mail(Session *s, char *recipient) {
    WaniUi *u = wani(s);
    u->common.screen = MAIL_SCREEN;
    u->article = u->parent = 0;
    if (!mmm_ui_mail_command(s, *recipient ? "send" : "inbox", recipient))
        mmm_bad_service_command(s);
}

static int navigate(Session *s, const char *path) {
    WaniUi *u = wani(s);
    MmmUi *m = &u->common;
    if (!*path || !strcmp(path, "/")) {
        home(s);
        return 1;
    }
    if (!strcmp(path, "..")) {
        if (m->screen == NOTES_SCREEN && m->depth) {
            m->parent = m->ancestors[--m->depth];
            mmm_ui_boards(s, 0);
        } else if (m->screen == BOARD_SCREEN || m->screen == INDEX_SCREEN ||
                   m->screen == OPEN_SCREEN) {
            u->view = WANI_HOME_BOARD;
            u->traversal = 0;
            mmm_ui_boards(s, 0);
        } else if (m->screen == MAIL_SCREEN || m->screen == MANAGE_SCREEN)
            mmm_ui_open_setup(s);
        else
            home(s);
        return 1;
    }
    if (*path == '/')
        path++;
    if (wani_equal(path, "board")) {
        m->parent = m->depth = 0;
        mmm_ui_boards(s, 0);
        return 1;
    }
    if (!strncmp(path, "board/", 6) && !strchr(path + 6, '/')) {
        board_name(s, path + 6, 0);
        return 1;
    }
    if (wani_equal(path, "pool") || !strncmp(path, "pool/", 5)) {
        m->screen = FILER_SCREEN;
        mmm_file_enter(s, path[4] ? path + 5 : "");
        return 1;
    }
    if (wani_equal(path, "system")) {
        mmm_ui_open_setup(s);
        return 1;
    }
    if (wani_equal(path, "system/mail")) {
        char inbox[] = "";
        open_mail(s, inbox);
        return 1;
    }
    if (wani_equal(path, "game")) {
        mmm_games(s, 0);
        return 1;
    }
    return 0;
}

static int reading_pages(const WaniUi *u) {
    return u->view == WANI_PAGES || (u->view == WANI_ARTICLE && u->back_from_read == WANI_PAGES);
}

static void select_article(Session *s, uint32_t id) {
    WaniUi *u = wani(s);
    if (!reading_pages(u)) {
        open_article(s, id, u->mode == WANI_VIEW_MNOTES ? id : 0, WANI_INDEX);
        return;
    }
    if (id < u->page_ordinal || id - u->page_ordinal >= u->row_count) {
        mmm_bad_service_command(s);
        return;
    }
    open_article(s, u->row_ids[id - u->page_ordinal], u->root, WANI_PAGES);
}

static void step_article(Session *s, const char *word) {
    WaniUi *u = wani(s);
    int body = u->view == WANI_ARTICLE;
    int down = *word == '*' || *word == 'B';
    uint32_t cursor = 0;
    if (body && (!*word || *word == 'B')) {
        if (down && u->article <= 1) {
            mmm_bad_service_command(s);
            return;
        }
        cursor = down ? u->article - 1 : u->article + 1;
    }
    if (body && u->mode == WANI_VIEW_MNOTES && !u->parent) {
        if (!*word) {
            u->unread = 0;
            list_articles(s, WANI_PAGES, 0, 0, 1);
            return;
        }
        if (*word == 'B') {
            list_articles(s, WANI_INDEX, 0, 0, 0);
            return;
        }
    }
    u->unread = 0;
    u->query[0] = 0;
    list_articles(s, reading_pages(u) ? WANI_PAGES : WANI_INDEX, cursor, down,
                  body || u->mode == WANI_VIEW_FLAT);
}

static int reading_command(Session *s, const char *word, const char *arg) {
    WaniUi *u = wani(s);
    MmmUi *m = &u->common;
    int pages = reading_pages(u);
    uint32_t id;
    uint32_t first;
    uint32_t last;
    if (mmm_number(word, &id) ||
        ((wani_equal(word, "r") || wani_equal(word, "l")) && mmm_number(arg, &id))) {
        select_article(s, id);
        return 1;
    }
    if (wani_equal(word, "l") && *arg && !pages &&
        wani_range(arg, u->article, CONTENT_ID_MAX, &first, &last)) {
        u->range_active = 1;
        u->range_end = last;
        u->unread = 0;
        list_articles(s, WANI_INDEX, first, first > last, 0);
        return 1;
    }
    if (wani_equal(word, "more")) {
        if (!m->next) {
            session_display_menu_or_notice(s, DISPLAY_WANI_INDEX_END, NULL);
            return 1;
        }
        if (*u->query && u->mode == WANI_VIEW_FLAT) {
            search_articles(s, u->query, m->next);
        } else {
            if (pages) {
                u->page_ordinal += u->row_count;
            }
            list_articles(s, pages ? WANI_PAGES : WANI_INDEX, m->next, u->descending, 0);
        }
        return 1;
    }
    if ((!strcmp(word, ".") || !strcmp(word, "X")) && u->view == WANI_ARTICLE) {
        open_article(s, u->article, pages ? u->root : 0, u->back_from_read);
        return 1;
    }
    if (wani_equal(word, "i") && u->mode == WANI_VIEW_MNOTES) {
        u->unread = 0;
        list_articles(s, WANI_INDEX, 0, 0, 0);
        return 1;
    }
    if (wani_equal(word, "l") || wani_equal(word, "r") || wani_equal(word, "dir")) {
        u->query[0] = 0;
        u->unread = 0;
        u->range_active = 0;
        list_articles(s, pages ? WANI_PAGES : WANI_INDEX, 0, 0,
                      wani_equal(word, "r") && u->mode == WANI_VIEW_FLAT);
        return 1;
    }
    if (!strcmp(word, "=") || !strcmp(word, "*") ||
        (u->view == WANI_ARTICLE && (!*word || !strcmp(word, "B")))) {
        step_article(s, word);
        return 1;
    }
    return 0;
}

static void change_article(Session *s, int remove, const char *arg) {
    const WaniUi *u = view(s);
    uint32_t id = u->view == WANI_ARTICLE ? u->article : 0;
    size_t length = strcspn(arg, " \t");
    if (length > 0 && length < 12) {
        uint32_t first;
        char number[12];
        memcpy(number, arg, length);
        number[length] = 0;
        if (mmm_number(number, &first)) {
            id = first;
            arg += length;
            arg += strspn(arg, " \t");
        }
    }
    if (!id || (remove ? strcmp(arg, "confirm") : !*arg || !mmm_ui_text_valid(arg, 80))) {
        session_display_menu_or_notice(s, DISPLAY_WANI_CHANGE_USAGE, NULL);
        return;
    }
    OperationRequest *q = mmm_request(s, BOARD_WANI);
    if (q) {
        q->action = remove ? WANI_WITHDRAW : WANI_RETITLE;
        q->number = id;
        q->cursor = 1;
        if (!remove) {
            strcpy(q->title, arg);
        }
        mmm_submit(s, q, JOB_NOTE_CHANGE);
    }
}

static void compose_article(Session *s, int new_post) {
    WaniUi *u = wani(s);
    uint32_t parent = 0;
    if (u->view == WANI_ARTICLE && !new_post) {
        parent = u->mode == WANI_VIEW_MNOTES ? u->root : u->article;
    }
    u->returning = parent != 0;
    if (u->returning) {
        const DisplayListRow suggested = {.title = u->reply_title};
        const DisplayMenuView menu = {.row = &suggested,
                                      .reading = {.flat = u->mode == WANI_VIEW_FLAT}};
        session_display_menu_or_notice(s, DISPLAY_WANI_REPLY_TITLE, &menu);
    }
    mmm_ui_prepare_post(s, parent);
}

static void board_key(Session *s, const char *word, char *arg) {
    WaniUi *u = wani(s);
    int body = u->view == WANI_ARTICLE;
    if (!strcmp(word, "S") && !body && u->mode == WANI_VIEW_MNOTES) {
        request(s, WANI_SUBSCRIBE, s->core.board, 0, JOB_WANI_CONFIG);
        return;
    }
    if (!strcmp(word, "U") && u->mode == WANI_VIEW_MNOTES) {
        request(s, WANI_UNSUBSCRIBE, s->core.board, 0, JOB_WANI_CONFIG);
        return;
    }
    if (!strcmp(word, "Q") || !strcmp(word, "q") || !strcmp(word, "Z") || !strcmp(word, "z") ||
        (u->mode == WANI_VIEW_MNOTES && !strcmp(word, "!"))) {
        if (body && u->mode == WANI_VIEW_MNOTES && (!strcmp(word, "Q") || !strcmp(word, "q"))) {
            u->unread = 0;
            list_articles(s, WANI_INDEX, 0, 0, 0);
        } else {
            finish_read(s, !strcmp(word, "Q") || !strcmp(word, "z") || !strcmp(word, "!"),
                        word[0] == 'Z' || word[0] == 'z');
        }
        return;
    }
    if (!strcmp(word, ".") && u->mode == WANI_VIEW_MNOTES && body && !u->parent) {
        u->unread = 0;
        list_articles(s, WANI_PAGES, 0, 0, 0);
        return;
    }
    if ((!strcmp(word, "R") && body && *u->author) || !strcmp(word, "M")) {
        open_mail(s, *word == 'R' ? u->author : arg);
        return;
    }
    if (reading_command(s, word, arg)) {
        return;
    }
    if (!strcmp(word, "D") || !strcmp(word, "e") || !strcmp(word, "E")) {
        change_article(s, *word == 'D', arg);
        return;
    }
    if (wani_equal(word, "w") || wani_equal(word, "post")) {
        compose_article(s, wani_equal(word, "post"));
        return;
    }
    if (wani_equal(word, "f") || wani_equal(word, "find")) {
        search_articles(s, arg, 0);
        return;
    }
    if (!strcmp(word, "S") && body) {
        save_personal(s, u->article, 0);
        return;
    }
    if (!strcmp(word, "P") && body && *u->author) {
        mmm_profile(s, u->author);
        return;
    }
    if (wani_equal(word, "b")) {
        mmm_ui_subboards(s, s->core.board);
        return;
    }
    mmm_bad_service_command(s);
}

static void topic_request(Session *s, ConferenceAction action, uint32_t id, const char *text) {
    if (text && !mmm_ui_text_valid(text, CONFERENCE_TEXT)) {
        mmm_bad_service_command(s);
        return;
    }
    OperationRequest *q = mmm_request(s, BOARD_CONFERENCE);
    if (!q)
        return;
    q->conference.action = action;
    q->conference.cursor = id;
    if (text)
        strcpy(q->conference.text, text);
    mmm_submit(s, q, JOB_WANI_TOPIC);
}

static void topic_result(Session *s, const ConferenceReply *reply) {
    WaniUi *u = wani(s);
    switch (reply->action) {
    case TOPIC_POST:
        session_display_menu_or_notice(s, DISPLAY_WANI_TOPIC_POSTED, NULL);
        return;
    case TOPIC_DELETE:
        session_display_menu_or_notice(s, DISPLAY_WANI_TOPIC_DELETED, NULL);
        return;
    case TOPIC_SEEN:
        return;
    default:
        break;
    }
    u->topic_mode = reply->action;
    u->topic_next = reply->next;
    session_display_menu_or_notice(s, DISPLAY_WANI_TOPIC_HEADING, NULL);
    if (!reply->count)
        session_display_menu_or_notice(s, DISPLAY_WANI_TOPIC_EMPTY, NULL);
    for (unsigned i = 0; i < reply->count; i++) {
        const ConferenceLine *line = &reply->rows.lines[i];
        char date[21];
        wani_date(line->time, date);
        const DisplayListRow row = {.id = line->id, .author = line->name, .date = date};
        session_display_menu_or_notice(s, DISPLAY_WANI_TOPIC_ROW, &(DisplayMenuView){.row = &row});
        session_menu_wrap(s, line->text);
        if (u->topic_latest)
            break;
    }
    if (u->topic_next && !u->topic_latest)
        session_display_menu_or_notice(s, DISPLAY_WANI_TOPIC_MORE, NULL);
    if (s->core.closing || !s->core.active) {
        u->topic_latest = 0;
        return;
    }
    if (u->topic_latest) {
        u->topic_latest = 0;
        u->topic_next = 0;
        if (reply->count)
            topic_request(s, TOPIC_SEEN, reply->rows.lines[0].id, NULL);
    } else if (reply->action == TOPIC_UNREAD && reply->position)
        topic_request(s, TOPIC_SEEN, reply->position, NULL);
}

static void topic_command(Session *s, char *arg) {
    WaniUi *u = wani(s);
    WaniCommand c = wani_command(arg);
    uint32_t id;
    u->topic_latest = 0;
    if (!*c.word)
        topic_request(s, TOPIC_UNREAD, 0, NULL);
    else if (wani_equal(c.word, "all") && !*c.argument)
        topic_request(s, TOPIC_HISTORY, 0, NULL);
    else if (wani_equal(c.word, "more") && !*c.argument && u->topic_next)
        topic_request(s, u->topic_mode, u->topic_next, NULL);
    else if ((!strcmp(c.word, "-n") || !strcmp(c.word, "-m")) && !*c.argument)
        topic_request(s, TOPIC_UNREAD, 0, NULL);
    else if (!strcmp(c.word, "-w")) {
        if (*c.argument)
            topic_request(s, TOPIC_POST, 0, c.argument);
        else
            u->topic_step = 1;
    } else if (!strcmp(c.word, "-d")) {
        if (mmm_number(c.argument, &id))
            topic_request(s, TOPIC_DELETE, id, NULL);
        else if (!*c.argument)
            u->topic_step = 2;
        else
            mmm_bad_service_command(s);
    } else if (!strcmp(c.word, "$") && !*c.argument) {
        u->topic_latest = 1;
        topic_request(s, TOPIC_REVERSE, 0, NULL);
    } else if (!strcmp(c.word, "$,1") && !*c.argument)
        topic_request(s, TOPIC_REVERSE, 0, NULL);
    else if (!*c.argument && strlen(c.word) > 1 &&
             strchr(c.word, ',') == c.word + strlen(c.word) - 1 &&
             wani_range(c.word, 0, CONFERENCE_LAST_ID, &id, &(uint32_t){0}) &&
             id <= CONFERENCE_LAST_ID)
        topic_request(s, TOPIC_HISTORY, id - 1, NULL);
    else
        wani_topic_help(s);
}

static void layout(Session *s, char *arg) {
    WaniCommand c = wani_command(arg);
    uint32_t id = s->core.board;
    if (*c.argument && !wani_equal(c.word, "default") && !mmm_number(c.word, &id)) {
        mmm_bad_service_command(s);
        return;
    }
    if (*c.argument) {
        if (wani_equal(c.word, "default"))
            id = 0;
        c.word = c.argument;
    }
    int mode = wani_equal(c.word, "flat")      ? WANI_VIEW_FLAT
               : wani_equal(c.word, "mnotes")  ? WANI_VIEW_MNOTES
               : wani_equal(c.word, "inherit") ? WANI_VIEW_DEFAULT
                                               : -1;
    if (mode >= 0)
        request(s, WANI_VIEW_SET, id, mode, JOB_WANI_CONFIG);
    else
        session_display_menu_or_notice(s, DISPLAY_GUIDE_WANI_LAYOUT, NULL);
}

static void sequencer(Session *s, char *arg) {
    if (!*arg) {
        request(s, WANI_SEQUENCE_GET, 0, 0, JOB_WANI_WINDOW);
        return;
    }
    uint64_t stamp = 0;
    if (!wani_equal(arg, "reset") && !date_filter(arg, &stamp)) {
        mmm_bad_service_command(s);
        return;
    }
    OperationRequest *q = mmm_request(s, BOARD_WANI);
    if (q) {
        q->action = WANI_SEQUENCE_SET;
        q->until = stamp;
        mmm_submit(s, q, JOB_WANI_CONFIG);
    }
}

static void chat_input(Session *s, char *line) {
    if (!strcmp(line, "/leave") || !strcmp(line, ".")) {
        chat_leave(s->core.id);
        wani(s)->common.chatting = 0;
        home(s);
        wani_menu(s, 1);
    } else if (!strcmp(line, "?"))
        wani_menu(s, 1);
    else if (!strcmp(line, "/who"))
        mmm_chat_request(s, 'O', 0, "");
    else if (!strncmp(line, "/wire ", 6)) {
        WaniCommand target = wani_command(line + 6);
        uint32_t id;
        if (mmm_number(target.word, &id) && chat_text_valid(target.argument))
            mmm_chat_request(s, 'D', id, target.argument);
        else
            mmm_bad_service_command(s);
    } else if (*line != '/' && chat_text_valid(line))
        mmm_chat_request(s, 'S', 0, line);
    else
        mmm_bad_service_command(s);
}

static int mail_service(Session *s, const WaniCommand *c) {
    WaniUi *u = wani(s);
    const char *word = c->word;
    char *arg = c->argument;
    if (!strcmp(word, "S")) {
        save_personal(s, u->article, 1);
        return 1;
    }
    if (!strcmp(word, "V") && u->parent && !*arg) {
        mmm_simple_operation(s, 'm', 'R', u->parent, JOB_MAIL);
        return 1;
    }
    if (!strcmp(word, "P") && *u->author && !*arg) {
        mmm_profile(s, u->author);
        return 1;
    }
    if (!strcmp(word, "*") && !*arg) {
        mmm_simple_operation(s, 'm', 'T', 0, JOB_MAIL);
        return 1;
    }
    if ((!strcmp(word, "B") || !strcmp(word, "=") || !*word) && !*arg) {
        OperationRequest *q = mmm_request(s, 'm');
        if (q) {
            q->action = 'f';
            q->descending = !strcmp(word, "B");
            q->cursor = !strcmp(word, "=") ? 0 : u->article;
            mmm_submit(s, q, JOB_MAIL);
        }
        return 1;
    }
    if (!strcmp(word, "R") && u->article && !*arg) {
        mmm_simple_operation(s, 'm', 'Q', u->article, JOB_MAIL);
    } else if (wani_equal(word, "r") && !*arg) {
        mmm_ui_mail_command(s, "next", arg);
    } else {
        return mmm_ui_mail_command(s,
                                   wani_equal(word, "l")   ? "inbox"
                                   : wani_equal(word, "m") ? "send"
                                   : wani_equal(word, "r") ? "read"
                                   : wani_equal(word, "d") ? "delete"
                                   : !strcmp(word, "K")    ? "killmail"
                                                           : word,
                                   arg);
    }
    return 1;
}

static int file_service(Session *s, const WaniCommand *c) {
    MmmUi *m = &wani(s)->common;
    const char *word = c->word;
    char *arg = c->argument;
    if (wani_equal(word, "cd") && *arg == '/') {
        return navigate(s, arg);
    }
    if (wani_equal(word, "cd") && !strcmp(arg, "..")) {
        char parent[sizeof(m->file_path)];
        strcpy(parent, m->file_path);
        char *slash = strrchr(parent, '/');
        if (slash) {
            *slash = 0;
        } else {
            *parent = 0;
        }
        mmm_file_enter(s, parent);
        return 1;
    }
    if (wani_equal(word, "down") || wani_equal(word, "summary")) {
        uint64_t stamp;
        if (!date_filter(arg, &stamp)) {
            mmm_bad_service_command(s);
            return 1;
        }
        strcpy(m->file_filter, arg);
        m->file_action = VAULT_CMD_NEWS;
        mmm_ui_file_page(s, 0);
        return 1;
    }
    return mmm_ui_filer_command(s,
                                wani_equal(word, "l")   ? "list"
                                : wani_equal(word, "r") ? "info"
                                : wani_equal(word, "w") ? "put"
                                : wani_equal(word, "x") ? "get"
                                : wani_equal(word, "f") ? "find"
                                                        : word,
                                arg);
}

static int service(Session *s, const WaniCommand *c) {
    MmmUi *m = &wani(s)->common;
    const char *word = c->word;
    char *arg = c->argument;
    uint32_t id;
    if (m->screen == MAIL_SCREEN) {
        return mail_service(s, c);
    }
    if (m->screen == FILER_SCREEN) {
        return file_service(s, c);
    }
    if (m->screen == TERM_SCREEN) {
        return mmm_ui_term_command(s, c->word, arg);
    }
    if (m->screen == MANAGE_SCREEN) {
        if (!s->core.admin && !s->core.sigop) {
            session_display_menu_or_notice(s, DISPLAY_WANI_MANAGE_DENIED, NULL);
        } else if (!mmm_ui_manage_command(s, word, arg)) {
            session_display_menu_or_notice(s, DISPLAY_WANI_MANAGE_FAILED, NULL);
        }
        return 1;
    }
    if (m->screen == GAMES_SCREEN) {
        if (!*arg && mmm_number(word, &id)) {
            mmm_games(s, id);
        } else if (!*word || wani_equal(word, "l")) {
            mmm_games(s, 0);
        } else {
            return 0;
        }
        return 1;
    }
    return 0;
}

/* Preserve raw text for prompts, chat and TALK before splitting command words. */
static int raw_input(Session *s, char *line) {
    WaniUi *u = wani(s);
    MmmUi *m = &u->common;
    if (u->password_step) {
        password_input(s, line);
        return 1;
    }
    if (u->topic_step) {
        int step = u->topic_step;
        uint32_t id;
        u->topic_step = 0;
        if (step == 1) {
            topic_request(s, TOPIC_POST, 0, line);
        } else if (mmm_number(line, &id)) {
            topic_request(s, TOPIC_DELETE, id, NULL);
        } else {
            mmm_bad_service_command(s);
        }
        return 1;
    }
    if (m->screen == CHAT_SCREEN) {
        chat_input(s, line);
        return 1;
    }
    if (m->screen == TALK_SCREEN) {
        if (!strcmp(line, "/") || !strcmp(line, "q")) {
            home(s);
        } else {
            mmm_conference_line(s, line);
        }
        return 1;
    }
    return 0;
}

static void login_command(Session *s, const WaniCommand *c) {
    const char *word = c->word;
    char *arg = c->argument;
    if (!*word || !strcmp(word, "?") || wani_equal(word, "help")) {
        wani_menu(s, 1);
    } else if (wani_equal(word, "login") || wani_equal(word, "register")) {
        mmm_ui_auth_start(s, arg, wani_equal(word, "login") ? AUTH_LOGIN : AUTH_REGISTER);
    } else if (!*arg) {
        mmm_ui_auth_start(s, word, AUTH_LOGIN);
    } else {
        mmm_bad_service_command(s);
    }
}

static int session_command(Session *s, const WaniCommand *c) {
    WaniUi *u = wani(s);
    MmmUi *m = &u->common;
    const char *word = c->word;
    char *arg = c->argument;
    if (!strcmp(word, "?") || wani_equal(word, "help") || wani_equal(word, "h")) {
        wani_help(s, arg);
        return 1;
    }
    if (wani_equal(word, "off") || wani_equal(word, "bye")) {
        mmm_off(s, 1);
        return 1;
    }
    if (wani_equal(word, "logout")) {
        char logout[] = "logout";
        Language language = m->language;
        mmm_ui_shared_command(s, logout);
        if (!s->core.user) {
            OPENSSL_cleanse(u, sizeof(*u));
            u->common.language = language;
        }
        return 1;
    }
    if (wani_equal(word, "topic")) {
        topic_command(s, arg);
        return 1;
    }
    if (wani_equal(word, "rtopic") || wani_equal(word, "rhello")) {
        char reverse[] = "$,1";
        topic_command(s, reverse);
        return 1;
    }
    if (wani_equal(word, "layout")) {
        layout(s, arg);
        return 1;
    }
    if (wani_equal(word, "seqset")) {
        sequencer(s, arg);
        return 1;
    }
    if (wani_equal(word, "subscriptions")) {
        request(s, WANI_SUBSCRIPTIONS, 0, 0, JOB_WANI_SCAN);
        return 1;
    }
    return 0;
}

static int communication_command(Session *s, const WaniCommand *c) {
    WaniUi *u = wani(s);
    MmmUi *m = &u->common;
    const char *word = c->word;
    char *arg = c->argument;
    if (wani_equal(word, "mail") || wani_equal(word, "postmail")) {
        open_mail(s, arg);
        return 1;
    }
    if (wani_equal(word, "readmail") || wani_equal(word, "check")) {
        m->screen = MAIL_SCREEN;
        u->article = u->parent = 0;
        if (!mmm_ui_mail_command(s,
                                 wani_equal(word, "check") ? "sent"
                                 : *arg                    ? "read"
                                                           : "next",
                                 arg)) {
            mmm_bad_service_command(s);
        }
        return 1;
    }
    if (wani_equal(word, "talk")) {
        mmm_conference_enter(s, arg);
        return 1;
    }
    if (wani_equal(word, "chat") || wani_equal(word, "voice")) {
        mmm_chat_request(s, 'J', 0, "");
        return 1;
    }
    if (wani_equal(word, "call") && chat_text_valid(arg)) {
        mmm_chat_request(s, 'C', 0, arg);
        return 1;
    }
    if (wani_equal(word, "who")) {
        mmm_chat_request(s, 'O', 0, "");
        return 1;
    }
    return 0;
}

static int profile_command(Session *s, const WaniCommand *c) {
    WaniUi *u = wani(s);
    MmmUi *m = &u->common;
    const char *word = c->word;
    char *arg = c->argument;
    if (wani_equal(word, "passwd")) {
        if (!*arg) {
            u->password_step = 1;
        } else {
            mmm_bad_service_command(s);
        }
        return 1;
    }
    if (wani_equal(word, "prof")) {
        mmm_profile(s, arg);
        return 1;
    }
    if (wani_equal(word, "regprof")) {
        if (!mmm_ui_term_command(s, "set", arg)) {
            mmm_bad_service_command(s);
        }
        return 1;
    }
    if (wani_equal(word, "name") || wani_equal(word, "handle")) {
        char field[90];
        if (mmm_ui_text_valid(arg, 80)) {
            snprintf(field, sizeof(field), "HANDLE %s", arg);
            if (mmm_ui_term_command(s, "set", field)) {
                return 1;
            }
        }
        mmm_bad_service_command(s);
        return 1;
    }
    if ((wani_equal(word, "signature") || wani_equal(word, "regsign")) &&
        mmm_ui_text_valid(arg, 80)) {
        char command[90];
        snprintf(command, sizeof(command), "regsign %s", arg);
        mmm_ui_shared_command(s, command);
        return 1;
    }
    if (wani_equal(word, "protocol")) {
        if (!mmm_ui_transfer_protocol(s, arg)) {
            mmm_bad_service_command(s);
        }
        return 1;
    }
    if (wani_equal(word, "manage")) {
        if (s->core.admin || s->core.sigop) {
            m->screen = MANAGE_SCREEN;
        }
        wani_manage_menu(s);
        return 1;
    }
    return 0;
}

static int personal_command(Session *s, const WaniCommand *c) {
    MmmUi *m = &wani(s)->common;
    const char *word = c->word;
    char *arg = c->argument;
    if (wani_equal(word, "draft")) {
        mmm_ui_note_draft_command(s, arg);
        return 1;
    }
    if (wani_equal(word, "type") && !*arg) {
        session_impl_queue_text(s, m->pfile);
        session_impl_queue_text(s, "\r\n");
        return 1;
    }
    if (wani_equal(word, "files") && !*arg) {
        const DisplayListRow row = {.size = (uint32_t)strlen(m->pfile)};
        const DisplayMenuView size = {.row = &row,
                                      .list = {.details = 1, .size_limit = MMM_PFILE_MAX}};
        session_display_menu_or_notice(s, DISPLAY_WANI_PERSONAL_SIZE, &size);
        return 1;
    }
    if (wani_equal(word, "edit") && !*arg) {
        mmm_clear_composition(m);
        strcpy(m->body, m->pfile);
        m->pfile_editing = 1;
        m->input = INPUT_EDITOR;
        return 1;
    }
    if (wani_equal(word, "pfile")) {
        WaniCommand option = wani_command(arg);
        if (!strcmp(option.word, "-b")) {
            mmm_pfile_receive(s, option.argument);
        } else {
            mmm_bad_service_command(s);
        }
        return 1;
    }
    return 0;
}

static int navigation_command(Session *s, const WaniCommand *c) {
    MmmUi *m = &wani(s)->common;
    const char *word = c->word;
    char *arg = c->argument;
    if (wani_equal(word, "cd") && m->screen != FILER_SCREEN) {
        if (navigate(s, arg)) {
            return 1;
        }
        if (m->screen == NOTES_SCREEN && *arg) {
            board_name(s, arg, m->parent);
            return 1;
        }
        mmm_bad_service_command(s);
        return 1;
    }
    if (wani_equal(word, "open") || wani_equal(word, "read") || wani_equal(word, "fastread") ||
        wani_equal(word, "fast") || wani_equal(word, "cont")) {
        if (!start_scan(s, arg, wani_equal(word, "open"))) {
            mmm_bad_service_command(s);
        }
        return 1;
    }
    if (wani_equal(word, "g") || wani_equal(word, "game")) {
        uint32_t id = 0;
        if (!*arg || mmm_number(arg, &id)) {
            mmm_games(s, id);
        } else {
            mmm_bad_service_command(s);
        }
        return 1;
    }
    if (wani_equal(word, "system") || (wani_equal(word, "s") && m->screen == MAIN_SCREEN)) {
        mmm_ui_open_setup(s);
        return 1;
    }
    if (wani_equal(word, "pool") || (wani_equal(word, "p") && m->screen == MAIN_SCREEN)) {
        m->screen = FILER_SCREEN;
        mmm_file_enter(s, arg);
        return 1;
    }
    if (wani_equal(word, "board") || (wani_equal(word, "b") && m->screen == MAIN_SCREEN)) {
        if (*arg) {
            board_name(s, arg, 0);
        } else {
            m->parent = m->depth = 0;
            mmm_ui_boards(s, 0);
        }
        return 1;
    }
    return 0;
}

static void directory_command(Session *s, const WaniCommand *c) {
    MmmUi *m = &wani(s)->common;
    const char *word = c->word;
    char *arg = c->argument;
    int list = !*word || wani_equal(word, "l") || wani_equal(word, "dir");
    /* Board keys include case-sensitive scan exits, so they precede directory navigation. */
    if (m->screen == BOARD_SCREEN || m->screen == INDEX_SCREEN || m->screen == OPEN_SCREEN) {
        board_key(s, word, arg);
        return;
    }
    if (wani_equal(word, "q") || !strcmp(word, "..") || !strcmp(word, "/")) {
        navigate(s, !strcmp(word, "/") ? "/" : "..");
        return;
    }
    if (m->screen == NOTES_SCREEN) {
        if (wani_equal(word, "more") && m->next) {
            mmm_ui_boards(s, m->next);
        } else if (list) {
            mmm_ui_boards(s, 0);
        } else if (!*arg) {
            uint32_t row;
            if (mmm_number(word, &row) && row <= m->row_count) {
                board_id(s, m->rows[row - 1]);
            } else {
                board_name(s, word, m->parent);
            }
        } else {
            mmm_bad_service_command(s);
        }
        return;
    }
    if (m->screen == MAIN_SCREEN && list) {
        wani_menu(s, 1);
    } else if (!service(s, c)) {
        mmm_bad_service_command(s);
    }
}

void wani_line(Session *s, char *line) {
    if (raw_input(s, line)) {
        return;
    }
    WaniCommand c = wani_command(line);
    if (wani_equal(c.word, "ui")) {
        mmm_ui_choose_profile(s, c.argument);
        return;
    }
    if (!s->core.user) {
        login_command(s, &c);
        return;
    }
    /* Only unclaimed words fall through to the current virtual directory. */
    if (session_command(s, &c) || communication_command(s, &c) || profile_command(s, &c) ||
        personal_command(s, &c) || navigation_command(s, &c)) {
        return;
    }
    directory_command(s, &c);
}
