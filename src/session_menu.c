#define _POSIX_C_SOURCE 200809L
#include "app_limits.h"
#include "board_features.h"
#include "list_navigation_protocol.h"
#include "registration_policy.h"
#include "session_internal.h"
#include "session_display.h"
#include "vault_commands.h"
#include <stdio.h>
#include <string.h>

/* Leave room for a command prefix and the current vault path. */
enum { MENU_COMMAND_CAPACITY = INPUT_LINE_MAX + 128 };

int session_impl_door_command(Session *s, char *line) {
    if (!strcmp(line, "GAME") || !strcmp(line, "GAMES") || !strncmp(line, "DOOR ", 5)) {
        BoardRequest q = {0};
        q.op = '}';
        q.action = 'J';
        const char *end;
        if (line[0] == 'D' && (!session_impl_number_arg(line + 5, &q.number, &end) || *end ||
                               !s->connection.binary_allowed)) {
            session_impl_emit(s, "ERR command\r\n");
            return 1;
        }
        int structured = s->core.structured;
        if (!q.number && rtbbs(s)->presentation.game_menu) {
            s->core.structured = 1;
        }
        session_impl_submit(s, &q);
        s->core.structured = structured;
        return 1;
    }

    return 0;
}

static void selection_notice(Session *s, DisplayScreen notice, int interactive, int en) {
    if (interactive) {
        session_display_menu_or_notice(s, notice, NULL);
    } else {
        const char *wire;
        switch (notice) {
        case DISPLAY_GUIDE_UI_SAVE_FAILED:
            wire = en ? "UI selected; preference was not saved.\r\n"
                      : "UIを選択しましたが、設定を保存できませんでした。\r\n";
            break;
        case DISPLAY_GUIDE_UI_SESSION_ONLY:
            wire =
                en ? "UI selected for this connection.\r\n" : "この接続中のUIを選択しました。\r\n";
            break;
        case DISPLAY_GUIDE_UI_BUSY:
            wire = en ? "Finish the current operation before changing UI.\r\n"
                      : "操作を終了してからUIを切り替えてください。\r\n";
            break;
        default:
            wire = en ? "UI selection is not permitted or unavailable.\r\n"
                      : "選択できないUI、または選択が許可されていません。\r\n";
            break;
        }
        session_impl_emit(s, wire);
    }
}

/* The selected adapter can change during session_ui_choose. Capture display settings first. */
static void choose_ui(Session *s, const char *line) {
    int en = rtbbs(s)->presentation.ui.language == LANGUAGE_EN;
    int interactive = session_rtbbs_display_available(s);
    const SessionUiConfig *config = &s->ui_binding.config;
    if (!strcmp(line, "UI")) {
        session_ui_list_choices(s, rtbbs(s)->presentation.ui.enabled);
        session_impl_prompt(s);
        return;
    }
    char name[UI_PROFILE_NAME_MAX + 1];
    const char *input = line + 3;
    int reset = !strcmp(input, "RESET");
    if (rtbbs(s)->presentation.ui.enabled && !strcmp(input, "CANCEL")) {
        session_impl_prompt(s);
        return;
    }
    if (rtbbs(s)->presentation.ui.enabled && !reset) {
        input = session_ui_choice_name(s, input);
    }
    if (reset) {
        input = config->adapters[config->default_index]->name;
    }
    size_t n = strlen(input);
    if (!n || n >= sizeof(name)) {
        session_impl_emit(s, "ERR UI\r\n");
        session_impl_prompt(s);
        return;
    }
    for (size_t i = 0; i <= n; i++) {
        name[i] = input[i] >= 'A' && input[i] <= 'Z' ? (char)(input[i] + 32) : input[i];
    }
    SessionUiSelection result = session_ui_choose(s, name);
    DisplayScreen notice;
    if (result == SESSION_UI_SELECTED || result == SESSION_UI_UNCHANGED) {
        if (s->core.user && session_ui_save_choice(s, reset ? "" : name)) {
            session_impl_prompt(s);
            return;
        }
        notice = s->core.user ? DISPLAY_GUIDE_UI_SAVE_FAILED : DISPLAY_GUIDE_UI_SESSION_ONLY;
    } else {
        notice = result == SESSION_UI_BUSY ? DISPLAY_GUIDE_UI_BUSY : DISPLAY_GUIDE_UI_DENIED;
    }
    selection_notice(s, notice, interactive, en);
    session_impl_prompt(s);
}

static void pager_input(Session *s, const char *line) {
    if (rtbbs(s)->reading.reader.active && (!strcmp(line, "F") || !strcmp(line, "f"))) {
        session_impl_queue_text(s,
                                rtbbs(s)->presentation.page + rtbbs(s)->presentation.page_offset);
        session_impl_page_clear(s);
        rtbbs(s)->reading.reader.automatic = 1;
        return;
    }
    if (!*line) {
        session_impl_page_next(s);
    } else if (!strcmp(line, "Q") || !strcmp(line, "q") || !strcmp(line, "/CANCEL")) {
        int help = rtbbs(s)->presentation.help_page;
        rtbbs(s)->reading.reader.active = 0;
        if (!help) {
            rtbbs(s)->reading.check.active = 0;
        }
        session_impl_page_clear(s);
        if (!help) {
            session_impl_emit(s, rtbbs(s)->editor.editing ? "PREVIEW CLOSED\r\n" : "CANCELLED\r\n");
        } else if (session_rtbbs_display_available(s)) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_RT_HELP_CLOSED, NULL);
        } else {
            session_impl_queue_text(s, ui_text(&rtbbs(s)->presentation.ui, MSG_HELP_CLOSED));
        }
    } else if (!strcmp(line, "PAGER OFF") || !strcmp(line, "OFF")) {
        rtbbs(s)->presentation.pager_enabled = 0;
        session_impl_queue_text(s,
                                rtbbs(s)->presentation.page + rtbbs(s)->presentation.page_offset);
        session_impl_page_clear(s);
        session_impl_emit(s, "PAGER OFF\r\n");
    } else {
        session_rtbbs_page_prompt(s);
    }
    session_impl_prompt(s);
}

static void move_reader(Session *s, ReaderMove move, uint32_t distance) {
    SessionReading *reading = &rtbbs(s)->reading;
    ReaderPosition next =
        reading->scan.op == 'm'
            ? mail_navigation_move(&rtbbs(s)->mail_state.mail, move, reading->scan.descending,
                                   distance)
            : reader_move(move, s->core.current, reading->scan.descending, distance);
    reading->scan.cursor = next.cursor;
    reading->scan.descending = next.descending;
}

static void continue_reader(Session *s) {
    SessionReading *reading = &rtbbs(s)->reading;
    if (reading->scan.cursor) {
        session_rtbbs_submit_scan(s, &reading->scan);
    } else {
        reading->reader.active = 0;
        session_rtbbs_scan_end(s);
        session_impl_prompt(s);
    }
}

/* Other commands leave the reader and continue through the normal input path. */
static int reader_input(Session *s, const char *line) {
    SessionReading *reading = &rtbbs(s)->reading;
    if (!strcmp(line, "P") || !strcmp(line, "L")) {
        reading->reader.automatic = 0;
        ReaderMove move = *line == 'P' ? READER_PREVIOUS : READER_REPEAT;
        move_reader(s, move, 1);
        if (reading->scan.cursor) {
            session_rtbbs_submit_scan(s, &reading->scan);
        } else {
            session_impl_emit(s, "SCAN END\r\n");
        }
        return 1;
    }
    if (!strcmp(line, "F")) {
        reading->reader.automatic = 1;
        return 1;
    }
    if (reading->reader.automatic) {
        reading->reader.automatic = 0;
        session_impl_page_clear(s);
        if (!*line || !strcmp(line, "STOP")) {
            reading->reader.active = 0;
            session_impl_prompt(s);
            return 1;
        }
    }
    if (*line == '+' || *line == '-') {
        uint32_t distance = 1;
        const char *tail;
        if (line[1] &&
            (!session_impl_number_arg(line + 1, &distance, &tail) || *tail || !distance)) {
            session_impl_emit(s, "ERR relative distance\r\n");
            session_impl_prompt(s);
            return 1;
        }
        ReaderMove move = *line == '-' ? READER_BACKWARD : READER_FORWARD;
        move_reader(s, move, distance);
        continue_reader(s);
        return 1;
    }
    if (!*line || !strcmp(line, "CONTINUE")) {
        continue_reader(s);
        return 1;
    }
    reading->reader.active = 0;
    if (!strcmp(line, "0") || !strcmp(line, "Q") || !strcmp(line, "q") || !strcmp(line, "STOP") ||
        !strcmp(line, "/CANCEL")) {
        session_rtbbs_simple_notice(s, DISPLAY_GUIDE_RT_SCAN_STOP, MSG_SCAN_STOP);
        session_impl_prompt(s);
        return 1;
    }
    return 0;
}

static int awaiting_field(const SessionRtbbsState *state) {
    return state->presentation.ui.input || state->presentation.classic_input ||
           state->mail_state.mail_input || state->mail_state.mail.delete_id;
}

static void language_command(Session *s, const char *line) {
    char mapped[MENU_COMMAND_CAPACITY];
    Language *language = &rtbbs(s)->presentation.ui.language;
    if (line[4] && (session_display_language_list(s, line + 5) ||
                    session_display_language_save(s, line + 5, *language))) {
        session_impl_prompt(s);
        return;
    }
    int selected = !line[4] || session_display_choose_language(s, line + 5, language);
    if (session_rtbbs_display_available(s)) {
        session_display_menu_or_notice(
            s, selected ? DISPLAY_LANGUAGE_CHANGED : DISPLAY_LANGUAGE_ERROR, NULL);
    } else if (selected) {
        snprintf(mapped, sizeof(mapped), ui_text(&rtbbs(s)->presentation.ui, MSG_LANGUAGE),
                 session_display_language(s, *language));
        session_impl_queue_text(s, mapped);
    } else {
        session_impl_queue_text(s, ui_text(&rtbbs(s)->presentation.ui, MSG_ERR_LANGUAGE));
    }
    session_impl_prompt(s);
}

static void enter_games(Session *s) {
    if (!s->core.user) {
        session_impl_emit(s, "ERR login required\r\n");
        session_impl_prompt(s);
        return;
    }
    rtbbs(s)->presentation.game_menu = 1;
    rtbbs(s)->files.vault_mode = rtbbs(s)->mail_state.mail_mode =
        rtbbs(s)->conversation.gather.mode = 0;
    rtbbs(s)->presentation.classic_area = CM_MAIN;
    session_rtbbs_command(s, "GAMES");
    session_impl_prompt(s);
}

static void game_input(Session *s, char *line) {
    char mapped[MENU_COMMAND_CAPACITY];
    if (!strcmp(line, "0") || !strcmp(line, "EXIT") || !strcmp(line, "MENU")) {
        rtbbs(s)->presentation.game_menu = 0;
        rtbbs(s)->presentation.ui.view = UI_HOME;
        rtbbs(s)->presentation.classic_area = CM_MAIN;
        session_impl_show_menu(s, 1);
        session_impl_prompt(s);
        return;
    }
    if (!*line || !strcmp(line, "L") || !strcmp(line, "?") || !strcmp(line, "H")) {
        session_rtbbs_command(s, "GAMES");
        session_impl_prompt(s);
        return;
    }
    uint32_t id;
    const char *tail;
    if (session_impl_number_arg(line, &id, &tail) && !*tail && id) {
        snprintf(mapped, sizeof(mapped), "DOOR %u", id);
        session_rtbbs_command(s, mapped);
        session_impl_prompt(s);
        return;
    }
    if (!strncmp(line, "DOOR ", 5) || !strncmp(line, "LANG ", 5) || !strcmp(line, "PING") ||
        !strcmp(line, "QUIT") || !strcmp(line, "LOGOUT")) {
        session_rtbbs_command(s, line);
        session_impl_prompt(s);
        return;
    }
    session_display_menu_or_notice(s, DISPLAY_GUIDE_RT_GAME_SELECT, NULL);
    session_impl_prompt(s);
}

static void report_next(Session *s) {
    char mapped[MENU_COMMAND_CAPACITY];
    if (!rtbbs(s)->reading.report.next) {
        session_rtbbs_simple_notice(s, DISPLAY_GUIDE_RT_NO_PAGE, MSG_NO_PAGE);
        session_impl_prompt(s);
        return;
    }
    if (report_navigation_command(&rtbbs(s)->reading.report, mapped, sizeof(mapped))) {
        session_rtbbs_command(s, mapped);
    }
    session_impl_prompt(s);
}

static void enter_vault(Session *s) {
    if (!s->core.user) {
        session_impl_emit(s, "ERR login required\r\n");
        session_impl_prompt(s);
        return;
    }
    if (!board_feature_enabled("vault")) {
        session_impl_emit(s, "ERR feature disabled\r\n");
        session_impl_prompt(s);
        return;
    }
    rtbbs(s)->files.vault_mode = 1;
    rtbbs(s)->mail_state.mail_mode = 0;
    session_rtbbs_command(s, "FILES");
    session_impl_prompt(s);
}

static void vault_children_next(Session *s) {
    if (!rtbbs(s)->files.vault.next) {
        session_impl_emit(s, "END CHILDREN\r\n");
        session_impl_prompt(s);
        return;
    }
    BoardRequest q = {0};
    q.op = 'Y';
    q.action = VAULT_CMD_CHILDREN;
    q.number = rtbbs(s)->files.vault.next;
    strcpy(q.body, vault_navigation_path(&rtbbs(s)->files.vault));
    session_rtbbs_submit_display(s, &q);
}

static int vault_selection(Session *s, const char *line, char *mapped, size_t capacity) {
    const char *end;
    uint32_t selected;
    if (!session_impl_number_arg(line, &selected, &end) || *end) {
        session_impl_emit(s, "ERR file number\r\n");
        return 0;
    }
    if (rtbbs(s)->files.vault.child_view) {
        const char *path = vault_children_select(&rtbbs(s)->files.vault, selected);
        if (!path) {
            session_impl_emit(s, "ERR board number\r\n");
            session_impl_prompt(s);
            return 0;
        }
        snprintf(mapped, capacity, "FILEBOARD %s", path);
    } else {
        rtbbs(s)->files.file_selecting = selected;
        snprintf(mapped, capacity, "FILE %u", selected);
    }
    return 1;
}

static void file_page(const Ui *ui, char *mapped, size_t capacity) {
    if (ui->view == UI_FILES && ui->file_mode) {
        const char *command = ui->file_mode == 3   ? "FILENEWSFROM"
                              : ui->file_mode == 1 ? "FILESEARCHFROM"
                                                   : "FILESINFROM";
        snprintf(mapped, capacity, "%s %u %s", command, ui->next, ui->file_query);
        return;
    }
    const char *command = ui->view == UI_FILEBOARDS       ? "FILEBOARDS"
                          : ui->view == UI_FILECATEGORIES ? "FILECATEGORIES"
                                                          : "FILES";
    snprintf(mapped, capacity, "%s %u", command, ui->next);
}

static void vault_action(VaultNavigation *vault, const char *line, char *mapped, size_t capacity) {
    const char *path = vault_navigation_path(vault);
    if (!strcmp(line, "L")) {
        vault->child_view = 0;
        snprintf(mapped, capacity, "FILESIN %s", path);
    } else if (!strncmp(line, "UIN ", 4)) {
        snprintf(mapped, capacity, "ZUPLOADIN %s", line + 4);
    } else if (!strcmp(line, "BOARDS") || !strcmp(line, "DIR")) {
        snprintf(mapped, capacity, "FILECHILDREN %s", path);
    } else if (!strcmp(line, "U") || !strncmp(line, "U ", 2)) {
        snprintf(mapped, capacity, "UPLOAD %s|%s", path, line[1] ? line + 2 : "");
    } else if (!strncmp(line, "D ", 2)) {
        snprintf(mapped, capacity, "DOWNLOAD %s", line + 2);
    } else if (!strncmp(line, "N ", 2)) {
        snprintf(mapped, capacity, "FILENEWS %s|%s", path, line + 2);
    } else if (!strncmp(line, "S ", 2)) {
        snprintf(mapped, capacity, "FILESEARCH %s|%s", path, line + 2);
    } else if (!strcmp(line, "C")) {
        snprintf(mapped, capacity, "FILECATEGORIES");
    } else if (!strncmp(line, "I ", 2)) {
        snprintf(mapped, capacity, "FILEBOARD %s", line + 2);
    } else if (!strncmp(line, "CD ", 3)) {
        if (strcmp(path, "-")) {
            snprintf(mapped, capacity, "FILEBOARD %s/%s", path, line + 3);
        } else {
            snprintf(mapped, capacity, "FILEBOARD %s", line + 3);
        }
    } else {
        snprintf(mapped, capacity, "%s", line);
    }
}

static int mail_command(const char *line) {
    return !strcmp(line, "MAIL") || !strncmp(line, "MAIL ", 5);
}

static void vault_input(Session *s, const char *line) {
    char mapped[MENU_COMMAND_CAPACITY];
    if (!strcmp(line, "CD ..")) {
        line = "0";
    }
    if (mail_command(line)) {
        rtbbs(s)->files.vault_mode = 0;
    }
    char parent[49];
    if (!strcmp(line, "0") && vault_navigation_parent(&rtbbs(s)->files.vault, parent)) {
        snprintf(mapped, sizeof(mapped), "FILEBOARD %s", parent);
        session_rtbbs_command(s, mapped);
        session_impl_prompt(s);
        return;
    }
    if (!strcmp(line, "0") || !strcmp(line, "EXIT")) {
        rtbbs(s)->files.vault_mode = 0;
        rtbbs(s)->presentation.ui.view = UI_HOME;
        session_impl_show_menu(s, 1);
        session_impl_prompt(s);
        return;
    }
    if (!strcmp(line, "H") || !strcmp(line, "?")) {
        session_impl_show_help(s, "FILES");
        session_impl_prompt(s);
        return;
    }
    if (!strcmp(line, "+")) {
        if (rtbbs(s)->files.vault.child_view) {
            vault_children_next(s);
            return;
        }
        if (!rtbbs(s)->presentation.ui.next) {
            session_rtbbs_simple_notice(s, DISPLAY_GUIDE_RT_NO_PAGE, MSG_NO_PAGE);
            session_impl_prompt(s);
            return;
        }
        file_page(&rtbbs(s)->presentation.ui, mapped, sizeof(mapped));
    } else if (*line >= '0' && *line <= '9') {
        if (!vault_selection(s, line, mapped, sizeof(mapped))) {
            return;
        }
    } else {
        vault_action(&rtbbs(s)->files.vault, line, mapped, sizeof(mapped));
    }
    session_rtbbs_command(s, mapped);
    session_impl_prompt(s);
}

static void menu_field(Session *s, const char *line) {
    char mapped[MENU_COMMAND_CAPACITY];
    int input = rtbbs(s)->presentation.ui.input;
    rtbbs(s)->presentation.ui.input = 0;
    if (!strcmp(line, "/CANCEL")) {
        session_impl_emit(s, "CANCELLED\r\n");
    } else {
        snprintf(mapped, sizeof(mapped), "%s %s",
                 input == UI_LOGIN          ? "LOGIN"
                 : input == UI_REGISTER     ? "REGISTER"
                 : input == UI_POST         ? "POST"
                 : input == UI_SEARCH_INPUT ? "SEARCH"
                                            : "RESPOND",
                 line);
        session_rtbbs_command(s, mapped);
    }
    session_impl_prompt(s);
}

static void reset_menu(Ui *ui, int enabled) {
    Language language = ui->language;
    memset(ui, 0, sizeof(*ui));
    ui->language = language;
    ui->enabled = enabled;
}

static void next_page(const Ui *ui, char *mapped, size_t capacity) {
    switch (ui->view) {
    case UI_AUDIT:
        session_impl_audit_command(ui, ui->next, mapped, capacity);
        return;
    case UI_FILES:
    case UI_FILEBOARDS:
    case UI_FILECATEGORIES:
        file_page(ui, mapped, capacity);
        return;
    case UI_FILEAUDIT:
        snprintf(mapped, capacity, "FILEAUDIT %u", ui->next);
        return;
    case UI_SEARCH:
        snprintf(mapped, capacity, "SEARCHFROM %u %s", ui->next, ui->search);
        return;
    case UI_FIND:
    case UI_NEWS:
        snprintf(mapped, capacity, "%s %u %s", ui->view == UI_NEWS ? "NEWSFROM" : "FINDFROM",
                 ui->next, ui->find_query);
        return;
    case UI_PROFILES:
        snprintf(mapped, capacity, "PROFILESFROM %u %s", ui->next, ui->profile_query);
        return;
    case UI_TREE:
        snprintf(mapped, capacity, "TREE %u %u", ui->tree, ui->next);
        return;
    case UI_UNREAD:
        snprintf(mapped, capacity, "UNREAD %u %u", ui->unread_root, ui->next);
        return;
    default:
        break;
    }
    const char *command = "LIST";
    if (ui->view == UI_BOARDS) {
        command = "BOARDS";
    } else if (ui->view == UI_NOTES) {
        command = ui->notes_unread ? "NOTES UNREAD" : "NOTES";
    } else if (ui->view == UI_MEMBERS) {
        command = "MEMBERS";
    }
    snprintf(mapped, capacity, "%s %u", command, ui->next);
}

static void login_key(Session *s, char key) {
    if (s->core.user) {
        session_impl_emit(s, "ERR logout first\r\n");
    } else if (!s->core.member_mode) {
        session_impl_emit(s, "ERR members disabled\r\n");
    } else if (key == 'G' && (members_auto_ids() || members_registration_mode() == 2)) {
        session_rtbbs_command(s, "REGISTER");
        return;
    } else {
        rtbbs(s)->presentation.ui.input = key == 'L' ? UI_LOGIN : UI_REGISTER;
    }
    session_impl_prompt(s);
}

static void compose_key(Session *s, char key) {
    if (key == 'R' && !s->core.current) {
        session_impl_emit(s, "ERR no current article\r\n");
    } else if (s->core.member_mode && !s->core.user) {
        BoardRequest q = {0};
        q.op = 'e';
        q.action = '?';
        q.number = key == 'R' ? s->core.current : 0;
        session_impl_submit(s, &q);
    } else {
        rtbbs(s)->presentation.ui.input = key == 'W' ? UI_POST : UI_REPLY;
    }
    session_impl_prompt(s);
}

static const char *shortcut(char key) {
    static const struct {
        char key;
        const char *command;
    } shortcuts[] = {
        {'E', "FILES"}, {'K', "UNREAD"},  {'J', "NEXTBOARD"}, {'B', "BOARDS"},
        {'N', "LIST"},  {'U', "UNREAD"},  {'F', "NEW"},       {'P', "PARENT"},
        {'C', "CHILD"}, {'>', "NEXT"},    {'<', "PREV"},      {'T', "TREE"},
        {'S', "SEEN"},  {'I', "ACCOUNT"}, {'O', "LOGOUT"},    {'Q', "QUIT"},
    };
    for (size_t i = 0; i < sizeof(shortcuts) / sizeof(shortcuts[0]); i++) {
        if (shortcuts[i].key == key) {
            return shortcuts[i].command;
        }
    }
    return NULL;
}

/* Both prepare helpers return zero when the interaction is finished.
 * On success an empty buffer passes the original input to the command chain. */
static int prepare_key_command(Session *s, char key, char *mapped, size_t capacity) {
    Ui *ui = &rtbbs(s)->presentation.ui;
    if (key >= 'a' && key <= 'z') {
        key -= 'a' - 'A';
    }
    const char *command = shortcut(key);
    if (command) {
        snprintf(mapped, capacity, "%s", command);
        return 1;
    }
    switch (key) {
    case 'H':
        session_impl_show_help(s, "");
        session_impl_prompt(s);
        return 0;
    case 'V':
        if (ui->view == UI_AUDIT) {
            session_impl_audit_command(ui, 0, mapped, capacity);
        } else {
            snprintf(mapped, capacity, "AUDIT");
        }
        break;
    case 'A':
        ui->next_after_seen = 1;
        snprintf(mapped, capacity, "SEEN");
        break;
    case 'X':
        ui->input = UI_SEARCH_INPUT;
        session_impl_prompt(s);
        return 0;
    case 'G':
    case 'L':
        if (key == 'G' && s->core.user && ui->view == UI_ARTICLE && s->core.current) {
            snprintf(mapped, capacity, "GET %u", s->core.current);
            break;
        }
        login_key(s, key);
        return 0;
    case 'W':
    case 'R':
        compose_key(s, key);
        return 0;
    case '+':
        if (!ui->next) {
            session_rtbbs_simple_notice(s, DISPLAY_GUIDE_RT_NO_PAGE, MSG_NO_PAGE);
            session_impl_prompt(s);
            return 0;
        }
        next_page(ui, mapped, capacity);
        break;
    default:
        break;
    }
    return 1;
}

static void file_number_hint(Session *s) {
    const int where = rtbbs(s)->presentation.ui.view;
    if (where == UI_FILEAUDIT) {
        session_rtbbs_simple_notice(s, DISPLAY_RT_VAUDIT_HINT, MSG_VAUDIT_HINT);
    } else if (where == UI_FILEBOARDS) {
        session_rtbbs_simple_notice(s, DISPLAY_RT_VBOARDS_HINT, MSG_VBOARDS_HINT);
    } else {
        session_rtbbs_simple_notice(s, DISPLAY_RT_VCATEGORIES_HINT, MSG_VCATEGORIES_HINT);
    }
    session_impl_prompt(s);
}

static int prepare_number_command(Session *s, const char *line, char *mapped, size_t capacity) {
    const Ui *ui = &rtbbs(s)->presentation.ui;
    uint32_t id;
    const char *tail;
    if (ui->view == UI_AUDIT) {
        if (!session_impl_audit_number(line, &id)) {
            session_impl_emit(s, "ERR audit cursor\r\n");
            session_impl_prompt(s);
            return 0;
        }
        session_impl_audit_command(ui, id, mapped, capacity);
        return 1;
    }
    if (!session_impl_number_arg(line, &id, &tail) || *tail) {
        return 1;
    }
    if (ui->view == UI_FILEAUDIT || ui->view == UI_FILEBOARDS || ui->view == UI_FILECATEGORIES) {
        file_number_hint(s);
        return 0;
    }
    snprintf(mapped, capacity, "%s %u",
             ui->view == UI_BOARDS                          ? "BOARD"
             : ui->view == UI_MEMBERS                       ? "MEMBER"
             : ui->view == UI_PROFILES                      ? "PROFILEID"
             : ui->view == UI_FILES                         ? "FILE"
             : (ui->view == UI_FIND || ui->view == UI_NEWS) ? "READGLOBAL"
                                                            : "READ",
             id);
    return 1;
}

static void main_menu_input(Session *s, char *line) {
    Ui *ui = &rtbbs(s)->presentation.ui;
    if (!strcmp(line, "MENU")) {
        rtbbs(s)->presentation.classic_area = CM_MAIN;
        reset_menu(ui, 1);
        session_impl_show_menu(s, 1);
        session_impl_prompt(s);
        return;
    }
    if (!rtbbs(s)->presentation.ui.enabled) {
        if (!strcmp(line, "RAW")) {
            session_impl_queue_text(s, "RAW\r\n");
        } else {
            session_rtbbs_command(s, line);
        }
        return;
    }
    if (ui->input) {
        menu_field(s, line);
        return;
    }
    if (!strcmp(line, "RAW")) {
        reset_menu(ui, 0);
        session_impl_queue_text(s, "\r\nRAW\r\n");
        return;
    }
    if (!strcmp(line, "?")) {
        rtbbs(s)->presentation.ui.view = UI_HOME;
        rtbbs(s)->presentation.ui.next = 0;
        session_impl_show_menu(s, 1);
        session_impl_prompt(s);
        return;
    }
    char mapped[MENU_COMMAND_CAPACITY];
    mapped[0] = 0;
    if (*line && !line[1] && !prepare_key_command(s, *line, mapped, sizeof(mapped))) {
        return;
    }
    if (!*mapped && *line >= '0' && *line <= '9' &&
        !prepare_number_command(s, line, mapped, sizeof(mapped))) {
        return;
    }
    session_rtbbs_command(s, *mapped ? mapped : line);
    if (!s->core.pending) {
        rtbbs(s)->presentation.ui.next_after_seen = 0;
    }
    session_impl_prompt(s);
}

void session_impl_command(Session *s, char *line) {
    if ((!strcmp(line, "UI") || !strncmp(line, "UI ", 3)) && !session_secret(s) &&
        !rtbbs(s)->editor.editing) {
        choose_ui(s, line);
        return;
    }
    if (rtbbs(s)->conversation.chatting) {
        session_impl_chat_input(s, line);
        return;
    }
    if (rtbbs(s)->presentation.page[0]) {
        pager_input(s, line);
        return;
    }
    if (rtbbs(s)->conversation.gather.mode) {
        session_impl_gather_input(s, line);
        session_impl_prompt(s);
        return;
    }
    if (rtbbs(s)->reading.reader.active && reader_input(s, line)) {
        return;
    }
    if (rtbbs(s)->auth.password_mode || rtbbs(s)->editor.editing ||
        rtbbs(s)->auth.application.step) {
        session_rtbbs_command(s, line);
        session_impl_prompt(s);
        return;
    }
    if (!awaiting_field(rtbbs(s))) {
        if (!strcmp(line, "LANG") || !strncmp(line, "LANG ", 5)) {
            language_command(s, line);
            return;
        }
        if (rtbbs(s)->presentation.ui.enabled && !*s->connection.connector_token &&
            (!strcmp(line, "GAME") || !strcmp(line, "GAMES"))) {
            enter_games(s);
            return;
        }
    }
    if (rtbbs(s)->presentation.game_menu) {
        game_input(s, line);
        return;
    }
    if (session_impl_classic_commands(s, line)) {
        return;
    }
    if (!strcmp(line, "+") && rtbbs(s)->reading.report.kind != REPORT_NONE) {
        report_next(s);
        return;
    }
    report_navigation_clear(&rtbbs(s)->reading.report);
    if (!rtbbs(s)->presentation.ui.input && !strcmp(line, "VAULT")) {
        enter_vault(s);
        return;
    }
    if (rtbbs(s)->files.vault_mode) {
        vault_input(s, line);
        return;
    }
    if (rtbbs(s)->mail_state.mail_mode || mail_command(line)) {
        session_rtbbs_command(s, line);
        session_impl_prompt(s);
        return;
    }
    main_menu_input(s, line);
}

void session_rtbbs_door_finish(Session *s) {
    if (session_rtbbs_display_available(s)) {
        session_display_menu_or_notice(s, DISPLAY_RT_DOOR_RETURN, NULL);
    } else {
        session_impl_queue_text(s, rtbbs(s)->presentation.ui.language == LANGUAGE_JA
                                       ? "\r\nゲーム終了。BBSへ戻ります。\r\n"
                                       : "\r\nGame ended. Back to BBS.\r\n");
    }
    if (rtbbs(s)->presentation.game_menu && s->core.user && !s->core.closing) {
        session_rtbbs_command(s, "GAMES");
        session_impl_prompt(s);
        return;
    }
    if (rtbbs(s)->presentation.ui.enabled) {
        session_impl_show_menu(s, 0);
    }
    session_impl_prompt(s);
}
