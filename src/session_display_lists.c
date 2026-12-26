/* Build lists from authorized snapshots. Each fragment still passes through
 * session_display_render_menu for UI, role and terminal restrictions. */
#include "session_display.h"
#include "session_io.h"
#include "session.h"
#include <string.h>

enum { ROSTER_CAPACITY = 96 * 1024 };

typedef struct {
    Session *session;
    char *next;
    size_t remaining;
    int ansi;
} ListOutput;

/* The renderer terminates each successful fragment. Reuse the terminator
 * for the next fragment and never queue a partially rendered page. */
static int append_fragment(ListOutput *out, DisplayScreen screen, const DisplayMenuView *view) {
    if (!session_display_render_menu(out->session, screen, view, out->ansi, out->next,
                                     out->remaining)) {
        return 0;
    }
    size_t length = strlen(out->next);
    out->next += length;
    out->remaining -= length;
    return 1;
}

void session_display_scan_rows(Session *s, DisplayScreen screen, const MmmScanList *list,
                               ScanRowPolicy policy) {
    for (unsigned i = 0; i < list->count; i++) {
        const MmmScanBoard *entry = &list->rows[i];
        DisplayListRow row = {.id = entry->board, .title = entry->title};
        DisplayMenuView view = {.row = &row};
        /* Other templates receive only the board ID and title, even when
         * their source list also carries a personal label and scan mode. */
        if (screen == DISPLAY_PERSONAL_SCAN_ROW) {
            row.number = i + 1;
            view.reading.scan_label = entry->label;
            view.reading.scan_index = entry->mode == MMM_SCAN_INDEX;
            view.reading.scan_fallback = entry->mode == MMM_SCAN_FALLBACK;
        }
        if (policy == SCAN_ROWS_WRAPPED) {
            session_display_wrapped_menu(s, screen, &view);
        } else {
            session_display_menu_or_notice(s, screen, &view);
        }
    }
}

int session_display_render_list(Session *s, DisplayListKind kind, DisplayListView view,
                                const DisplayListRow *rows, size_t count, int ansi, char *text,
                                size_t capacity) {
    static const struct {
        DisplayScreen heading, row, footer;
    } screens[] = {
        [DISPLAY_BOARD_ROWS] = {DISPLAY_BOARD_LIST_HEADING, DISPLAY_BOARD_LIST_ROW,
                                DISPLAY_BOARD_LIST_FOOTER},
        [DISPLAY_ARTICLE_ROWS] = {DISPLAY_ARTICLE_LIST_HEADING, DISPLAY_ARTICLE_LIST_ROW,
                                  DISPLAY_ARTICLE_LIST_FOOTER},
        [DISPLAY_TREE_ROWS] = {DISPLAY_TREE_HEADING, DISPLAY_TREE_ROW, DISPLAY_TREE_FOOTER},
        [DISPLAY_SCAN_ROWS] = {DISPLAY_SCAN_HEADING, DISPLAY_SCAN_ROW, DISPLAY_SCAN_FOOTER},
        [DISPLAY_MAIL_ROWS] = {DISPLAY_MAIL_LIST_HEADING, DISPLAY_MAIL_LIST_ROW,
                               DISPLAY_MAIL_LIST_FOOTER},
        [DISPLAY_ATTACHMENT_ROWS] = {DISPLAY_MAIL_FILES_HEADING, DISPLAY_MAIL_FILES_ROW,
                                     DISPLAY_MAIL_FILES_FOOTER},
        [DISPLAY_FILE_ROWS] = {DISPLAY_FILES_HEADING, DISPLAY_FILES_ROW, DISPLAY_FILES_FOOTER},
        [DISPLAY_DIRECTORY_ROWS] = {DISPLAY_DIRECTORIES_HEADING, DISPLAY_DIRECTORIES_ROW,
                                    DISPLAY_DIRECTORIES_FOOTER},
        [DISPLAY_VAULT_BOARD_ROWS] = {DISPLAY_VAULT_BOARDS_HEADING, DISPLAY_VAULT_BOARDS_ROW,
                                      DISPLAY_VAULT_BOARDS_FOOTER},
        [DISPLAY_VAULT_CATEGORY_ROWS] = {DISPLAY_VAULT_CATEGORIES_HEADING,
                                         DISPLAY_VAULT_CATEGORIES_ROW,
                                         DISPLAY_VAULT_CATEGORIES_FOOTER},
        [DISPLAY_VAULT_EVENT_ROWS] = {DISPLAY_VAULT_AUDIT_HEADING, DISPLAY_VAULT_AUDIT_ROW,
                                      DISPLAY_VAULT_AUDIT_FOOTER},
        [DISPLAY_BOARD_ACCESS_ROWS] = {DISPLAY_RTBBS_BOARD_ACCESS_HEADING,
                                       DISPLAY_RTBBS_BOARD_ACCESS_ROW,
                                       DISPLAY_BOARD_HISTORY_FOOTER},
        [DISPLAY_BOARD_HISTORY_ROWS] = {DISPLAY_BOARD_HISTORY_HEADING, DISPLAY_BOARD_HISTORY_ROW,
                                        DISPLAY_BOARD_HISTORY_FOOTER},
        [DISPLAY_MEMBER_ROWS] = {DISPLAY_RT_MEMBERS_HEADING, DISPLAY_RT_MEMBER_ROW,
                                 DISPLAY_RT_MEMBERS_FOOTER},
        [DISPLAY_AUDIT_ROWS] = {DISPLAY_RT_AUDIT_HEADING, DISPLAY_RT_AUDIT_ROW,
                                DISPLAY_RT_AUDIT_FOOTER},
        [DISPLAY_DOWNLOAD_HISTORY_ROWS] = {DISPLAY_DOWNLOAD_HISTORY_HEADING,
                                           DISPLAY_DOWNLOAD_HISTORY_ROW, DISPLAY_DOWNLOAD_FOOTER},
        [DISPLAY_DOWNLOAD_STATS_ROWS] = {DISPLAY_DOWNLOAD_STATS_HEADING, DISPLAY_DOWNLOAD_STATS_ROW,
                                         DISPLAY_DOWNLOAD_FOOTER},
        [DISPLAY_ACTIVITY_LOG_ROWS] = {DISPLAY_ACTIVITY_LOG_HEADING, DISPLAY_ACTIVITY_LOG_ROW,
                                       DISPLAY_ACTIVITY_FOOTER},
        [DISPLAY_ACTIVITY_TABLE_ROWS] = {DISPLAY_ACTIVITY_TABLE_HEADING, DISPLAY_ACTIVITY_TABLE_ROW,
                                         DISPLAY_ACTIVITY_FOOTER}};
    size_t limit = kind == DISPLAY_DIRECTORY_ROWS ? DISPLAY_DIRECTORY_MAX : DISPLAY_LIST_MAX;
    if (count > limit || (unsigned)kind >= sizeof(screens) / sizeof(*screens)) {
        return 0;
    }
    if (capacity > DISPLAY_OUTPUT_MAX) {
        capacity = DISPLAY_OUTPUT_MAX;
    }
    DisplayMenuView menu = {
        .list = view, .row_count = count, .mail_sent = view.mail_sent, .file_path = view.path};
    ListOutput out = {s, text, capacity, ansi};
    if (!append_fragment(&out, screens[kind].heading, &menu)) {
        return 0;
    }
    for (size_t i = 0; i < count; i++) {
        menu.row = &rows[i];
        if (!append_fragment(&out, screens[kind].row, &menu)) {
            return 0;
        }
    }
    menu.row = NULL;
    if (view.next || view.show_footer) {
        return append_fragment(&out, screens[kind].footer, &menu);
    }
    return 1;
}

int session_display_emit_list(Session *s, DisplayListKind kind, DisplayListView view,
                              const DisplayListRow *rows, size_t count) {
    char text[DISPLAY_OUTPUT_MAX];
    if (!session_display_render_list(s, kind, view, rows, count, 1, text, sizeof(text))) {
        return 0;
    }
    session_impl_queue_text(s, text);
    return 1;
}

static void mail_rows(const MailPage *page, DisplayListRow rows[DISPLAY_LIST_MAX]) {
    for (unsigned i = 0; i < page->count; i++) {
        const MailSummary *item = &page->rows[i];
        rows[i] = (DisplayListRow){.id = item->id,
                                   .title = item->title,
                                   .author = item->from,
                                   .recipient = item->to,
                                   .unread = !item->read};
    }
}

static void attachment_rows(const MailFilePage *page, DisplayListRow rows[DISPLAY_LIST_MAX]) {
    for (unsigned i = 0; i < page->count; i++) {
        const MailFileInfo *file = &page->rows[i];
        rows[i] = (DisplayListRow){
            .id = file->id, .size = file->size, .title = file->name, .active = file->active};
    }
}

int session_display_render_mail_list(Session *s, const OperationPage *page, DisplayListView view,
                                     int ansi, char *text, size_t capacity) {
    DisplayListRow rows[DISPLAY_LIST_MAX];
    if (page->kind == OPERATION_PAGE_MAIL) {
        const MailPage *mail = &page->data.mail;
        if (mail->count > sizeof(mail->rows) / sizeof(mail->rows[0]) ||
            mail->count > DISPLAY_LIST_MAX) {
            return 0;
        }
        mail_rows(mail, rows);
        view.next = mail->next;
        return session_display_render_list(s, DISPLAY_MAIL_ROWS, view, rows, mail->count, ansi,
                                           text, capacity);
    }
    if (page->kind == OPERATION_PAGE_MAIL_FILES) {
        const MailFilePage *files = &page->data.mail_files;
        if (files->count > sizeof(files->rows) / sizeof(files->rows[0]) ||
            files->count > DISPLAY_LIST_MAX) {
            return 0;
        }
        attachment_rows(files, rows);
        view.next = files->next;
        return session_display_render_list(s, DISPLAY_ATTACHMENT_ROWS, view, rows, files->count,
                                           ansi, text, capacity);
    }
    return 0;
}

int session_display_emit_vault_children(Session *s, const VaultQueryChildren *page,
                                        DisplayListView view, int numbered) {
    DisplayListRow rows[DISPLAY_DIRECTORY_MAX];
    _Static_assert(DISPLAY_DIRECTORY_MAX == sizeof(page->rows) / sizeof(page->rows[0]),
                   "directory display must hold a complete query page");
    if (page->count > DISPLAY_DIRECTORY_MAX) {
        return 0;
    }
    for (size_t i = 0; i < page->count; i++) {
        const VaultQueryChild *child = &page->rows[i];
        rows[i] = (DisplayListRow){.title = child->name,
                                   .description = child->display,
                                   .number = numbered ? (unsigned)i + 1 : 0};
    }
    view.next = page->next;
    return session_display_emit_list(s, DISPLAY_DIRECTORY_ROWS, view, rows, page->count);
}

int session_display_render_vault_files(Session *s, const VaultQueryFiles *page,
                                       DisplayListView view, int ansi, char *text,
                                       size_t capacity) {
    DisplayListRow rows[DISPLAY_LIST_MAX];
    _Static_assert(DISPLAY_LIST_MAX == sizeof(page->rows) / sizeof(page->rows[0]),
                   "file display must hold a complete query page");
    _Static_assert(DISPLAY_LIST_MAX == sizeof(page->downloads) / sizeof(page->downloads[0]),
                   "each file must have a download count");
    if (page->count > DISPLAY_LIST_MAX) {
        return 0;
    }
    for (size_t i = 0; i < page->count; i++) {
        const VaultEntry *file = &page->rows[i];
        rows[i] = (DisplayListRow){.id = file->id,
                                   .size = file->size,
                                   .title = file->name,
                                   .description = file->description,
                                   .author = file->publisher,
                                   .downloads = page->downloads[i],
                                   .ascii = file->ascii};
    }
    view.next = page->next;
    return session_display_render_list(s, DISPLAY_FILE_ROWS, view, rows, page->count, ansi, text,
                                       capacity);
}

int session_display_emit_peers(Session *s, const ChatPresenceRow *peers, size_t count,
                               const unsigned *numbers) {
    if (count > CONNECTION_MAX) {
        return 0;
    }
    /* A complete standard roster can include 320 names and memos. Keep the
     * per-template limit while bounding the combined output separately. */
    char text[ROSTER_CAPACITY];
    ListOutput out = {s, text, sizeof(text), 1};
    DisplayMenuView menu = {.row_count = count};
    for (size_t i = 0; i < count; i++) {
        menu.peer_choices |= peers[i].connection != s->core.id && peers[i].accepts_telegram;
    }
    if (!append_fragment(&out, DISPLAY_PEERS_HEADING, &menu)) {
        return 0;
    }
    for (size_t i = 0; i < count; i++) {
        const ChatPresenceRow *peer = &peers[i];
        const DisplayPeerView display = {.connection = peer->connection,
                                         .login = peer->login,
                                         .name = peer->name,
                                         .memo = peer->memo,
                                         .accepts_telegram = peer->accepts_telegram,
                                         .in_chat = peer->in_chat,
                                         .number = numbers ? numbers[i] : 0};
        menu.peer = &display;
        if (!append_fragment(&out, DISPLAY_PEER_ROW, &menu)) {
            return 0;
        }
    }
    menu.peer = NULL;
    if (!append_fragment(&out, DISPLAY_PEERS_FOOTER, &menu)) {
        return 0;
    }
    session_impl_queue_text(s, text);
    return 1;
}

int session_display_emit_admin_connections(Session *s, const ConnectionSummary *rows,
                                           size_t count) {
    if (count > CONNECTION_MAX) {
        return 0;
    }
    char text[ROSTER_CAPACITY];
    ListOutput out = {s, text, sizeof(text), 1};
    DisplayMenuView menu = {.row_count = count};
    if (!append_fragment(&out, DISPLAY_ADMIN_CONNECTIONS_HEADING, &menu)) {
        return 0;
    }
    for (size_t i = 0; i < count; i++) {
        menu.admin_connection = &rows[i];
        if (!append_fragment(&out, DISPLAY_ADMIN_CONNECTION_ROW, &menu)) {
            return 0;
        }
    }
    menu.admin_connection = NULL;
    if (!append_fragment(&out, DISPLAY_ADMIN_CONNECTIONS_FOOTER, &menu)) {
        return 0;
    }
    session_impl_queue_text(s, text);
    return 1;
}

void session_display_article_page(Session *s, const ArticlePage *page, DisplayListView view) {
    DisplayListRow rows[DISPLAY_LIST_MAX];
    if (page->count > DISPLAY_LIST_MAX ||
        page->count > sizeof(page->rows) / sizeof(page->rows[0])) {
        session_display_unavailable(s);
        return;
    }
    for (unsigned i = 0; i < page->count; i++) {
        const ArticleSummary *article = &page->rows[i];
        rows[i] = (DisplayListRow){.article = article,
                                   .author = view.titles_only ? NULL : article->author};
    }
    if (!session_display_emit_list(s, DISPLAY_ARTICLE_ROWS, view, rows, page->count)) {
        session_display_unavailable(s);
    }
}

int session_display_emit_boards(Session *s, const ArticleBoardsPage *page, uint32_t parent,
                                int map) {
    if (page->count > DISPLAY_LIST_MAX) {
        return 0;
    }
    char groups[DISPLAY_LIST_MAX][2];
    static const char *const indent[] = {"", "  ", "    ", "      ", "        "};
    DisplayListRow rows[DISPLAY_LIST_MAX];
    for (unsigned i = 0; i < page->count; i++) {
        const ArticleBoardRow *board = &page->rows[i];
        groups[i][0] = (char)('A' + i);
        groups[i][1] = 0;
        unsigned depth = map && !parent ? board->depth : 0;
        rows[i] = (DisplayListRow){.board = board,
                                   .number = i + 1,
                                   .group = groups[i],
                                   .indent = indent[depth > 4 ? 4 : depth],
                                   .unread = board->unread_known && board->unread};
    }
    return session_display_emit_list(
        s, DISPLAY_BOARD_ROWS, (DisplayListView){.parent = parent, .next = page->next, .map = map},
        rows, page->count);
}

int session_display_emit_doors(Session *s, const DoorListing *listing, int with_heading) {
    if (listing->count > DOOR_CATALOG_LIMIT) {
        return 0;
    }
    char text[DISPLAY_OUTPUT_MAX];
    ListOutput out = {s, text, sizeof(text), 1};
    if (with_heading && !append_fragment(&out, DISPLAY_GAMES_MENU, NULL)) {
        return 0;
    }
    if (!listing->count && !append_fragment(&out, DISPLAY_GAME_EMPTY, NULL)) {
        return 0;
    }
    for (unsigned i = 0; i < listing->count; i++) {
        DisplayMenuView row = {.door = &listing->games[i]};
        if (!append_fragment(&out, DISPLAY_GAME_ROW, &row)) {
            return 0;
        }
    }
    session_impl_queue_text(s, text);
    return 1;
}
