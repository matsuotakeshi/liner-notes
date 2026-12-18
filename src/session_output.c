#define _POSIX_C_SOURCE 200809L
#include "editor_core.h"
#include "batch_protocol.h"
#include "list_navigation_protocol.h"
#include "traversal_protocol.h"
#include "editor_commands.h"
#include "editor_view.h"
#include "classic_input.h"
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
    if (session_rtbbs_display_available(s))
        session_display_menu_or_notice(s, screen, NULL);
    else
        session_impl_queue_text(s, ui_text(&rtbbs(s)->presentation.ui, legacy));
}

void session_rtbbs_page_prompt(Session *s) {
    if (session_rtbbs_display_available(s))
        session_display_menu_or_notice(s, DISPLAY_READER_MORE, NULL);
    else
        session_impl_queue_text(s, ui_text(&rtbbs(s)->presentation.ui, MSG_PAGER_MORE));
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
    if (more)
        session_rtbbs_page_prompt(s);
    else
        session_impl_page_clear(s);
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
    return rtbbs_const(s)->presentation.ui.enabled && !s->connection.legacy_connector &&
           !*s->connection.connector_token;
}

void session_rtbbs_submit_display(Session *s, BoardRequest *request) {
    int structured = s->core.structured;
    if (session_rtbbs_display_available(s))
        s->core.structured = 1;
    session_impl_submit(s, request);
    s->core.structured = structured;
}

void session_rtbbs_queue_display(Session *s, const char *text, int paginate) {
    if (paginate)
        queue_list_page(s, text);
    else
        session_impl_queue_text(s, text);
}

static const char *tree_indent(unsigned depth) {
    static const char spaces[] = "                        ";
    return spaces + sizeof(spaces) - 1 - 2 * (depth > 12 ? 12 : depth);
}

int session_rtbbs_catalog_display(Session *s, const OperationPage *page) {
    if (!session_rtbbs_display_available(s))
        return 0;
    DisplayListKind kind;
    DisplayListView view = {.show_footer = 1};
    DisplayListRow rows[DISPLAY_LIST_MAX];
    unsigned count;
    Ui *ui = &rtbbs(s)->presentation.ui;
    char dates[DISPLAY_LIST_MAX][40];
    if (page->kind == OPERATION_PAGE_MEMBERS) {
        const MemberPage *members = &page->data.members;
        kind = DISPLAY_MEMBER_ROWS;
        view.next = members->next;
        count = members->count;
        if (count > DISPLAY_LIST_MAX)
            goto unavailable;
        for (unsigned i = 0; i < count; i++) {
            const MemberSummary *member = &members->rows[i];
            rows[i] = (DisplayListRow){.id = member->id, .author = member->name, .member = member};
        }
    } else if (page->kind == OPERATION_PAGE_ARTICLE_AUDIT) {
        const ArticleAuditPage *audit = &page->data.article_audit;
        kind = DISPLAY_AUDIT_ROWS;
        count = audit->count;
        view.next = audit->next;
        view.parent = audit->article;
        view.audit_actor = audit->actor;
        if (count > DISPLAY_LIST_MAX)
            goto unavailable;
        for (unsigned i = 0; i < count; i++) {
            const ArticleAuditRow *event = &audit->rows[i];
            rows[i] = (DisplayListRow){
                .audit = event,
                .id = event->target,
                .number = event->sequence,
                .author = event->actor_name,
                .date =
                    date_display_local(event->time, dates[i], sizeof(dates[i])) ? dates[i] : NULL};
        }
    } else if (page->kind == OPERATION_PAGE_BOARDS) {
        const ArticleBoardsPage *boards = &page->data.boards;
        kind = DISPLAY_BOARD_ROWS;
        view.next = boards->next;
        count = boards->count;
        if (count > DISPLAY_LIST_MAX)
            return 0;
        for (unsigned i = 0; i < count; i++)
            rows[i] = (DisplayListRow){.board = &boards->rows[i],
                                       .number = i + 1,
                                       .indent = tree_indent(boards->rows[i].depth)};
    } else if (page->kind == OPERATION_PAGE_TREE) {
        const ArticleTreePage *tree = &page->data.tree;
        kind = DISPLAY_TREE_ROWS;
        view.next = tree->next;
        view.parent = tree->root;
        count = tree->count;
        if (count > DISPLAY_LIST_MAX)
            return 0;
        for (unsigned i = 0; i < count; i++)
            rows[i] = (DisplayListRow){.article = &tree->rows[i].summary,
                                       .depth = tree->rows[i].depth,
                                       .indent = tree_indent(tree->rows[i].depth)};
    } else
        return 0;
    char text[CONTENT_DISPLAY];
    int paginate = page_lists(s);
    if (!session_display_render_list(s, kind, view, rows, count, !paginate, text, sizeof(text))) {
        if (kind == DISPLAY_MEMBER_ROWS || kind == DISPLAY_AUDIT_ROWS)
            goto unavailable;
        return 0;
    }
    ui->next = view.next;
    if (kind == DISPLAY_AUDIT_ROWS) {
        ui->view = UI_AUDIT;
        ui->audit_article = view.parent;
        ui->audit_actor = view.audit_actor;
    } else if (kind == DISPLAY_MEMBER_ROWS)
        ui->view = UI_MEMBERS;
    else
        ui->view = kind == DISPLAY_TREE_ROWS ? UI_TREE : UI_BOARDS;
    if (kind == DISPLAY_TREE_ROWS)
        ui->tree = view.parent;
    session_rtbbs_queue_display(s, text, paginate);
    return 1;
unavailable:
    session_display_unavailable(s);
    return 1;
}

static int history_date(Session *s, uint64_t stamp, char text[80]) {
    return date_display_local(stamp, text, 80) ||
           session_display_label(s, DISPLAY_GUIDE_RT_HISTORY_EMPTY, text, 80);
}

int session_rtbbs_board_history_display(Session *s, const CatalogHistory *history) {
    if (!session_rtbbs_display_available(s) || history->count > DISPLAY_LIST_MAX)
        return 0;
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
                                     !paginate, text, sizeof(text)))
        return 0;
    session_rtbbs_queue_display(s, text, paginate);
    return 1;
}

int session_rtbbs_board_access_display(Session *s, const BoardAccessPage *page) {
    if (!session_rtbbs_display_available(s) || page->count > DISPLAY_LIST_MAX)
        return 0;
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
                                     !paginate, text, sizeof(text)))
        return 0;
    session_rtbbs_queue_display(s, text, paginate);
    return 1;
}

int session_rtbbs_download_display(Session *s, const OperationPage *page) {
    int history = page->kind == OPERATION_PAGE_DOWNLOAD_HISTORY;
    if ((!history && page->kind != OPERATION_PAGE_DOWNLOAD_STATS) ||
        !session_rtbbs_display_available(s))
        return 0;
    const DownloadHistory *log = &page->data.download_history;
    const DownloadStats *stats = &page->data.download_stats;
    size_t count = history ? log->count : stats->count;
    DisplayListRow rows[DISPLAY_LIST_MAX];
    char dates[DISPLAY_LIST_MAX][80], text[DISPLAY_OUTPUT_MAX];
    if (count > DISPLAY_LIST_MAX)
        return 0;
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
        } else
            rows[i] =
                (DisplayListRow){.id = stats->rows[i].file, .downloads = stats->rows[i].count};
    }
    const DisplayListView view = {.next = history ? (uint32_t)log->next : stats->next,
                                  .show_footer = 1};
    const int paginate = page_lists(s);
    if (session_display_render_list(
            s, history ? DISPLAY_DOWNLOAD_HISTORY_ROWS : DISPLAY_DOWNLOAD_STATS_ROWS, view, rows,
            count, !paginate, text, sizeof(text)))
        session_rtbbs_queue_display(s, text, paginate);
    else
        session_impl_queue_text(
            s, message_text(session_ui_snapshot(s).language, MSG_MENU_UNAVAILABLE));
    return 1;
}

int session_display_activity_page(Session *s, const OperationPage *page) {
    const int classic = s->ui_binding.active == session_ui_rtbbs();
    if (classic && !session_rtbbs_display_available(s))
        return 0;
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
    if (!table && page->kind != OPERATION_PAGE_USERLOG)
        return 0;
    const unsigned count = table ? page->data.usertable.count : page->data.userlog.count;
    if (count > DISPLAY_LIST_MAX)
        return 0;

    DisplayActivityView activity[DISPLAY_LIST_MAX];
    DisplayListRow rows[DISPLAY_LIST_MAX];
    char dates[DISPLAY_LIST_MAX][2][80];
    for (unsigned i = 0; i < count; i++) {
        if (table) {
            const UserlogSessionRow *source = &page->data.usertable.rows[i];
            if (!history_date(s, source->login_at, dates[i][0])) {
                session_display_unavailable(s);
                return 1;
            }
            if (!history_date(s, source->logout_at, dates[i][1])) {
                session_display_unavailable(s);
                return 1;
            }
            activity[i] = (DisplayActivityView){.connection = source->connection,
                                                .member = source->user,
                                                .seconds = source->seconds,
                                                .count = source->ordinal,
                                                .date = dates[i][0],
                                                .logout = dates[i][1],
                                                .transport = source->transport,
                                                .online = source->logout_at == 0};
        } else {
            const UserlogRow *source = &page->data.userlog.rows[i];
            if (!history_date(s, source->at, dates[i][0])) {
                session_display_unavailable(s);
                return 1;
            }
            activity[i] = (DisplayActivityView){.id = source->id,
                                                .connection = source->connection,
                                                .member = source->user,
                                                .seconds = source->seconds,
                                                .date = dates[i][0],
                                                .event = source->kind};
        }
        rows[i] = (DisplayListRow){.activity = &activity[i]};
    }
    const DisplayListKind kind = table ? DISPLAY_ACTIVITY_TABLE_ROWS : DISPLAY_ACTIVITY_LOG_ROWS;
    const DisplayListView view = {.next =
                                      table ? page->data.usertable.next : page->data.userlog.next,
                                  .show_footer = !table,
                                  .timezone = date_zone()};
    const int paginate = classic && page_lists(s);
    char text[CONTENT_DISPLAY];
    if (session_display_render_list(s, kind, view, rows, count, !paginate, text, sizeof(text)))
        session_rtbbs_queue_display(s, text, paginate);
    else
        session_display_unavailable(s);
    return 1;
}

void session_rtbbs_emit(Session *s, const char *text) {
    char formatted[CONTENT_DISPLAY];
    if (rtbbs(s)->presentation.ui.enabled) {
        if (session_rtbbs_display_available(s)) {
            if (!strcmp(text, "SCAN END\r\n") || !strcmp(text, "NO UNREAD\r\n")) {
                const int end = !strcmp(text, "SCAN END\r\n");
                if (!end)
                    session_impl_queue_text(s, "\r\n");
                session_display_menu_or_notice(
                    s, end ? DISPLAY_GUIDE_RT_SCAN_END : DISPLAY_GUIDE_RT_NO_UNREAD, NULL);
                return;
            }
            if (!strcmp(text, "NEXTBOARD NONE\r\n")) {
                session_display_menu_or_notice(s, DISPLAY_GUIDE_RT_NEXTBOARD_NONE, NULL);
                return;
            }
            /* These complete stateless replies do not update the legacy UI view. */
            static const struct {
                const char *reply;
                DisplayScreen screen;
            } messages[] = {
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
            for (size_t i = 0; i < sizeof(messages) / sizeof(*messages); i++)
                if (!strcmp(text, messages[i].reply) && session_display_emit(s, messages[i].screen))
                    return;
            static const struct {
                const char *reply;
                DisplayScreen screen;
            } board_changes[] = {
                {"BOARD OPTIONS SAVED\r\n", DISPLAY_BOARD_OPTIONS_SAVED},
                {"BOARD PASSWORD SAVED\r\n", DISPLAY_BOARD_PASSWORD_SAVED},
                {"BOARD INFO SAVED\r\n", DISPLAY_BOARD_INFO_SAVED},
                {"BOARD DELETED\r\n", DISPLAY_BOARD_DELETED},
                {"BOARD TREE DELETED\r\n", DISPLAY_BOARD_TREE_DELETED},
            };
            for (size_t i = 0; i < sizeof(board_changes) / sizeof(*board_changes); i++)
                if (!strcmp(text, board_changes[i].reply)) {
                    session_display_menu_or_notice(s, board_changes[i].screen, NULL);
                    return;
                }
        }
        UiReplyRenderer renderer = NULL;
        if (session_rtbbs_display_available(s) && !s->connection.door && !s->connection.zmodem &&
            !s->connection.binary)
            renderer = session_display_rtbbs_reply;
        if (!ui_format_with_renderer(&rtbbs(s)->presentation.ui, text, formatted, sizeof(formatted),
                                     renderer, s)) {
            session_abort(s);
            return;
        }
        if (page_lists(s) && terminal_pager_response(text))
            queue_list_page(s, formatted);
        else
            session_impl_queue_text(s, formatted);
    } else
        session_impl_queue_text(s, text);
}

static const char *legacy_menu(Session *s) {
    char hints[8192] = "";
    int admin = s->core.user && s->core.admin;
    if (admin && !session_display_render(s, DISPLAY_RT_LOGIN_ADMIN, 0, hints, sizeof(hints)))
        return NULL;
    if (s->core.user && s->core.sigop) {
        size_t used = strlen(hints);
        if (!session_display_render(s, DISPLAY_RT_MENU_SIGOP_HINT, 0, hints + used,
                                    sizeof(hints) - used))
            return NULL;
    }
    return ui_menu(&rtbbs(s)->presentation.ui, admin, hints);
}

void session_rtbbs_menu(Session *s, int explicit_request) {
    if (rtbbs(s)->presentation.classic_area) {
        unsigned part = rtbbs(s)->presentation.classic_area == CM_BOARD
                            ? (rtbbs(s)->presentation.ui.view == UI_ARTICLE ? 1 : 0)
                        : rtbbs(s)->presentation.classic_area == CM_SETTINGS ? 2
                        : rtbbs(s)->presentation.classic_area == CM_PROFILE  ? 3
                        : s->core.admin                                      ? 4
                                                                             : 5;
        static const char *const help_topics[] = {"READ",    "READ",  "SETTINGS",
                                                  "PROFILE", "ADMIN", "SIGOP"};
        static const DisplayScreen resources[] = {DISPLAY_BOARD_MENU,    DISPLAY_READER_MENU,
                                                  DISPLAY_SETTINGS_MENU, DISPLAY_PROFILE_MENU,
                                                  DISPLAY_ADMIN_MENU,    DISPLAY_SIGOP_MENU};
        if (session_display_emit(s, resources[part]))
            return;
        const char *text = menu_section_text(rtbbs(s)->presentation.ui.language, part);
        if (!text) {
            session_rtbbs_help(s, help_topics[part]);
            return;
        }
        if (rtbbs(s)->presentation.ui.enabled && !s->connection.binary &&
            s->connection.columns >= 20 && s->connection.columns < 80)
            session_menu_wrap(s, text);
        else
            session_impl_queue_text(s, text);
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
            } else if (rtbbs(s)->presentation.ui.enabled && !s->connection.binary &&
                       s->connection.columns >= 20 && s->connection.columns < 80)
                session_menu_wrap(s, text);
            else
                session_impl_queue_text(s, text);
        }
        session_ui_menu_hint(s);
        if (s->core.user)
            session_display_menu_or_notice(s, DISPLAY_GUIDE_RT_TOPIC_HINT, NULL);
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

static void rtbbs_terminal_input_prompt(Session *s) {
    const SessionRtbbsState *state = rtbbs_const(s);
    const Ui *ui = &state->presentation.ui;
    DisplayScreen screen;
    if (state->auth.password_mode)
        screen = DISPLAY_AUTH_PASSWORD_PROMPT;
    else if (ui->input == UI_SEARCH_INPUT)
        screen = DISPLAY_RT_INPUT_SEARCH;
    else if (state->editor.editing)
        screen = DISPLAY_EDITOR_BODY_PROMPT;
    else if (ui->input == UI_LOGIN || ui->input == UI_REGISTER)
        screen = DISPLAY_RT_INPUT_NAME;
    else if (ui->input == UI_POST || ui->input == UI_REPLY)
        screen = ui->input == UI_REPLY ? DISPLAY_RT_INPUT_REPLY : DISPLAY_RT_INPUT_POST;
    else {
        const char *area = "MAIN";
        if (state->presentation.classic_area == CM_BOARD)
            area = ui->view == UI_ARTICLE ? "READ" : "BOARD";
        else if (state->presentation.classic_area == CM_SETTINGS)
            area = "INSTALL";
        else if (state->presentation.classic_area == CM_PROFILE)
            area = "PROFILE";
        const DisplayMenuView view = {.prompt_area = ui->input ? NULL : area,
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

void session_rtbbs_prompt(Session *s) {
    if (rtbbs(s)->reading.reader.automatic || s->connection.door ||
        rtbbs(s)->conversation.memo_input || rtbbs(s)->auth.application.step ||
        (rtbbs(s)->editor.editing && rtbbs(s)->editor.editor_input == RT_EDITOR_QUERY))
        return;
    if (!s->connection.zmodem && !rtbbs(s)->conversation.chatting && !s->connection.binary &&
        rtbbs(s)->presentation.ui.enabled && s->core.active && !s->core.pending &&
        !s->core.closing && !s->core.wake && !rtbbs(s)->presentation.page[0]) {
        if (rtbbs(s)->presentation.game_menu && !rtbbs(s)->editor.editing &&
            !rtbbs(s)->auth.password_mode) {
            session_display_menu_or_notice(s, DISPLAY_GAME_PROMPT, NULL);
            return;
        }
        if (rtbbs(s)->conversation.gather.mode) {
            session_display_menu_or_notice(
                s,
                rtbbs(s)->conversation.gather.cursor ? DISPLAY_GATHER_MORE : DISPLAY_GATHER_PROMPT,
                NULL);
            return;
        }
        if (rtbbs(s)->files.vault_mode && !rtbbs(s)->editor.editing &&
            !rtbbs(s)->auth.password_mode && !rtbbs(s)->presentation.ui.input &&
            (!rtbbs(s)->presentation.classic_input ||
             rtbbs(s)->presentation.classic_input == CI_FILE_ACTION ||
             rtbbs(s)->presentation.classic_input == CI_BATCH)) {
            if (rtbbs(s)->files.batch_screen) {
                session_rtbbs_file_prompt(s, CI_BATCH);
                return;
            }
            if (rtbbs(s)->files.file_selected) {
                session_rtbbs_file_prompt(s, CI_FILE_ACTION);
                return;
            }
        }
        if (rtbbs(s)->presentation.classic_input ||
            (rtbbs(s)->editor.editing &&
             (rtbbs(s)->editor.editor_confirm || rtbbs(s)->editor.editor_upload_question)))
            return;
        if (rtbbs(s)->editor.editing && rtbbs(s)->editor.editor_line &&
            !rtbbs(s)->editor.editor_input) {
            session_rtbbs_simple_notice(s, DISPLAY_EDITOR_PROMPT, MSG_EDITOR_PROMPT);
            return;
        }
        if (rtbbs(s)->editor.editing && rtbbs(s)->editor.editor_numbers) {
            unsigned next = rtbbs(s)->editor.editor_line ? rtbbs(s)->editor.editor_at
                                                         : session_impl_editor_count(s) + 1;
            if (session_rtbbs_display_available(s)) {
                const DisplayListRow row = {.number = next};
                session_display_menu_or_notice(s, DISPLAY_EDITOR_NEXT_LINE,
                                               &(DisplayMenuView){.row = &row});
            } else {
                char number[40];
                snprintf(number, sizeof(number), "%u ", next);
                session_impl_queue_text(s, number);
            }
        }
        if (rtbbs(s)->files.vault_mode && !rtbbs(s)->editor.editing &&
            !rtbbs(s)->auth.password_mode && !rtbbs(s)->presentation.ui.input) {
            session_display_menu_or_notice(s, DISPLAY_VAULT_PROMPT, NULL);
            return;
        }
        if (rtbbs(s)->mail_state.mail_input || rtbbs(s)->mail_state.mail.delete_id ||
            (rtbbs(s)->mail_state.mail_mode && !rtbbs(s)->editor.editing &&
             !rtbbs(s)->auth.password_mode)) {
            session_rtbbs_mail_prompt(s);
            return;
        }
        if (rtbbs(s)->reading.reader.active && !rtbbs(s)->reading.reader.automatic)
            session_rtbbs_simple_notice(s, DISPLAY_SCAN_CONTINUE, MSG_SCAN_HINT);
        if (!rtbbs(s)->editor.editing && !rtbbs(s)->auth.password_mode &&
            !rtbbs(s)->presentation.ui.input && !rtbbs(s)->reading.reader.active &&
            rtbbs(s)->presentation.ui.view == UI_HOME)
            session_impl_show_menu(s, 0);
        if (session_rtbbs_display_available(s)) {
            rtbbs_terminal_input_prompt(s);
            return;
        }
        char text[512];
        size_t prefix = 0;
        if (!rtbbs(s)->editor.editing && !rtbbs(s)->auth.password_mode &&
            !rtbbs(s)->presentation.ui.input)
            prefix = (size_t)snprintf(
                text, sizeof(text), "%s",
                rtbbs(s)->presentation.classic_area == CM_BOARD
                    ? (rtbbs(s)->presentation.ui.view == UI_ARTICLE ? "READ " : "BOARD ")
                : rtbbs(s)->presentation.classic_area == CM_SETTINGS ? "INSTALL "
                : rtbbs(s)->presentation.classic_area == CM_PROFILE  ? "PROFILE "
                                                                     : "MAIN ");
        if (rtbbs(s)->auth.password_mode && session_display_emit(s, DISPLAY_AUTH_PASSWORD_PROMPT))
            return;
        /* One write: asynchronous notices redraw pending terminal input once. */
        ui_prompt(&rtbbs(s)->presentation.ui, s->core.board, s->core.current,
                  s->core.user            ? s->core.username
                  : *s->core.guest_handle ? s->core.guest_handle
                                          : ui_text(&rtbbs(s)->presentation.ui, MSG_GUEST),
                  rtbbs(s)->editor.editing, rtbbs(s)->auth.password_mode, text + prefix,
                  sizeof(text) - prefix);
        session_impl_queue_text(s, text);
    }
}

static void show_rtbbs_help(Session *s, const char *topic, int page, int raw_end) {
    static const struct {
        const char *name;
        MessageId message;
        DisplayScreen screen;
    } topics[] = {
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
    char key[32];
    size_t n = strlen(topic);
    MessageId id = MSG_HELP_UNKNOWN;
    DisplayScreen screen = DISPLAY_RTBBS_HELP_UNKNOWN;
    const char *legacy = NULL;
    if (n < sizeof(key)) {
        for (size_t i = 0; i <= n; i++)
            key[i] = topic[i] >= 'a' && topic[i] <= 'z' ? topic[i] - 32 : topic[i];
        if (!*key)
            strcpy(key, "INDEX");
        if (!strcmp(key, "TALK"))
            strcpy(key, "CHAT");
        for (size_t i = 0; i < sizeof(topics) / sizeof(*topics); i++) {
            if (strcmp(key, topics[i].name))
                continue;
            id = topics[i].message;
            screen = topics[i].screen;
            break;
        }
        if ((!strncmp(key, "ADMIN", 5) && !s->core.admin) ||
            (id == MSG_HELP_SIGOP && !s->core.admin && !s->core.sigop)) {
            session_impl_emit(s, "ERR admin required\r\n");
            if (raw_end && !rtbbs(s)->presentation.ui.enabled)
                session_impl_queue_text(s, "END HELP\r\n");
            return;
        }
        legacy = help_text(rtbbs(s)->presentation.ui.language, key);
    }
    const char *text = legacy;
    char resource[DISPLAY_OUTPUT_MAX];
    const int paginate = page && n < sizeof(key) && rtbbs(s)->presentation.pager_enabled;
    if (session_rtbbs_display_available(s)) {
        if (session_display_render_help(s, screen, legacy != NULL, help_explicit(), !paginate,
                                        resource, sizeof(resource)))
            text = resource;
        else if (!text) {
            session_display_unavailable(s);
            return;
        }
    } else if (!text)
        text = ui_text(&rtbbs(s)->presentation.ui, id);
    char filtered[CONTENT_DISPLAY];
    if (id == MSG_HELP_INDEX && !s->core.admin) {
        snprintf(filtered, sizeof(filtered), "%s", text);
        char *entry = strstr(filtered, "HELP ADMIN");
        if (entry) {
            char *end = strstr(entry, "\r\n");
            if (end)
                memmove(entry, end + 2, strlen(end + 2) + 1);
            else
                *entry = 0;
        }
        text = filtered;
    }
    if (id == MSG_HELP_INDEX && (s->core.admin || s->core.sigop)) {
        if (text != filtered)
            snprintf(filtered, sizeof(filtered), "%s", text);
        size_t have = strlen(filtered);
        if (session_rtbbs_display_available(s)) {
            if (!session_display_render(s, DISPLAY_GUIDE_RT_SIGOP_HELP_LINK, !paginate,
                                        filtered + have, sizeof(filtered) - have)) {
                session_display_unavailable(s);
                return;
            }
        } else
            snprintf(filtered + have, sizeof(filtered) - have, "%s",
                     ui_text(&rtbbs(s)->presentation.ui, MSG_HELP_SIGOP_LINK));
        text = filtered;
    }
    if (rtbbs(s)->presentation.ui.enabled && paginate) {
        snprintf(rtbbs(s)->presentation.page, sizeof(rtbbs(s)->presentation.page), "%s", text);
        rtbbs(s)->presentation.page_offset = 0;
        rtbbs(s)->presentation.help_page = 1;
        session_impl_page_next(s);
    } else {
        session_impl_queue_text(s, text);
        if (raw_end && !rtbbs(s)->presentation.ui.enabled)
            session_impl_queue_text(s, "END HELP\r\n");
    }
}

void session_rtbbs_help(Session *s, const char *topic) {
    show_rtbbs_help(s, topic, 1, 1);
}

void session_rtbbs_help_inline(Session *s, const char *topic, int raw_end) {
    show_rtbbs_help(s, topic, 0, raw_end);
}
