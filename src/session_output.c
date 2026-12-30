#define _POSIX_C_SOURCE 200809L
#include "editor_core.h"
#include "batch_protocol.h"
#include "list_navigation_protocol.h"
#include "traversal_protocol.h"
#include "editor_commands.h"
#include "editor_view.h"
#include "classic_input.h"
#include "command_word.h"
#include "terminal_pager.h"
#include "connector_protocol.h"
#include "runtime_limits.h"
#include "app_limits.h"
#include "session_internal.h"
#include "menu.h"
#include "session_display.h"
#include "chat.h"
#include "date_display.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <openssl/crypto.h>

void session_impl_page_clear(Session *s) {
    OPENSSL_cleanse(rtbbs(s)->presentation.page, sizeof(rtbbs(s)->presentation.page));
    rtbbs(s)->presentation.page_offset = 0;
    rtbbs(s)->presentation.help_page = 0;
}

void session_rtbbs_simple_notice(Session *s, DisplayScreen screen, MessageId legacy) {
    if (session_rtbbs_display_available(s)) {
        session_display_menu_or_notice(s, screen, NULL);
    } else {
        session_impl_queue_text(s, ui_text(&rtbbs(s)->presentation.ui, legacy));
    }
}

void session_rtbbs_page_prompt(Session *s) {
    if (session_rtbbs_display_available(s)) {
        session_display_menu_or_notice(s, DISPLAY_READER_MORE, NULL);
    } else {
        session_impl_queue_text(s, ui_text(&rtbbs(s)->presentation.ui, MSG_PAGER_MORE));
    }
}

void session_impl_page_next(Session *s) {
    char out[8192];
    int more =
        terminal_pager_render(rtbbs(s)->presentation.page, &rtbbs(s)->presentation.page_offset,
                              s->connection.columns, s->connection.rows, out, sizeof(out));
    if (more < 0) {
        session_abort(s);
        return;
    }
    session_impl_queue_text(s, out);
    if (more) {
        session_rtbbs_page_prompt(s);
    } else {
        session_impl_page_clear(s);
    }
}

static int page_lists(const Session *s) {
    return rtbbs_const(s)->presentation.pager_enabled && !rtbbs_const(s)->reading.reader.automatic;
}

static void queue_list_page(Session *s, const char *text) {
    snprintf(rtbbs(s)->presentation.page, sizeof(rtbbs(s)->presentation.page), "%s", text);
    rtbbs(s)->presentation.page_offset = 0;
    session_impl_page_next(s);
}

int session_rtbbs_display_available(const Session *s) {
    return rtbbs_const(s)->presentation.ui.enabled && !session_uses_connector(s);
}

/** Keep the chosen format visible through adapter preparation and synchronous submission.
 * The queue copies accepted requests before return, including the GAME list. */
void session_rtbbs_submit_reply(Session *s, BoardRequest *request, RtbbsReplyMode mode) {
    if (mode == RTBBS_DEFAULT_REPLY) {
        session_impl_submit(s, request);
        return;
    }
    const int saved = s->core.structured;
    if ((mode == RTBBS_DISPLAY_REPLY && session_rtbbs_display_available(s)) ||
        (mode == RTBBS_GAME_REPLY && !request->number && rtbbs(s)->presentation.game_menu)) {
        s->core.structured = 1;
    }
    session_impl_submit(s, request);
    s->core.structured = saved;
}

void session_rtbbs_submit_display(Session *s, BoardRequest *request) {
    session_rtbbs_submit_reply(s, request, RTBBS_DISPLAY_REPLY);
}

void session_rtbbs_queue_display(Session *s, const char *text, int paginate) {
    if (paginate) {
        queue_list_page(s, text);
    } else {
        session_impl_queue_text(s, text);
    }
}

static const char *tree_indent(unsigned depth) {
    static const char spaces[] = "                        ";
    return spaces + sizeof(spaces) - 1 - 2 * (depth > 12 ? 12 : depth);
}

static int catalog_header(const OperationPage *page, DisplayListKind *kind, DisplayListView *view,
                          unsigned *count) {
    switch (page->kind) {
    case OPERATION_PAGE_MEMBERS:
        *kind = DISPLAY_MEMBER_ROWS;
        view->next = page->data.members.next;
        *count = page->data.members.count;
        break;
    case OPERATION_PAGE_ARTICLE_AUDIT:
        *kind = DISPLAY_AUDIT_ROWS;
        view->next = page->data.article_audit.next;
        view->parent = page->data.article_audit.article;
        view->audit_actor = page->data.article_audit.actor;
        *count = page->data.article_audit.count;
        break;
    case OPERATION_PAGE_BOARDS:
        *kind = DISPLAY_BOARD_ROWS;
        view->next = page->data.boards.next;
        *count = page->data.boards.count;
        break;
    case OPERATION_PAGE_TREE:
        *kind = DISPLAY_TREE_ROWS;
        view->next = page->data.tree.next;
        view->parent = page->data.tree.root;
        *count = page->data.tree.count;
        break;
    default:
        return 0;
    }
    return 1;
}

/* Rows borrow both the operation page and the caller's audit date buffers until rendering. */
static int catalog_rows(const OperationPage *page, unsigned count, DisplayListRow *rows,
                        char dates[][40]) {
    if (count > DISPLAY_LIST_MAX) {
        return 0;
    }
    for (unsigned i = 0; i < count; i++) {
        if (page->kind == OPERATION_PAGE_MEMBERS) {
            const MemberSummary *member = &page->data.members.rows[i];
            rows[i] = (DisplayListRow){.id = member->id, .author = member->name, .member = member};
        } else if (page->kind == OPERATION_PAGE_ARTICLE_AUDIT) {
            const ArticleAuditRow *event = &page->data.article_audit.rows[i];
            rows[i] = (DisplayListRow){
                .audit = event,
                .id = event->target,
                .number = event->sequence,
                .author = event->actor_name,
                .date =
                    date_display_local(event->time, dates[i], sizeof(dates[i])) ? dates[i] : NULL};
        } else if (page->kind == OPERATION_PAGE_BOARDS) {
            rows[i] = (DisplayListRow){.board = &page->data.boards.rows[i],
                                       .number = i + 1,
                                       .indent = tree_indent(page->data.boards.rows[i].depth)};
        } else if (page->kind == OPERATION_PAGE_TREE) {
            const ArticleTreePage *tree = &page->data.tree;
            rows[i] = (DisplayListRow){.article = &tree->rows[i].summary,
                                       .depth = tree->rows[i].depth,
                                       .indent = tree_indent(tree->rows[i].depth)};
        } else {
            return 0;
        }
    }
    return 1;
}

int session_rtbbs_catalog_display(Session *s, const OperationPage *page) {
    DisplayListKind kind;
    DisplayListView view = {.show_footer = 1};
    unsigned count;
    if (!session_rtbbs_display_available(s) || !catalog_header(page, &kind, &view, &count)) {
        return 0;
    }
    DisplayListRow rows[DISPLAY_LIST_MAX];
    char dates[DISPLAY_LIST_MAX][40];
    char text[CONTENT_DISPLAY];
    int paginate = page_lists(s);
    if (!catalog_rows(page, count, rows, dates) ||
        !session_display_render_list(s, kind, view, rows, count, !paginate, text, sizeof(text))) {
        /* Boards and trees can fall back to the original response. */
        if (kind == DISPLAY_BOARD_ROWS || kind == DISPLAY_TREE_ROWS) {
            return 0;
        }
        session_display_unavailable(s);
        return 1;
    }
    Ui *ui = &rtbbs(s)->presentation.ui;
    ui->next = view.next;
    if (kind == DISPLAY_AUDIT_ROWS) {
        ui->view = UI_AUDIT;
        ui->audit_article = view.parent;
        ui->audit_actor = view.audit_actor;
    } else if (kind == DISPLAY_TREE_ROWS) {
        ui->view = UI_TREE;
        ui->tree = view.parent;
    } else {
        ui->view = kind == DISPLAY_MEMBER_ROWS ? UI_MEMBERS : UI_BOARDS;
    }
    session_rtbbs_queue_display(s, text, paginate);
    return 1;
}

static int history_date(Session *s, uint64_t stamp, char text[80]) {
    return date_display_local(stamp, text, 80) ||
           session_display_label(s, DISPLAY_GUIDE_RT_HISTORY_EMPTY, text, 80);
}

int session_rtbbs_board_history_display(Session *s, const CatalogHistory *history) {
    if (!session_rtbbs_display_available(s) || history->count > DISPLAY_LIST_MAX) {
        return 0;
    }
    DisplayListRow rows[DISPLAY_LIST_MAX];
    char dates[DISPLAY_LIST_MAX][80];
    for (unsigned i = 0; i < history->count; i++) {
        const CatalogChange *change = &history->rows[i];
        if (!history_date(s, change->time, dates[i])) {
            session_display_unavailable(s);
            return 1;
        }
        rows[i] = (DisplayListRow){.id = change->sequence,
                                   .parent = change->actor,
                                   .date = dates[i],
                                   .description = change->specification};
    }
    char text[CONTENT_DISPLAY];
    int paginate = page_lists(s);
    const DisplayListView view = {.next = history->next, .show_footer = 1};
    if (!session_display_render_list(s, DISPLAY_BOARD_HISTORY_ROWS, view, rows, history->count,
                                     !paginate, text, sizeof(text))) {
        return 0;
    }
    session_rtbbs_queue_display(s, text, paginate);
    return 1;
}

int session_rtbbs_board_access_display(Session *s, const BoardAccessPage *page) {
    if (!session_rtbbs_display_available(s) || page->count > DISPLAY_LIST_MAX) {
        return 0;
    }
    DisplayListRow rows[DISPLAY_LIST_MAX];
    char dates[DISPLAY_LIST_MAX][80], text[DISPLAY_OUTPUT_MAX];
    for (unsigned i = 0; i < page->count; i++) {
        const BoardAccessRecord *r = &page->rows[i];
        if (!history_date(s, r->time, dates[i])) {
            session_display_unavailable(s);
            return 1;
        }
        rows[i] = (DisplayListRow){.number = r->sequence,
                                   .id = r->article,
                                   .parent = r->user,
                                   .date = dates[i],
                                   .active = r->kind == 'P'};
    }
    int paginate = page_lists(s);
    const DisplayListView view = {.parent = page->board, .next = page->next, .show_footer = 1};
    if (!session_display_render_list(s, DISPLAY_BOARD_ACCESS_ROWS, view, rows, page->count,
                                     !paginate, text, sizeof(text))) {
        return 0;
    }
    session_rtbbs_queue_display(s, text, paginate);
    return 1;
}

int session_rtbbs_download_display(Session *s, const OperationPage *page) {
    int history = page->kind == OPERATION_PAGE_DOWNLOAD_HISTORY;
    if ((!history && page->kind != OPERATION_PAGE_DOWNLOAD_STATS) ||
        !session_rtbbs_display_available(s)) {
        return 0;
    }
    const DownloadHistory *log = &page->data.download_history;
    const DownloadStats *stats = &page->data.download_stats;
    size_t count = history ? log->count : stats->count;
    DisplayListRow rows[DISPLAY_LIST_MAX];
    char dates[DISPLAY_LIST_MAX][80], text[DISPLAY_OUTPUT_MAX];
    if (count > DISPLAY_LIST_MAX) {
        return 0;
    }
    for (size_t i = 0; i < count; i++) {
        if (history) {
            const DownloadHistoryRow *r = &log->rows[i];
            if (!history_date(s, r->at, dates[i])) {
                session_display_unavailable(s);
                return 1;
            }
            rows[i] = (DisplayListRow){.sequence = r->sequence,
                                       .id = r->file,
                                       .size = r->size,
                                       .author = r->subject,
                                       .date = dates[i],
                                       .protocol = r->protocol};
        } else {
            rows[i] =
                (DisplayListRow){.id = stats->rows[i].file, .downloads = stats->rows[i].count};
        }
    }
    const DisplayListView view = {.next = history ? (uint32_t)log->next : stats->next,
                                  .show_footer = 1};
    const int paginate = page_lists(s);
    if (session_display_render_list(
            s, history ? DISPLAY_DOWNLOAD_HISTORY_ROWS : DISPLAY_DOWNLOAD_STATS_ROWS, view, rows,
            count, !paginate, text, sizeof(text))) {
        session_rtbbs_queue_display(s, text, paginate);
    } else {
        session_impl_queue_text(
            s, message_text(session_ui_snapshot(s).language, MSG_MENU_UNAVAILABLE));
    }
    return 1;
}

/* The list renderer borrows the formatted dates until the entire page
 * has been rendered. Keep the storage with its row in the caller. */
typedef struct {
    DisplayActivityView view;
    char date[80];
    char logout[80];
} ActivityRow;

static int session_history_row(Session *s, const UserlogSessionRow *source, ActivityRow *row) {
    if (!history_date(s, source->login_at, row->date) ||
        !history_date(s, source->logout_at, row->logout)) {
        return 0;
    }
    row->view = (DisplayActivityView){.connection = source->connection,
                                      .member = source->user,
                                      .seconds = source->seconds,
                                      .count = source->ordinal,
                                      .date = row->date,
                                      .logout = row->logout,
                                      .transport = source->transport,
                                      .online = source->logout_at == 0};
    return 1;
}

static int activity_log_row(Session *s, const UserlogRow *source, ActivityRow *row) {
    if (!history_date(s, source->at, row->date)) {
        return 0;
    }
    row->view = (DisplayActivityView){.id = source->id,
                                      .connection = source->connection,
                                      .member = source->user,
                                      .seconds = source->seconds,
                                      .date = row->date,
                                      .event = source->kind};
    return 1;
}

int session_display_activity_page(Session *s, const OperationPage *page) {
    const int classic = s->ui_binding.active == session_ui_rtbbs();
    if (classic && !session_rtbbs_display_available(s)) {
        return 0;
    }
    if (page->kind == OPERATION_PAGE_USERSTATS) {
        const UserlogReport *stats = &page->data.userlog;
        char date[80];
        if (!history_date(s, stats->last, date)) {
            session_display_unavailable(s);
            return 1;
        }
        const DisplayActivityView activity = {
            .member = stats->user, .seconds = stats->seconds, .count = stats->logins, .date = date};
        const DisplayListRow row = {.activity = &activity};
        session_display_menu_or_notice(s, DISPLAY_ACTIVITY_STATS, &(DisplayMenuView){.row = &row});
        return 1;
    }
    const int table = page->kind == OPERATION_PAGE_USERTABLE;
    if (!table && page->kind != OPERATION_PAGE_USERLOG) {
        return 0;
    }
    const unsigned count = table ? page->data.usertable.count : page->data.userlog.count;
    if (count > DISPLAY_LIST_MAX) {
        return 0;
    }

    ActivityRow activity[DISPLAY_LIST_MAX];
    DisplayListRow rows[DISPLAY_LIST_MAX];
    for (unsigned i = 0; i < count; i++) {
        int ready = table ? session_history_row(s, &page->data.usertable.rows[i], &activity[i])
                          : activity_log_row(s, &page->data.userlog.rows[i], &activity[i]);
        if (!ready) {
            session_display_unavailable(s);
            return 1;
        }
        rows[i] = (DisplayListRow){.activity = &activity[i].view};
    }
    const DisplayListKind kind = table ? DISPLAY_ACTIVITY_TABLE_ROWS : DISPLAY_ACTIVITY_LOG_ROWS;
    const DisplayListView view = {.next =
                                      table ? page->data.usertable.next : page->data.userlog.next,
                                  .show_footer = !table,
                                  .timezone = date_zone()};
    const int paginate = classic && page_lists(s);
    char text[CONTENT_DISPLAY];
    if (session_display_render_list(s, kind, view, rows, count, !paginate, text, sizeof(text))) {
        session_rtbbs_queue_display(s, text, paginate);
    } else {
        session_display_unavailable(s);
    }
    return 1;
}

/* Only complete replies that do not update the legacy UI view belong here. */
static int emit_stateless_reply(Session *s, const char *text) {
    typedef struct {
        const char *reply;
        DisplayScreen screen;
    } ReplyScreen;
    static const ReplyScreen messages[] = {
        {"ERR vault disabled\r\n", DISPLAY_GUIDE_RT_ERR_VAULT_DISABLED},
        {"ERR vault client\r\n", DISPLAY_GUIDE_RT_ERR_VAULT_CLIENT},
        {"ERR vault limit\r\n", DISPLAY_GUIDE_RT_ERR_VAULT_LIMIT},
        {"ERR audit cursor\r\n", DISPLAY_GUIDE_RT_ERR_AUDIT_CURSOR},
        {"ERR audit filter\r\n", DISPLAY_GUIDE_RT_ERR_AUDIT_FILTER},
        {"ERR member number\r\n", DISPLAY_GUIDE_RT_ERR_MEMBER_NUMBER},
        {"ERR vault denied\r\n", DISPLAY_GUIDE_RT_ERR_VAULT_DENIED},
        {"ERR no file\r\n", DISPLAY_GUIDE_RT_ERR_NO_FILE},
        {"ERR vault busy\r\n", DISPLAY_GUIDE_RT_ERR_VAULT_BUSY},
        {"ERR vault storage\r\n", DISPLAY_GUIDE_RT_ERR_VAULT_STORAGE},
        {"ERR vault log storage\r\n", DISPLAY_GUIDE_RT_ERR_VAULT_LOG_STORAGE},
        {"ERR vault syntax\r\n", DISPLAY_GUIDE_RT_ERR_VAULT_SYNTAX},
        {"ERR command\r\n", DISPLAY_ERROR_COMMAND},
        {"ERR login required\r\n", DISPLAY_ERROR_LOGIN},
        {"ERR admin required\r\n", DISPLAY_ERROR_ADMIN},
        {"ERR feature disabled\r\n", DISPLAY_ERROR_FEATURE},
        {"PASSWORD\r\n", DISPLAY_AUTH_PASSWORD_ENTER},
        {"CURRENT PASSWORD\r\n", DISPLAY_AUTH_PASSWORD_CURRENT},
        {"NEW PASSWORD\r\n", DISPLAY_AUTH_PASSWORD_NEW},
        {"CONFIRM PASSWORD\r\n", DISPLAY_AUTH_PASSWORD_CONFIRM},
        {"BOARD PASSWORD\r\n", DISPLAY_AUTH_BOARD_PASSWORD},
        {"ERR authentication\r\n", DISPLAY_AUTH_FAILED},
        {"ERR password 8..128 bytes\r\n", DISPLAY_AUTH_PASSWORD_LENGTH},
        {"ERR password mismatch\r\n", DISPLAY_AUTH_PASSWORD_MISMATCH},
        {"ERR password unchanged\r\n", DISPLAY_AUTH_PASSWORD_UNCHANGED},
        {"ERR password change\r\n", DISPLAY_AUTH_PASSWORD_CHANGE_FAILED},
        {"PASSWORD CHANGED\r\n", DISPLAY_AUTH_PASSWORD_CHANGED},
        {"CANCELLED\r\n", DISPLAY_OPERATION_CANCELLED},
    };
    static const ReplyScreen notices[] = {
        {"SCAN END\r\n", DISPLAY_GUIDE_RT_SCAN_END},
        {"NO UNREAD\r\n", DISPLAY_GUIDE_RT_NO_UNREAD},
        {"NEXTBOARD NONE\r\n", DISPLAY_GUIDE_RT_NEXTBOARD_NONE},
        {"BOARD OPTIONS SAVED\r\n", DISPLAY_BOARD_OPTIONS_SAVED},
        {"BOARD PASSWORD SAVED\r\n", DISPLAY_BOARD_PASSWORD_SAVED},
        {"BOARD INFO SAVED\r\n", DISPLAY_BOARD_INFO_SAVED},
        {"BOARD DELETED\r\n", DISPLAY_BOARD_DELETED},
        {"BOARD TREE DELETED\r\n", DISPLAY_BOARD_TREE_DELETED},
    };
    /* Notices provide their own unavailable message. Other replies fall back to ui_format. */
    for (size_t i = 0; i < sizeof(notices) / sizeof(*notices); i++) {
        if (strcmp(text, notices[i].reply)) {
            continue;
        }
        if (notices[i].screen == DISPLAY_GUIDE_RT_NO_UNREAD) {
            session_impl_queue_text(s, "\r\n");
        }
        session_display_menu_or_notice(s, notices[i].screen, NULL);
        return 1;
    }
    for (size_t i = 0; i < sizeof(messages) / sizeof(*messages); i++) {
        if (!strcmp(text, messages[i].reply)) {
            return session_display_emit(s, messages[i].screen);
        }
    }
    return 0;
}

void session_rtbbs_emit(Session *s, const char *text) {
    if (!rtbbs(s)->presentation.ui.enabled) {
        session_impl_queue_text(s, text);
        return;
    }
    if (session_rtbbs_display_available(s) && emit_stateless_reply(s, text)) {
        return;
    }
    UiReplyRenderer renderer = NULL;
    if (session_rtbbs_display_available(s) && !s->connection.door && !s->connection.zmodem &&
        !s->connection.binary) {
        renderer = session_display_rtbbs_reply;
    }
    char formatted[CONTENT_DISPLAY];
    if (!ui_format_with_renderer(&rtbbs(s)->presentation.ui, text, formatted, sizeof(formatted),
                                 renderer, s)) {
        session_abort(s);
        return;
    }
    session_rtbbs_queue_display(s, formatted, page_lists(s) && terminal_pager_response(text));
}

static const char *legacy_menu(Session *s) {
    char hints[8192] = "";
    int admin = s->core.user && s->core.admin;
    if (admin && !session_display_render(s, DISPLAY_RT_LOGIN_ADMIN, 0, hints, sizeof(hints))) {
        return NULL;
    }
    if (s->core.user && s->core.sigop) {
        size_t used = strlen(hints);
        if (!session_display_render(s, DISPLAY_RT_MENU_SIGOP_HINT, 0, hints + used,
                                    sizeof(hints) - used)) {
            return NULL;
        }
    }
    return ui_menu(&rtbbs(s)->presentation.ui, admin, hints);
}

static void queue_legacy_menu(Session *s, const char *text) {
    if (rtbbs(s)->presentation.ui.enabled && !s->connection.binary && s->connection.columns >= 20 &&
        s->connection.columns < 80) {
        session_menu_wrap(s, text);
    } else {
        session_impl_queue_text(s, text);
    }
}

static MenuSection current_section(const Session *s) {
    const SessionRtbbsState *state = rtbbs_const(s);
    switch (state->presentation.classic_area) {
    case CM_BOARD:
        return state->presentation.ui.view == UI_ARTICLE ? MENU_SECTION_READER : MENU_SECTION_BOARD;
    case CM_SETTINGS:
        return MENU_SECTION_SETTINGS;
    case CM_PROFILE:
        return MENU_SECTION_PROFILE;
    default:
        return s->core.admin ? MENU_SECTION_ADMIN : MENU_SECTION_SIGOP;
    }
}

static void show_section(Session *s, MenuSection part) {
    static const struct {
        DisplayScreen screen;
        const char *help;
    } sections[] = {
        [MENU_SECTION_BOARD] = {DISPLAY_BOARD_MENU, "READ"},
        [MENU_SECTION_READER] = {DISPLAY_READER_MENU, "READ"},
        [MENU_SECTION_SETTINGS] = {DISPLAY_SETTINGS_MENU, "SETTINGS"},
        [MENU_SECTION_PROFILE] = {DISPLAY_PROFILE_MENU, "PROFILE"},
        [MENU_SECTION_ADMIN] = {DISPLAY_ADMIN_MENU, "ADMIN"},
        [MENU_SECTION_SIGOP] = {DISPLAY_SIGOP_MENU, "SIGOP"},
    };
    if (session_display_emit(s, sections[part].screen)) {
        return;
    }
    const char *text = menu_section_text(rtbbs(s)->presentation.ui.language, part);
    if (text) {
        queue_legacy_menu(s, text);
    } else {
        session_rtbbs_help(s, sections[part].help);
    }
}

void session_rtbbs_menu(Session *s, int explicit_request) {
    if (rtbbs(s)->presentation.classic_area) {
        show_section(s, current_section(s));
        return;
    }
    if (explicit_request || !rtbbs(s)->presentation.menu_mode ||
        (rtbbs(s)->presentation.menu_mode == 1 && !rtbbs(s)->presentation.menu_shown)) {
        if (!session_display_emit(s, DISPLAY_MAIN_MENU)) {
            const char *text = legacy_menu(s);
            if (!text) {
                session_impl_queue_text(s,
                                        ui_text(&rtbbs(s)->presentation.ui, MSG_MENU_UNAVAILABLE));
                session_rtbbs_help(s, "");
            } else {
                queue_legacy_menu(s, text);
            }
        }
        session_ui_menu_hint(s);
        if (s->core.user) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_RT_TOPIC_HINT, NULL);
        }
    }
    rtbbs(s)->presentation.menu_shown = 1;
}

void session_rtbbs_file_prompt(Session *s, int input) {
    static const DisplayScreen prompts[] = {
        [CI_FILE_ACTION] = DISPLAY_FILE_ACTION,    [CI_FILE_DESC] = DISPLAY_FILE_DESCRIPTION,
        [CI_FILE_DELETE] = DISPLAY_FILE_DELETE,    [CI_BATCH] = DISPLAY_FILE_BATCH_MENU,
        [CI_BATCH_ADD] = DISPLAY_BATCH_FILE_ID,    [CI_BATCH_REMOVE] = DISPLAY_BATCH_FILE_ID,
        [CI_BATCH_MATCH] = DISPLAY_BATCH_MATCH,    [CI_BATCH_CLEAR] = DISPLAY_BATCH_CLEAR,
        [CI_BATCH_COPY] = DISPLAY_BATCH_COPY,      [CI_DATE] = DISPLAY_VAULT_DATE,
        [CI_DOWNLOAD] = DISPLAY_VAULT_DOWNLOAD,    [CI_UPLOAD] = DISPLAY_VAULT_UPLOAD,
        [CI_PROTOCOL] = DISPLAY_TRANSFER_PROTOCOL, [CI_SEND_PROTOCOL] = DISPLAY_TRANSFER_PROTOCOL,
        [CI_FILENAME] = DISPLAY_TRANSFER_FILENAME, [CI_FILESIZE] = DISPLAY_TRANSFER_SIZE};
    rtbbs(s)->presentation.classic_input = input;
    session_display_menu_or_notice(s, prompts[input], NULL);
}

static const char *prompt_area(const SessionRtbbsState *state) {
    switch (state->presentation.classic_area) {
    case CM_BOARD:
        return state->presentation.ui.view == UI_ARTICLE ? "READ" : "BOARD";
    case CM_SETTINGS:
        return "INSTALL";
    case CM_PROFILE:
        return "PROFILE";
    default:
        return "MAIN";
    }
}

static int at_command_prompt(const SessionRtbbsState *state) {
    return !state->editor.editing && !state->auth.password_mode && !state->presentation.ui.input;
}

static void rtbbs_terminal_input_prompt(Session *s) {
    const SessionRtbbsState *state = rtbbs_const(s);
    const Ui *ui = &state->presentation.ui;
    DisplayScreen screen;
    if (state->auth.password_mode) {
        screen = DISPLAY_AUTH_PASSWORD_PROMPT;
    } else if (ui->input == UI_SEARCH_INPUT) {
        screen = DISPLAY_RT_INPUT_SEARCH;
    } else if (state->editor.editing) {
        screen = DISPLAY_EDITOR_BODY_PROMPT;
    } else if (ui->input == UI_LOGIN || ui->input == UI_REGISTER) {
        screen = DISPLAY_RT_INPUT_NAME;
    } else if (ui->input == UI_POST || ui->input == UI_REPLY) {
        screen = ui->input == UI_REPLY ? DISPLAY_RT_INPUT_REPLY : DISPLAY_RT_INPUT_POST;
    } else {
        const DisplayMenuView view = {.prompt_area = ui->input ? NULL : prompt_area(state),
                                      .prompt_user =
                                          s->core.user ? s->core.username : s->core.guest_handle,
                                      .prompt_board = ui->board_title,
                                      .prompt_board_id = s->core.board,
                                      .prompt_article_id = s->core.current};
        if (!session_display_emit_menu(s, DISPLAY_RT_INPUT_LOCATION, &view)) {
            session_display_unavailable(s);
            session_impl_queue_text(s, "\r\n[?] > ");
        }
        return;
    }
    if (!session_display_emit(s, screen)) {
        session_display_unavailable(s);
        session_impl_queue_text(s, state->auth.password_mode ? ui_text(ui, MSG_PROMPT_PASSWORD)
                                                             : "> ");
    }
}

static void legacy_input_prompt(Session *s) {
    const SessionRtbbsState *state = rtbbs_const(s);
    const Ui *ui = &state->presentation.ui;
    char text[512];
    size_t prefix = 0;
    if (at_command_prompt(state)) {
        const char *area = prompt_area(state);
        int written = snprintf(text, sizeof(text), "%s ", area);
        if (written < 0 || (size_t)written >= sizeof(text)) {
            session_display_unavailable(s);
            return;
        }
        prefix = (size_t)written;
    }
    if (state->auth.password_mode && session_display_emit(s, DISPLAY_AUTH_PASSWORD_PROMPT)) {
        return;
    }
    const char *name = s->core.user ? s->core.username : s->core.guest_handle;
    if (!s->core.user && !*name) {
        name = ui_text(ui, MSG_GUEST);
    }
    /* One write: asynchronous notices redraw pending terminal input once. */
    ui_prompt(ui, s->core.board, s->core.current, name, state->editor.editing,
              state->auth.password_mode, text + prefix, sizeof(text) - prefix);
    session_impl_queue_text(s, text);
}

static int prompt_ready(const Session *s, const SessionRtbbsState *state) {
    if (state->reading.reader.automatic || session_binary_output(s) ||
        state->conversation.memo_input || state->auth.application.step ||
        (state->editor.editing && state->editor.editor_input == RT_EDITOR_QUERY)) {
        return 0;
    }
    return !state->conversation.chatting && state->presentation.ui.enabled && s->core.active &&
           !s->core.pending && !s->core.closing && !s->core.wake && !state->presentation.page[0];
}

/* These screens can redraw an outstanding selection even while classic input is active. */
static int selection_prompt(Session *s, const SessionRtbbsState *state) {
    if (state->presentation.game_menu && !state->editor.editing && !state->auth.password_mode) {
        session_display_menu_or_notice(s, DISPLAY_GAME_PROMPT, NULL);
        return 1;
    }
    if (state->conversation.gather.mode) {
        session_display_menu_or_notice(
            s, state->conversation.gather.cursor ? DISPLAY_GATHER_MORE : DISPLAY_GATHER_PROMPT,
            NULL);
        return 1;
    }
    int input = state->presentation.classic_input;
    if (!state->files.vault_mode || !at_command_prompt(state) ||
        (input && input != CI_FILE_ACTION && input != CI_BATCH)) {
        return 0;
    }
    if (!state->files.batch_screen && !state->files.file_selected) {
        return 0;
    }
    session_rtbbs_file_prompt(s, state->files.batch_screen ? CI_BATCH : CI_FILE_ACTION);
    return 1;
}

/* A line number prefixes the normal body prompt, unlike a complete editor question. */
static int editor_prompt(Session *s, const SessionRtbbsState *state) {
    if (state->editor.editor_confirm || state->editor.editor_upload_question) {
        return 1;
    }
    if (state->editor.editor_line && !state->editor.editor_input) {
        session_rtbbs_simple_notice(s, DISPLAY_EDITOR_PROMPT, MSG_EDITOR_PROMPT);
        return 1;
    }
    if (!state->editor.editor_numbers) {
        return 0;
    }
    unsigned next =
        state->editor.editor_line ? state->editor.editor_at : session_impl_editor_count(s) + 1;
    if (session_rtbbs_display_available(s)) {
        const DisplayListRow row = {.number = next};
        session_display_menu_or_notice(s, DISPLAY_EDITOR_NEXT_LINE,
                                       &(DisplayMenuView){.row = &row});
    } else {
        char number[40];
        snprintf(number, sizeof(number), "%u ", next);
        session_impl_queue_text(s, number);
    }
    return 0;
}

void session_rtbbs_prompt(Session *s) {
    const SessionRtbbsState *state = rtbbs_const(s);
    if (!prompt_ready(s, state) || selection_prompt(s, state) ||
        state->presentation.classic_input) {
        return;
    }
    if (state->editor.editing && editor_prompt(s, state)) {
        return;
    }
    if (state->files.vault_mode && at_command_prompt(state)) {
        session_display_menu_or_notice(s, DISPLAY_VAULT_PROMPT, NULL);
        return;
    }
    if (state->mail_state.mail_input || state->mail_state.mail.delete_id ||
        (state->mail_state.mail_mode && !state->editor.editing && !state->auth.password_mode)) {
        session_rtbbs_mail_prompt(s);
        return;
    }
    if (state->reading.reader.active && !state->reading.reader.automatic) {
        session_rtbbs_simple_notice(s, DISPLAY_SCAN_CONTINUE, MSG_SCAN_HINT);
    }
    if (at_command_prompt(state) && !state->reading.reader.active &&
        state->presentation.ui.view == UI_HOME) {
        session_impl_show_menu(s, 0);
    }
    if (session_rtbbs_display_available(s)) {
        rtbbs_terminal_input_prompt(s);
    } else {
        legacy_input_prompt(s);
    }
}

typedef struct {
    const char *name;
    MessageId message;
    DisplayScreen screen;
} HelpTopic;

static const HelpTopic *help_topic(const char *key) {
    static const HelpTopic topics[] = {
        {"INDEX", MSG_HELP_INDEX, DISPLAY_HELP_INDEX},
        {"READ", MSG_HELP_READ, DISPLAY_HELP_READ},
        {"UNREAD", MSG_HELP_UNREAD, DISPLAY_HELP_UNREAD},
        {"POST", MSG_HELP_POST, DISPLAY_HELP_POST},
        {"DRAFT", MSG_HELP_DRAFT, DISPLAY_HELP_DRAFT},
        {"SETTINGS", MSG_HELP_SETTINGS, DISPLAY_HELP_SETTINGS},
        {"ACCOUNT", MSG_HELP_ACCOUNT, DISPLAY_HELP_ACCOUNT},
        {"ADMIN", MSG_HELP_ADMIN, DISPLAY_HELP_ADMIN},
        {"CONTENT", MSG_HELP_CONTENT, DISPLAY_HELP_CONTENT},
        {"PROFILE", MSG_HELP_PROFILE, DISPLAY_HELP_PROFILE},
        {"FILES", MSG_HELP_FILES, DISPLAY_HELP_FILES},
        {"CHAT", MSG_HELP_CHAT, DISPLAY_HELP_CHAT},
        {"MAIL", MSG_HELP_MAIL, DISPLAY_HELP_MAIL},
        {"GATHER", MSG_HELP_GATHER, DISPLAY_HELP_GATHER},
        {"LINECONF", MSG_HELP_LINECONF, DISPLAY_HELP_LINECONF},
        {"SIGOP", MSG_HELP_SIGOP, DISPLAY_HELP_SIGOP},
        {"EDITOR", MSG_EDITOR_HELP, DISPLAY_HELP_EDITOR},
        {"ADMINMEMBERS", MSG_HELP_ADMINMEMBERS, DISPLAY_HELP_ADMIN_MEMBERS},
        {"ADMINBOARDS", MSG_HELP_ADMINBOARDS, DISPLAY_HELP_ADMIN_BOARDS},
        {"ADMINFILES", MSG_HELP_ADMINFILES, DISPLAY_HELP_ADMIN_FILES},
        {"ADMINCONNECTIONS", MSG_HELP_ADMINCONNECTIONS, DISPLAY_HELP_ADMIN_CONNECTIONS},
        {"ADMINSTORAGE", MSG_HELP_ADMINSTORAGE, DISPLAY_HELP_ADMIN_STORAGE},
    };
    static const HelpTopic unknown = {NULL, MSG_HELP_UNKNOWN, DISPLAY_RTBBS_HELP_UNKNOWN};
    if (key) {
        for (size_t i = 0; i < sizeof(topics) / sizeof(*topics); i++) {
            if (!strcmp(key, topics[i].name)) {
                return &topics[i];
            }
        }
    }
    return &unknown;
}

/* An oversized topic still gets the unknown-topic response, without paging or file lookup. */
static const char *help_key(const char *topic, char *key, size_t capacity) {
    size_t n = strlen(topic);
    if (n >= capacity) {
        return NULL;
    }
    if (!n) {
        return "INDEX";
    }
    command_upper_bytes(key, topic, n + 1);
    return !strcmp(key, "TALK") ? "CHAT" : key;
}

static void omit_admin_link(char *index) {
    char *entry = strstr(index, "HELP ADMIN");
    if (!entry) {
        return;
    }
    char *end = strstr(entry, "\r\n");
    if (end) {
        memmove(entry, end + 2, strlen(end + 2) + 1);
    } else {
        *entry = 0;
    }
}

static int help_index(Session *s, const char *text, int paginate, char *out, size_t capacity) {
    snprintf(out, capacity, "%s", text);
    if (!s->core.admin) {
        omit_admin_link(out);
        if (!s->core.sigop) {
            return 1;
        }
    }
    size_t have = strlen(out);
    if (session_rtbbs_display_available(s)) {
        return session_display_render(s, DISPLAY_GUIDE_RT_SIGOP_HELP_LINK, !paginate, out + have,
                                      capacity - have);
    }
    snprintf(out + have, capacity - have, "%s",
             ui_text(&rtbbs(s)->presentation.ui, MSG_HELP_SIGOP_LINK));
    return 1;
}

static void help_end(Session *s, int raw_end) {
    if (raw_end && !rtbbs(s)->presentation.ui.enabled) {
        session_impl_queue_text(s, "END HELP\r\n");
    }
}

static void show_rtbbs_help(Session *s, const char *topic, int page, int raw_end) {
    char buffer[32];
    const char *key = help_key(topic, buffer, sizeof(buffer));
    const HelpTopic *entry = help_topic(key);
    if ((key && !strncmp(key, "ADMIN", 5) && !s->core.admin) ||
        (entry->message == MSG_HELP_SIGOP && !s->core.admin && !s->core.sigop)) {
        session_impl_emit(s, "ERR admin required\r\n");
        help_end(s, raw_end);
        return;
    }
    const Ui *ui = &rtbbs(s)->presentation.ui;
    const char *text = key ? help_text(ui->language, key) : NULL;
    const int paginate = page && key && rtbbs(s)->presentation.pager_enabled;
    char resource[DISPLAY_OUTPUT_MAX];
    if (session_rtbbs_display_available(s)) {
        if (session_display_render_help(s, entry->screen, text != NULL, help_explicit(), !paginate,
                                        resource, sizeof(resource))) {
            text = resource;
        } else if (!text) {
            session_display_unavailable(s);
            return;
        }
    } else if (!text) {
        text = ui_text(ui, entry->message);
    }
    char filtered[CONTENT_DISPLAY];
    if (entry->message == MSG_HELP_INDEX) {
        if (!help_index(s, text, paginate, filtered, sizeof(filtered))) {
            session_display_unavailable(s);
            return;
        }
        text = filtered;
    }
    if (ui->enabled && paginate) {
        rtbbs(s)->presentation.help_page = 1;
        queue_list_page(s, text);
    } else {
        session_impl_queue_text(s, text);
        help_end(s, raw_end);
    }
}

void session_rtbbs_help(Session *s, const char *topic) {
    show_rtbbs_help(s, topic, 1, 1);
}

void session_rtbbs_help_inline(Session *s, const char *topic, int raw_end) {
    show_rtbbs_help(s, topic, 0, raw_end);
}
