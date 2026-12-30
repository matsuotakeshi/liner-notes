#define _POSIX_C_SOURCE 200809L
#include "session_vs.h"
#include "mmm_input.h"
#include "command_word.h"
#include "date_filter.h"
#include "vault_commands.h"
#include "chat.h"
#include "session_transfer_keys.h"
#include <stdio.h>
#include <string.h>

static int key(VsCommand c, const char *text) {
    return !strcmp(c.key, text);
}
static void bad(Session *s) {
    mmm_bad_service_command(s);
}

void vs_enter(Session *s) {
    VsUi *u = vs(s);
    u->restore_mode = 1;
    u->input = VS_IDLE;
}

int vs_ready(const Session *s) {
    const VsUi *u = vs_view(s);
    return u->input == VS_IDLE && !u->scan && !u->posting && u->direct.kind == VS_DIRECT_INVALID;
}

static void open_post_board(Session *s) {
    VsUi *u = vs(s);
    u->posting = 1;
    u->input = VS_IDLE;
    if (!vs_select_board(s, u->direct.board)) {
        u->posting = 0;
        u->direct = (VsDirect){0};
    }
}

static void start_targets(Session *s, uint32_t scope, int automatic, int list_only) {
    VsUi *u = vs(s);
    if (vs_request_setting(s, VS_TARGETS, scope, list_only, 0, 0)) {
        u->scope = scope;
        u->scan = !list_only;
        u->automatic = automatic;
        u->manual_list = list_only;
        u->board_at = u->board_count = u->targets_next = 0;
    }
}

static void jump(Session *s) {
    VsUi *u = vs(s);
    u->direct = (VsDirect){0};
    u->posting = 0;
    session_display_menu_or_notice(s, DISPLAY_GUIDE_VS_JUMP_UNAVAILABLE, NULL);
}

static void start_post(Session *s, uint32_t parent) {
    VsUi *u = vs(s);
    u->posting = 1;
    u->input = VS_IDLE;
    mmm_ui_prepare_post(s, parent);
    if (!s->core.pending) {
        u->posting = 0;
    }
}

static int normalize_date(const char *text, char day[11]) {
    if (strlen(text) != 10) {
        return 0;
    }
    for (unsigned i = 0; i < 10; i++) {
        day[i] = text[i] == '/' ? '-' : text[i];
    }
    day[10] = 0;
    return 1;
}

static int parse_date(const char *text, uint64_t *stamp) {
    char day[11];
    return normalize_date(text, day) && date_filter(day, stamp);
}

static void pointer(Session *s, VsCommand c) {
    VsUi *u = vs(s);
    uint64_t stamp = 0;
    if (u->input == VS_POINTER_DATE) {
        if (!parse_date(c.key, &stamp) || *c.argument) {
            bad(s);
            return;
        }
    } else if (key(c, "T")) {
        stamp = 0;
    } else if (key(c, "B")) {
        time_t now = time(NULL);
        if (now < 0) {
            return;
        }
        stamp = (uint64_t)now;
    } else if (key(c, "L")) {
        stamp = s->core.previous_login;
    } else if (key(c, "D")) {
        if (!*c.argument) {
            u->input = VS_POINTER_DATE;
            return;
        }
        if (!parse_date(c.argument, &stamp)) {
            bad(s);
            return;
        }
    } else if (key(c, "#")) {
        vs_request_setting(s, VS_WINDOW, u->position_board, 0, 0, 0);
        return;
    } else if (key(c, "Q")) {
        u->input = VS_IDLE;
        return;
    } else {
        bad(s);
        return;
    }
    u->input = VS_POINTER_MENU;
    vs_request_setting(s, VS_POINTER, u->position_board, u->common.screen == NOTES_SCREEN, 0,
                       stamp);
}

/* At the initial scan prompt only A, Enter and S advance the traversal. */
static void advance_scan(Session *s, VsCommand c) {
    VsUi *u = vs(s);
    if (key(c, "S")) {
        u->await_start = 0;
        u->next_display = 0;
        vs_next_board(s);
        return;
    }
    if (key(c, "A")) {
        u->automatic = 1;
    } else if (*c.key) {
        bad(s);
        return;
    }
    u->await_start = 0;
    vs_next_article(s);
}

static void read_position(Session *s, VsCommand c) {
    VsUi *u = vs(s);
    uint32_t id;
    if (key(c, "S") && u->root) {
        u->read_related = 1;
        u->selector_root = u->root;
        vs_request_page(s, VS_SELECT, u->selector_root, 0, 0, 0);
        return;
    }
    if (key(c, "T") && u->read_related) {
        vs_request_page(s, VS_SELECT, u->selector_root, 0, 0, 0);
        return;
    }
    if (key(c, "+") || key(c, "-")) {
        u->descending = key(c, "-");
        return;
    }
    if (!*c.key || key(c, "B")) {
        int backwards = key(c, "B") ? !u->descending : u->descending;
        if (backwards && u->current == 1) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_VS_START, NULL);
            return;
        }
        uint32_t cursor = u->current ? (backwards ? u->current - 1 : u->current + 1) : 0;
        vs_request_page(s, VS_SELECT, u->selector_root, cursor, backwards, 0);
        return;
    }
    if (!*c.argument && mmm_number(c.key, &id) && !u->read_related) {
        vs_read_body(s, id);
        return;
    }
    bad(s);
}

static void leave_reader(Session *s) {
    VsUi *u = vs(s);
    if (u->scan) {
        vs_home(s);
    } else if (u->read_related) {
        u->read_related = 0;
        u->selector_root = 0;
    } else {
        u->common.screen = BOARD_SCREEN;
    }
}

/* T and B follow the scan history, not the ordinary selector cursor. */
static void scan_position(Session *s, VsCommand c) {
    const VsUi *u = vs_view(s);
    if (key(c, "T") && u->related && u->root) {
        vs_read_body(s, u->root);
    } else if (key(c, "B") && u->news_previous) {
        vs_read_body(s, u->news_previous);
    } else {
        bad(s);
    }
}

static void read_command(Session *s, VsCommand c) {
    VsUi *u = vs(s);
    if (key(c, "Q")) {
        leave_reader(s);
        return;
    }
    if (key(c, "J") || key(c, "DJ")) {
        jump(s);
        return;
    }
    if (u->scan && (u->await_start || key(c, "A") || !*c.key || key(c, "S"))) {
        advance_scan(s, c);
        return;
    }
    if (key(c, "R") && u->current) {
        start_post(s, u->current);
        return;
    }
    if (key(c, "P") && *u->author) {
        mmm_profile(s, u->author);
        return;
    }
    if (key(c, "K") && u->current) {
        u->input = VS_WITHDRAW_CONFIRM;
        return;
    }
    if (u->scan) {
        scan_position(s, c);
    } else {
        read_position(s, c);
    }
}

static void titles(Session *s, char *arg) {
    VsUi *u = vs(s);
    VsCommand filter = vs_command(arg);
    uint32_t id;
    u->filtered_list = 1;
    if (mmm_number_or(arg, 0, &id)) {
        u->filtered_list = 0;
        vs_request_page(s, VS_LIST, 0, id, !*arg, 0);
        return;
    }
    if (key(filter, "BASE") && !*filter.argument) {
        OperationRequest *q = mmm_scoped_request(s, BOARD_VS, VS_PAGE, 0, 1);
        if (q && mmm_submit(s, q, JOB_VS_PAGE)) {
            u->page = VS_LIST;
        }
        return;
    }
    if (key(filter, "DATE")) {
        uint64_t stamp;
        time_t now = time(NULL);
        if (now < 0 || !parse_date(filter.argument, &stamp)) {
            bad(s);
            return;
        }
        u->since = stamp;
        u->until = (uint64_t)now;
        vs_request_page(s, VS_LIST, 0, 0, 0, 1);
        return;
    }
    int author = key(filter, "BY");
    if ((!author && !key(filter, "TITLE")) || !*filter.argument ||
        !mmm_ui_text_valid(filter.argument, author ? 32 : 80)) {
        bad(s);
        return;
    }
    MmmFindField field = author ? MMM_FIND_AUTHOR : MMM_FIND_TEXT;
    if (mmm_find_board_articles(s, field, filter.argument, 0, JOB_VS_PAGE)) {
        u->page = VS_LIST;
    }
}

static void chat_line(Session *s, char *line) {
    if (*line != '/') {
        if (!mmm_chat_message(s, MMM_CHAT_SAY, line)) {
            bad(s);
        }
        return;
    }
    VsCommand c = vs_command(line);
    if (key(c, "//")) {
        mmm_chat_leave(s, MMM_CHAT_NOTIFY_FIRST);
        vs_home(s);
    } else if (vs_telegram_command(s, c)) {
        return;
    } else if (key(c, "/M") && chat_text_valid(c.argument)) {
        if (!chat_memo(s->core.id, c.argument)) {
            bad(s);
        }
    } else if (key(c, "/S")) {
        if (!mmm_chat_message(s, MMM_CHAT_CALL, c.argument)) {
            bad(s);
        }
    } else if (key(c, "/?")) {
        vs_help(s, "");
    } else {
        bad(s);
    }
}

/* These commands require a VS rejection notice when the shared parser
 * refuses the arguments. List and batch launch keep their own feedback. */
static void checked_file_command(Session *s, const char *verb, char *argument) {
    if (!mmm_ui_filer_command(s, verb, argument)) {
        bad(s);
    }
}

static void file_transfer(Session *s, VsCommand c) {
    unsigned protocol;
    if (!session_transfer_key(TRANSFER_KEYS_VS, c.key[0], &protocol) || c.key[2] ||
        (c.key[1] != 'U' && c.key[1] != 'D')) {
        bad(s);
        return;
    }
    int download = c.key[1] == 'D';
    uint32_t id = 0;
    if (download && !mmm_file_target(mmm_view(s), c.argument, &id)) {
        bad(s);
        return;
    }
    mmm_ui_select_protocol(s, protocol);
    if (download) {
        mmm_ui_transfer(s, VAULT_DOWNLOAD, id, "");
    } else {
        checked_file_command(s, "put", c.argument);
    }
}

static void files(Session *s, VsCommand c) {
    VsUi *u = vs(s);
    if (key(c, "Q")) {
        vs_home(s);
    } else if (key(c, "F") || key(c, "B")) {
        u->input = key(c, "F") ? VS_FINDER : VS_BATCH;
        vs_menu(s, 1);
    } else if (key(c, "L")) {
        mmm_ui_filer_command(s, "list", c.argument);
    } else if (key(c, "R")) {
        checked_file_command(s, "info", c.argument);
    } else if (key(c, "+") || key(c, "DIR")) {
        mmm_file_enter(s, u->common.file_path);
    } else if (key(c, ".")) {
        mmm_file_parent(s);
    } else if (key(c, "CD")) {
        mmm_file_enter(s, c.argument);
    } else if (key(c, "MORE")) {
        checked_file_command(s, "more", c.argument);
    } else if (key(c, "ZRESUME")) {
        checked_file_command(s, "resume", c.argument);
    } else {
        file_transfer(s, c);
    }
}

static void batch(Session *s, VsCommand c) {
    VsUi *u = vs(s);
    uint32_t id;
    if (key(c, "Q")) {
        u->input = VS_IDLE;
    } else if (key(c, "A") && mmm_number(c.argument, &id)) {
        mmm_ui_file_info(s, id, 1);
    } else if (mmm_batch_prune(&u->common.files, c.key, c.argument)) {
        return;
    } else if (key(c, "X")) {
        mmm_ui_filer_command(s, "batch", c.argument);
    } else if (key(c, "L") || !*c.key) {
        vs_batch_list(s);
    } else {
        bad(s);
    }
}

static int mailbox_command(Session *s, VsCommand c) {
    if (key(c, "L") || key(c, "SENT")) {
        mmm_mail_list(s, key(c, "L") ? MAIL_LIST_INBOX : MAIL_LIST_SENT, 0);
        return 1;
    }
    if (key(c, "MORE")) {
        return mmm_mail_more(s);
    }
    if (key(c, "W")) {
        return mmm_mail_begin(s, c.argument);
    }
    if (key(c, "R")) {
        return mmm_ui_mail_command(s, *c.argument ? "read" : "next", c.argument);
    }
    if (key(c, "B")) {
        return mmm_ui_mail_command(s, "files", c.argument);
    }
    if (key(c, "GET")) {
        return mmm_ui_mail_command(s, "get", c.argument);
    }
    if (key(c, "UPLOAD")) {
        return mmm_ui_mail_command(s, "upload", c.argument);
    }
    uint32_t id;
    if (mmm_number(c.key, &id) && !*c.argument) {
        return mmm_mail_numbered(s, MMM_MAIL_READ, id);
    }
    return 0;
}

static void mailbox(Session *s, VsCommand c) {
    VsUi *u = vs(s);
    if (key(c, "Q")) {
        vs_home(s);
        return;
    }
    if (key(c, "K") && u->current) {
        u->input = VS_WITHDRAW_CONFIRM;
        return;
    }
    if (!mailbox_command(s, c)) {
        bad(s);
    }
}

static int extensions(Session *s, VsCommand c) {
    VsUi *u = vs(s);
    MmmUi *m = &u->common;
    uint32_t id;
    if (key(c, "UI")) {
        mmm_ui_choose_profile(s, c.argument);
    } else if (key(c, "GAMES") && mmm_number_or(c.argument, 0, &id)) {
        mmm_games(s, id);
    } else if (key(c, "TALK")) {
        mmm_conference_enter(s, c.argument);
    } else if (key(c, "TOPIC")) {
        VsCommand sub = vs_command(c.argument);
        if (!mmm_topic_command(s, JOB_VS_TOPIC, &u->topic, sub.key, sub.argument)) {
            bad(s);
        }
    } else if (key(c, "DRAFT")) {
        mmm_ui_note_draft_command(s, c.argument);
    } else if (key(c, "MANAGE")) {
        mmm_ui_open_management(s);
    } else if (key(c, "LOGOUT") && m->screen == MAIN_SCREEN) {
        mmm_ui_shared_logout(s);
    } else {
        return 0;
    }
    return 1;
}

static void set_mask(Session *s, char *argument, uint32_t board) {
    VsCommand c = vs_command(argument);
    if (!board && mmm_number(c.key, &board)) {
        c = vs_command(c.argument);
    }
    if (board && (key(c, "ON") || key(c, "OFF"))) {
        vs_request_setting(s, VS_MASK_SET, board, key(c, "OFF"), 0, 0);
    } else {
        bad(s);
    }
}

static void pointer_open(Session *s, uint32_t board, char *arg) {
    VsUi *u = vs(s);
    u->position_board = board;
    u->input = VS_POINTER_MENU;
    if (*arg) {
        pointer(s, vs_command(arg));
    } else {
        vs_menu(s, 1);
    }
}

static void direct_menu(Session *s, VsCommand c) {
    VsUi *u = vs(s);
    if (key(c, "Q")) {
        u->input = VS_IDLE;
    } else if (key(c, "J") || key(c, "DJ")) {
        jump(s);
    } else if (key(c, "W") || key(c, "R")) {
        u->direct = (VsDirect){.kind = key(c, "R") ? VS_DIRECT_REPLY : VS_DIRECT_BASE};
        u->input = VS_POST_BOARD;
    } else if (key(c, "M") && *c.argument) {
        u->input = VS_IDLE;
        u->common.screen = MAIL_SCREEN;
        if (!mmm_mail_begin(s, c.argument)) {
            bad(s);
        }
    } else if (key(c, "P") && *c.argument && mmm_ui_term_command(s, "set", c.argument)) {
        u->input = VS_IDLE;
    } else {
        bad(s);
    }
}

static void direct_destination(Session *s, VsCommand c, const char *line) {
    VsUi *u = vs(s);
    if (key(c, "Q")) {
        u->input = VS_DIRECT_MENU;
        u->direct = (VsDirect){0};
        return;
    }
    if (u->input == VS_POST_BOARD) {
        if (!*line || !mmm_ui_text_valid(line, 80)) {
            bad(s);
            return;
        }
        strcpy(u->direct.board, line);
        if (u->direct.kind == VS_DIRECT_REPLY) {
            u->input = VS_POST_PARENT;
            return;
        }
    } else {
        uint32_t id;
        if (!mmm_number(c.key, &id) || *c.argument) {
            bad(s);
            return;
        }
        u->direct.parent = id;
    }
    open_post_board(s);
}

static void telegram_preference(Session *s, VsCommand choice) {
    int on = key(choice, "ON");
    if (*choice.argument || (!on && !key(choice, "OFF"))) {
        bad(s);
        return;
    }
    mmm_set_telegram_reception(s, on);
}

static void mode_input(Session *s, VsCommand c) {
    VsUi *u = vs(s);
    if (key(c, "Q")) {
        u->input = u->input == VS_MODE_NEWS ? VS_MODE_MENU : VS_IDLE;
    } else if (key(c, "B")) {
        u->input = VS_MODE_NEWS;
        vs_menu(s, 1);
    } else if (key(c, "N") && u->input == VS_MODE_NEWS) {
        VsCommand order = vs_command(c.argument);
        if (key(order, "NUMBER")) {
            vs_request_setting(s, VS_MODE_SET, 0, 0, 0, 0);
        } else if (key(order, "RELATED")) {
            vs_request_setting(s, VS_MODE_SET, 1, 0, 0, 0);
        } else if (!*order.key) {
            vs_request_setting(s, VS_MODE_SET, !u->related, 0, 0, 0);
        } else {
            bad(s);
        }
    } else if (key(c, "P")) {
        mmm_profile(s, c.argument);
    } else if (key(c, "T")) {
        telegram_preference(s, vs_command(c.argument));
    } else if (!key(c, "PROTOCOL") || !mmm_ui_transfer_protocol(s, c.argument)) {
        bad(s);
    }
}

static void withdraw_answer(Session *s, VsCommand c) {
    VsUi *u = vs(s);
    u->input = VS_IDLE;
    if (!key(c, "Y") || !u->current) {
        return;
    }
    if (u->common.screen == MAIL_SCREEN) {
        mmm_mail_numbered(s, MMM_MAIL_DELETE, u->current);
        return;
    }
    mmm_withdraw_confirmed(s, u->current);
}

/* A numbered R command and an answer to its prompt start in ascending order. */
static int read_number(Session *s, const char *number) {
    uint32_t id;
    if (!mmm_number(number, &id)) {
        return 0;
    }
    vs(s)->descending = 0;
    vs_read_body(s, id);
    return 1;
}

static int pending_input(Session *s, VsCommand c, char *line) {
    VsUi *u = vs(s);
    switch (u->input) {
    case VS_DIRECT_MENU:
        direct_menu(s, c);
        return 1;
    case VS_POST_BOARD:
    case VS_POST_PARENT:
        direct_destination(s, c, line);
        return 1;
    case VS_READ_START:
        u->input = VS_IDLE;
        if (!*line) {
            u->descending = 1;
            vs_request_page(s, VS_SELECT, 0, 0, 1, 0);
        } else if (!read_number(s, line) && !key(c, "Q")) {
            bad(s);
        }
        return 1;
    case VS_POINTER_MENU:
    case VS_POINTER_DATE:
        pointer(s, c);
        return 1;
    case VS_MODE_MENU:
    case VS_MODE_NEWS:
        mode_input(s, c);
        return 1;
    case VS_WITHDRAW_CONFIRM:
        withdraw_answer(s, c);
        return 1;
    case VS_FINDER:
        if (key(c, "Q")) {
            u->input = VS_IDLE;
        } else if (key(c, "S")) {
            checked_file_command(s, "find", c.argument);
        } else {
            bad(s);
        }
        return 1;
    case VS_BATCH:
        batch(s, c);
        return 1;
    default:
        return 0;
    }
}

static int direct_screen(const VsUi *u) {
    return u->common.screen == MAIN_SCREEN || u->common.screen == BOARD_SCREEN;
}

/* Jump is available beyond the posting screens. Only those screens
 * interpret a malformed semicolon chain as a failed direct command. */
static int direct_input(Session *s, const char *line) {
    VsUi *u = vs(s);
    if (u->input != VS_IDLE && u->input != VS_DIRECT_MENU) {
        return 0;
    }
    VsDirect direct = vs_direct(line);
    if (direct.kind == VS_DIRECT_JUMP) {
        jump(s);
        return 1;
    }
    if (!direct_screen(u)) {
        return 0;
    }
    if (direct.kind == VS_DIRECT_INVALID) {
        if (!strchr(line, ';')) {
            return 0;
        }
        bad(s);
    } else {
        u->direct = direct;
        open_post_board(s);
    }
    return 1;
}

static void login_command(Session *s, VsCommand c, char *line) {
    if (key(c, "LOGIN")) {
        mmm_ui_auth_start(s, c.argument, AUTH_LOGIN);
    } else if (key(c, "REGISTER")) {
        mmm_ui_auth_start(s, c.argument, AUTH_REGISTER);
    } else if (key(c, "UI")) {
        mmm_ui_choose_profile(s, c.argument);
    } else if (!*line || key(c, "?") || key(c, "H")) {
        vs_help(s, "");
    } else if (mmm_ui_text_valid(line, 32)) {
        mmm_ui_auth_start(s, line, AUTH_LOGIN);
    } else {
        bad(s);
    }
}

static void manage_command(Session *s, VsCommand c) {
    if (key(c, "Q")) {
        vs_home(s);
        return;
    }
    command_lowercase(c.key);
    if (!mmm_ui_manage_command(s, c.key, c.argument)) {
        bad(s);
    }
}

/* Use the directory parent, current board or global scope supplied by the screen. */
static int traversal_command(Session *s, VsCommand c, uint32_t scope) {
    if (key(c, "P")) {
        pointer_open(s, scope, c.argument);
    } else if (key(c, "N") || key(c, "NA")) {
        start_targets(s, scope, key(c, "NA"), 0);
    } else {
        return 0;
    }
    return 1;
}

static void directory_command(Session *s, VsCommand c, char *line) {
    VsUi *u = vs(s);
    MmmUi *m = &u->common;
    uint32_t id;
    if (traversal_command(s, c, m->parent)) {
        return;
    }
    if (key(c, "Q")) {
        vs_home(s);
    } else if (key(c, ".")) {
        if (!mmm_pop_board_parent(m)) {
            m->parent = 0;
        }
        mmm_ui_boards(s, 0);
    } else if (key(c, "+") || !*line) {
        mmm_ui_boards(s, 0);
    } else if (key(c, "MORE") && m->next) {
        mmm_ui_boards(s, m->next);
    } else if (key(c, "*")) {
        start_targets(s, m->parent, 0, 1);
    } else if (key(c, "A")) {
        set_mask(s, c.argument, 0);
    } else if (mmm_number(c.key, &id) && id <= m->row_count && !*c.argument) {
        vs_select_board_id(s, m->rows[id - 1]);
    } else {
        vs_select_board(s, line);
    }
}

static void board_command(Session *s, VsCommand c) {
    VsUi *u = vs(s);
    MmmUi *m = &u->common;
    if (traversal_command(s, c, s->core.board)) {
        return;
    }
    if (key(c, "Q")) {
        vs_home(s);
    } else if (key(c, ".")) {
        mmm_ui_boards(s, 0);
    } else if (key(c, "*") && !*c.argument) {
        mmm_ui_subboards(s, s->core.board);
    } else if (key(c, "R")) {
        u->selector_root = 0;
        u->read_related = 0;
        if (!*c.argument) {
            u->input = VS_READ_START;
        } else if (!read_number(s, c.argument)) {
            bad(s);
        }
    } else if (key(c, "L")) {
        titles(s, c.argument);
    } else if (key(c, "MORE") && m->next) {
        vs_request_page(s, VS_LIST, 0, m->next, u->page_backwards, 0);
    } else if (key(c, "W")) {
        start_post(s, 0);
    } else if (key(c, "A")) {
        set_mask(s, c.argument, s->core.board);
    } else if (key(c, "#")) {
        mmm_simple_operation(s, '!', 'i', s->core.board, JOB_MANAGE);
    } else if (key(c, "J") || key(c, "DJ")) {
        jump(s);
    } else {
        bad(s);
    }
}

/* NF validates its date before entering the filer and resets the path.
 * F instead clears the selection and lets the filer resolve the supplied path. */
static int open_section(Session *s, VsCommand c) {
    VsUi *u = vs(s);
    MmmUi *m = &u->common;
    if (key(c, "B")) {
        if (*c.argument) {
            mmm_reset_board_path(m);
            vs_select_board(s, c.argument);
        } else {
            mmm_ui_root_boards(s);
        }
    } else if (key(c, "NF")) {
        char day[11];
        if (!normalize_date(c.argument, day) || !mmm_select_file_news(s, day)) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_VS_FILE_DATE, NULL);
            return 1;
        }
        m->screen = FILER_SCREEN;
        m->file_path[0] = 0;
        mmm_ui_file_page(s, 0);
    } else if (key(c, "F")) {
        m->screen = FILER_SCREEN;
        m->selected_file = 0;
        mmm_file_enter(s, c.argument);
    } else if (key(c, "M")) {
        m->screen = MAIL_SCREEN;
        u->current = 0;
        u->mail_reading = 0;
        mmm_mail_list(s, MAIL_LIST_INBOX, 0);
    } else {
        return 0;
    }
    return 1;
}

static void main_command(Session *s, VsCommand c, const char *line) {
    VsUi *u = vs(s);
    if (traversal_command(s, c, 0) || open_section(s, c)) {
        return;
    }
    if (key(c, "C") && (!*c.argument || !strcmp(c.argument, "1"))) {
        mmm_chat_control(s, MMM_CHAT_JOIN);
    } else if (key(c, "D")) {
        u->input = VS_DIRECT_MENU;
        vs_menu(s, 1);
    } else if (key(c, "J") || key(c, "DJ")) {
        jump(s);
    } else if (key(c, "U")) {
        u->input = VS_MODE_MENU;
        vs_menu(s, 1);
    } else if (key(c, "A")) {
        mmm_simple_operation(s, '!', 'U', 0, JOB_MANAGE);
    } else if (key(c, "#")) {
        mmm_simple_operation(s, '!', 'V', 0, JOB_MANAGE);
    } else if (key(c, "I") || key(c, "_")) {
        session_display_version(s);
    } else if (key(c, "X")) {
        u->quiet = !u->quiet;
        vs_menu(s, 0);
    } else if (key(c, "O")) {
        mmm_off(s, 1);
    } else if (!*line) {
        vs_menu(s, 0);
    } else {
        bad(s);
    }
}

static void screen_command(Session *s, VsCommand c, char *line) {
    uint32_t id;
    switch (vs(s)->common.screen) {
    case OPEN_SCREEN:
    case NEW_SCREEN:
        read_command(s, c);
        break;
    case FILER_SCREEN:
        files(s, c);
        break;
    case MAIL_SCREEN:
        mailbox(s, c);
        break;
    case MANAGE_SCREEN:
        manage_command(s, c);
        break;
    case GAMES_SCREEN:
        if (key(c, "Q") || key(c, "0")) {
            vs_home(s);
        } else if (mmm_number(c.key, &id)) {
            mmm_games(s, id);
        } else {
            bad(s);
        }
        break;
    case NOTES_SCREEN:
        directory_command(s, c, line);
        break;
    case BOARD_SCREEN:
        board_command(s, c);
        break;
    default:
        main_command(s, c, line);
        break;
    }
}

void vs_line(Session *s, char *line) {
    VsUi *u = vs(s);
    MmmUi *m = &u->common;
    if (m->screen == CHAT_SCREEN) {
        chat_line(s, line);
        return;
    }
    if (m->screen == TALK_SCREEN) {
        if (!strcmp(line, "Q") || !strcmp(line, "q")) {
            vs_home(s);
        } else {
            mmm_conference_line(s, line);
        }
        return;
    }
    VsCommand c = vs_command(line);
    if (!s->core.user) {
        login_command(s, c, line);
        return;
    }
    if (direct_input(s, line)) {
        return;
    }
    if (key(c, "H") || key(c, "?")) {
        vs_help(s, c.argument);
        return;
    }
    if (pending_input(s, c, line)) {
        return;
    }
    if (vs_telegram_command(s, c)) {
        return;
    }
    if (!u->scan && direct_screen(u) && extensions(s, c)) {
        return;
    }
    screen_command(s, c, line);
}
