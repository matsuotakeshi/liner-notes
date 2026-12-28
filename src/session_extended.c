#define _POSIX_C_SOURCE 200809L
#include "app_limits.h"
#include "board_features.h"
#include "content_limits.h"
#include "date_filter.h"
#include "list_navigation_core.h"
#include "member_fields.h"
#include "session_profile_request.h"
#include "session_internal.h"
#include "bounded_text.h"
#include "session_display.h"
#include "session_check_request.h"
#include "session_vault_input.h"
#include "session_vault_request.h"
#include "command_word.h"
#include "vault_commands.h"
#include "vault_types.h"
#include <stdio.h>
#include <string.h>

enum { PROFILE_TEXT_BYTES = 320, APPLICATION_KEY_BYTES = 32 };
_Static_assert(APPLICATION_KEY_BYTES <= BOARD_TITLE, "application key must fit in title");

static void vault_password_command(Session *s, RtbbsVaultInput input) {
    int set = input.action == VAULT_CMD_PASSWORD;
    const char *p = input.argument;
    size_t n = strcspn(p, " ");
    if (!s->core.user || !n || n > VAULT_CATEGORY_BYTES ||
        (p[n] && strcmp(p + n, " NONE CONFIRM"))) {
        session_impl_emit(s, "ERR command\r\n");
        return;
    }
    memcpy(rtbbs(s)->auth.filepass_path, p, n);
    rtbbs(s)->auth.filepass_path[n] = 0;
    if (p[n]) {
        if (!set) {
            session_impl_emit(s, "ERR command\r\n");
            return;
        }
        BoardRequest q = {0};
        session_vault_password_request(&q, input.action, rtbbs(s)->auth.filepass_path, "");
        session_impl_submit(s, &q);
    } else {
        char notice[DISPLAY_OUTPUT_MAX];
        int rendered =
            session_rtbbs_display_available(s) &&
            session_display_render(s, set ? DISPLAY_VAULT_NEW_PASSWORD : DISPLAY_VAULT_PASSWORD, 0,
                                   notice, sizeof(notice));
        rtbbs(s)->auth.filepass_setting = set;
        rtbbs(s)->auth.password_mode = set ? 'v' : 'f';
        if (rendered) {
            session_impl_queue_text(s, notice);
        } else {
            session_impl_emit(s, set ? "NEW PASSWORD\r\n" : "PASSWORD\r\n");
        }
    }
}

static const char *vault_syntax_error(RtbbsVaultInput input) {
    if (input.arguments == VAULT_OPTION_FIELDS) {
        return "ERR command\r\n";
    }
    return input.action == VAULT_CMD_COPY ? "ERR file copy\r\n" : "ERR vault syntax\r\n";
}

/* Only the extended FILE verbs share this route. Service and ordinary vault
 * commands have different dispatch positions and board availability rules. */
static int extended_vault_command(Session *s, const char *line) {
    RtbbsVaultInput input;
    if (!session_vault_input(RT_VAULT_EXTENDED, line, &input)) {
        return 0;
    }
    if (input.arguments == VAULT_PASSWORD_FIELDS) {
        vault_password_command(s, input);
        return 1;
    }
    if (input.arguments == VAULT_OPTIONAL_PATH && !input.argument) {
        input.argument = input.action == VAULT_CMD_CHILDREN
                             ? vault_navigation_path(&rtbbs(s)->files.vault)
                             : "-";
    }
    BoardRequest q = {0};
    if (!session_vault_prepare_request(&q, &input)) {
        session_impl_emit(s, vault_syntax_error(input));
        return 1;
    }
    if (!input.display) {
        session_impl_submit(s, &q);
        return 1;
    }

    /* Board selection starts before enqueue. A text report starts only on acceptance. */
    VaultNavigation *selection = NULL;
    if (input.action == VAULT_CMD_BOARDINFO) {
        selection = &rtbbs(s)->files.vault;
        vault_navigation_begin(selection, q.title);
    }
    session_rtbbs_submit_display(s, &q);
    if (selection && !s->core.pending) {
        selection->selecting = 0;
    } else if (input.action == VAULT_CMD_TEXT && s->core.pending) {
        report_navigation_begin(&rtbbs(s)->reading.report, REPORT_FILETEXT, q.number, 0);
    }
    return 1;
}

static int check_command(Session *s, const char *line) {
    if (!strcmp(line, "CHECKMODE AUTO") || !strcmp(line, "CHECKMODE MANUAL")) {
        rtbbs(s)->reading.check.automatic = !strcmp(line, "CHECKMODE AUTO");
        session_impl_emit(s, rtbbs(s)->reading.check.automatic ? "CHECKMODE AUTO\r\n"
                                                               : "CHECKMODE MANUAL\r\n");
        return 1;
    }
    if (strncmp(line, "CHECK ", 6)) {
        return 0;
    }
    const char *kind = line + 6;
    BoardRequest q = {0};
    if (!strcmp(kind, "NEXT")) {
        if (!rtbbs(s)->reading.check.active || rtbbs(s)->reading.check.finished) {
            session_impl_emit(s, "CHECK END; CHECK DONE to save checkpoint\r\n");
        } else {
            session_impl_check_page(s);
        }
        return 1;
    }
    if (!strcmp(kind, "CANCEL")) {
        rtbbs(s)->reading.check.active = 0;
        session_impl_emit(s, "CHECK CANCELLED\r\n");
        return 1;
    }
    if (!strcmp(kind, "DONE")) {
        if (!session_check_commit_request(&q, &rtbbs(s)->reading.check)) {
            session_impl_emit(s, "ERR finish CHECK NEXT first\r\n");
            return 1;
        }
        session_impl_submit(s, &q);
        rtbbs(s)->reading.check.committing = s->core.pending;
        return 1;
    }
    if (!session_check_start_request(&q, &rtbbs(s)->reading.check, kind, s->core.board)) {
        session_impl_emit(
            s, "ERR CHECK ARTICLES [HERE|SUBTREE|ALL]|MAIL|FILES [path]|NEXT|DONE|CANCEL\r\n");
    } else {
        session_impl_submit(s, &q);
    }
    return 1;
}

static int board_group_command(Session *s, const char *line) {
    if (strncmp(line, "SIGOPGROUP ", 11) && strncmp(line, "BOARDGROUP ", 11)) {
        return 0;
    }
    BoardRequest q = {0};
    q.op = '}';
    q.action = *line == 'S' ? 'G' : 'g';
    const char *tail;
    if (!session_impl_number_arg(line + 11, &q.number, &tail) || *tail != ' ' ||
        !session_impl_number_arg(tail + 1, &q.cursor, &tail)) {
        session_impl_emit(s, "ERR command\r\n");
        return 1;
    }
    if (q.action == 'g') {
        if (*tail != ' ' || !session_impl_number_arg(tail + 1, &q.audit_actor, &tail) ||
            strcmp(tail, " CONFIRM")) {
            session_impl_emit(s, "ERR command\r\n");
            return 1;
        }
    } else if (*tail) {
        session_impl_emit(s, "ERR command\r\n");
        return 1;
    }
    session_impl_submit(s, &q);
    return 1;
}

static int application_command(Session *s, const char *line) {
    if (strncmp(line, "APPLICATION ", 12) && strncmp(line, "APPLICATIONSET ", 15)) {
        return 0;
    }
    BoardRequest q = {0};
    q.op = '}';
    const char *tail;
    int set = !strncmp(line, "APPLICATIONSET ", 15);
    if (!session_impl_number_arg(line + (set ? 15 : 12), &q.number, &tail)) {
        session_impl_emit(s, "ERR command\r\n");
        return 1;
    }
    q.action = 'A';
    if (set) {
        if (*tail != ' ') {
            session_impl_emit(s, "ERR command\r\n");
            return 1;
        }
        /* Application keys preserve case and allow one more byte than profile keys. */
        const char *value;
        if (!command_key_value(tail + 1, q.title, APPLICATION_KEY_BYTES + 1, &value) ||
            (value && !bounded_text_fits(value, PROFILE_TEXT_BYTES))) {
            session_impl_emit(s, "ERR command\r\n");
            return 1;
        }
        if (value) {
            strcpy(q.body, value);
        }
        int f = profile_field(q.title);
        if (f >= 0) {
            q.op = ')';
            q.action = 'A';
            q.cursor = q.number;
            q.number = (uint32_t)f;
        } else {
            q.action = 'a';
        }
    } else if (*tail) {
        session_impl_emit(s, "ERR command\r\n");
        return 1;
    }
    if (set) {
        session_impl_submit(s, &q);
    } else {
        session_rtbbs_submit_display(s, &q);
    }
    return 1;
}

static int member_profile_command(Session *s, const char *line) {
    if (strncmp(line, "MEMBERPROFILE ", 14)) {
        return 0;
    }
    BoardRequest q = {0};
    const char *tail;
    q.op = ')';
    q.action = 'A';
    if (!session_impl_number_arg(line + 14, &q.cursor, &tail) || *tail != ' ') {
        session_impl_emit(s, "ERR command\r\n");
        return 1;
    }
    char key[32];
    const char *value;
    if (!command_key_value(tail + 1, key, sizeof(key), &value) ||
        (value && !bounded_text_fits(value, BOARD_BODY))) {
        session_impl_emit(s, "ERR command\r\n");
        return 1;
    }
    command_upper_bytes(key, key, strlen(key));
    int f = profile_field(key);
    if (f < 0) {
        session_impl_emit(s, "ERR profile field\r\n");
        return 1;
    }
    q.number = (uint32_t)f;
    if (value) {
        strcpy(q.body, value);
    }
    session_impl_submit(s, &q);
    return 1;
}

typedef enum {
    PROFILE_UNMATCHED,
    PROFILE_BIO_EDIT,
    PROFILE_BUFFER_EDIT,
    PROFILE_BUFFER_CLEAR,
    PROFILE_GROUP_MOVE,
    PROFILE_SET,
    PROFILE_VISIBILITY,
    PROFILE_FIND
} ProfileCommand;

/* A missing separator leaves the verb to later handlers. A trailing space
 * selects the command and lets its parser diagnose the empty argument. */
static ProfileCommand profile_command(const char *line, const char **arg) {
    static const struct {
        const char *verb;
        ProfileCommand command;
        int requires_separator;
    } commands[] = {
        {"BIOEDIT", PROFILE_BIO_EDIT, 0},
        {"BUFFER", PROFILE_BUFFER_EDIT, 0},
        {"BUFFER CLEAR", PROFILE_BUFFER_CLEAR, 0},
        {"GROUPMOVE", PROFILE_GROUP_MOVE, 1},
        {"PROFILESET", PROFILE_SET, 1},
        {"PROFILEVIS", PROFILE_VISIBILITY, 1},
        {"PROFILEFIND", PROFILE_FIND, 1},
    };
    for (size_t i = 0; i < sizeof(commands) / sizeof(*commands); i++) {
        if (command_exact_argument(line, commands[i].verb, arg) &&
            commands[i].requires_separator == (*arg != NULL)) {
            return commands[i].command;
        }
    }
    return PROFILE_UNMATCHED;
}

static int parse_profile_fields(ProfileCommand command, const char *arg, BoardRequest *q) {
    char key[32];
    const char *value;
    if (!command_key_value(arg, key, sizeof(key), &value)) {
        return 0;
    }
    command_upper_bytes(key, key, strlen(key));
    int field = profile_field(key);
    if (!value) {
        value = "";
    }
    if (command == PROFILE_FIND) {
        if (!strcmp(key, "GROUP")) {
            uint32_t group;
            const char *tail;
            return session_impl_number_arg(value, &group, &tail) && !*tail &&
                   session_profile_group_request(q, group, 0);
        }
        if (field < 0 || !*value || !bounded_text_fits(value, BOARD_TITLE)) {
            return 0;
        }
        session_profile_page_request(q, field + 1, 0, 0, value);
    } else if (field < 0) {
        return 0;
    } else if (command == PROFILE_VISIBILITY) {
        q->action = 'V';
        q->number = (uint32_t)field;
        return profile_visibility_parse(value, PROFILE_UPPER, &q->cursor);
    } else {
        q->action = 'F';
        q->number = (uint32_t)field;
        strcpy(q->body, value);
    }
    return 1;
}

static int profile_edit_command(Session *s, const char *line) {
    const char *arg = NULL;
    ProfileCommand command = profile_command(line, &arg);
    if (command == PROFILE_UNMATCHED) {
        return 0;
    }
    BoardRequest q = {0};
    q.op = ')';
    if (command == PROFILE_BIO_EDIT || command == PROFILE_BUFFER_EDIT) {
        q.action = 'I';
        q.number = command == PROFILE_BIO_EDIT ? 1 : 2;
    } else if (command == PROFILE_BUFFER_CLEAR) {
        q.action = 'C';
    } else if (command == PROFILE_GROUP_MOVE) {
        const char *tail;
        q.action = 'G';
        if (!session_impl_number_arg(arg, &q.number, &tail) || *tail != ' ' ||
            !session_impl_number_arg(tail + 1, &q.cursor, &tail) || strcmp(tail, " CONFIRM")) {
            goto bad_profile;
        }
    } else if (!parse_profile_fields(command, arg, &q)) {
        goto bad_profile;
    }
    if (command == PROFILE_FIND) {
        rtbbs(s)->reading.profile_filter = q.scope;
        rtbbs(s)->reading.profile_group = q.number;
        if (rtbbs(s)->reading.profile_walk.active) {
            q.notes_unread = 1;
            profile_walk_begin(&rtbbs(s)->reading.profile_walk, q.scope, q.number, q.title);
        }
    }
    session_impl_submit(s, &q);
    return 1;
bad_profile:
    session_impl_emit(s, "ERR profile text\r\n");
    return 1;
}

static int profile_shortcut(Session *s, const char *line) {
    static const char *const fields[] = {"LOCATION", "OCCUPATION", "INTERESTS", "WEBSITE",
                                         "CONTACT"};
    for (unsigned i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        const char *arg;
        if (command_exact_argument(line, fields[i], &arg)) {
            const char *value = arg ? arg : "";
            if (!bounded_text_line(value, PROFILE_TEXT_BYTES)) {
                session_impl_emit(s, "ERR profile text\r\n");
                return 1;
            }
            BoardRequest q = {0};
            q.op = 'Z';
            q.action = EXTRA_LOCATION + (int)i;
            strcpy(q.body, value);
            session_impl_submit(s, &q);
            return 1;
        }
    }
    return 0;
}

/* Only an unmatched command may fall through. A syntax error takes precedence
 * over board availability, even for a session with no board. */
typedef enum { NOT_MATCHED, INVALID_ARGUMENTS, REQUEST_READY } ParseResult;

/* Only NEWS and FIND have a FROM form. Keep the default start separate
 * from the descending scan sentinel and from mail's zero start. */
static ParseResult parse_article_listing(const char *line, BoardRequest *q) {
    const char *arg;
    if (!strncmp(line, "NEWSFROM ", 9) || !strncmp(line, "FINDFROM ", 9)) {
        arg = session_impl_page_filter(line + 9, CONTENT_ID_MAX + 1u, &q->cursor);
        if (!arg) {
            return INVALID_ARGUMENTS;
        }
    } else if (!strncmp(line, "NEWS ", 5) || !strncmp(line, "FIND ", 5) ||
               !strncmp(line, "SCAN ", 5)) {
        arg = line + 5;
        q->cursor = 1;
    } else {
        return NOT_MATCHED;
    }
    if (line[0] == 'N') {
        q->action = EXTRA_NEWS;
        if (!strncmp(arg, "ALL ", 4)) {
            q->scope = 1;
            arg += 4;
        } else if (!strncmp(arg, "HERE ", 5)) {
            arg += 5;
        }
        uint64_t stamp;
        if (!date_filter(arg, &stamp)) {
            return INVALID_ARGUMENTS;
        }
        strcpy(q->title, arg);
    } else {
        q->action = line[0] == 'S' ? EXTRA_SCAN : EXTRA_FIND;
        if (q->action == EXTRA_SCAN && (!strncmp(arg, "DESC ", 5) || !strncmp(arg, "ASC ", 4))) {
            q->descending = *arg == 'D';
            arg += q->descending ? 5 : 4;
            if (q->descending) {
                q->cursor = UINT32_MAX;
            }
        }
        if (!session_impl_find_arguments(arg, q)) {
            return INVALID_ARGUMENTS;
        }
    }
    return REQUEST_READY;
}

static ParseResult parse_article_request(const char *line, BoardRequest *q) {
    const char *tail;
    if (!strncmp(line, "WITHDRAW ", 9)) {
        q->action = EXTRA_WITHDRAW;
        if (!session_impl_number_arg(line + 9, &q->number, &tail) ||
            (*tail && strcmp(tail, " CONFIRM"))) {
            return INVALID_ARGUMENTS;
        }
        q->cursor = *tail ? 1 : 0;
    } else if (!strncmp(line, "RETITLE ", 8)) {
        q->action = EXTRA_RETITLE;
        if (!session_impl_number_arg(line + 8, &q->number, &tail) || *tail != ' ' || !tail[1] ||
            !bounded_text_line(tail + 1, BOARD_TITLE)) {
            return INVALID_ARGUMENTS;
        }
        strcpy(q->title, tail + 1);
    } else if (!strncmp(line, "READGLOBAL ", 11)) {
        q->action = EXTRA_DIRECT;
        if (!session_impl_number_arg(line + 11, &q->number, &tail) || *tail) {
            return INVALID_ARGUMENTS;
        }
    } else if (!strcmp(line, "INFO") || !strncmp(line, "INFO ", 5)) {
        q->action = EXTRA_BOARD_INFO;
        if (line[4] && (!session_impl_number_arg(line + 5, &q->number, &tail) || *tail)) {
            return INVALID_ARGUMENTS;
        }
    } else {
        return parse_article_listing(line, q);
    }
    return REQUEST_READY;
}

static ParseResult parse_member_request(Session *s, const char *line, BoardRequest *q) {
    const char *arg = NULL, *tail = NULL;
    if (!strcmp(line, "PROFILE") || !strncmp(line, "PROFILE ", 8)) {
        q->action = EXTRA_PROFILE;
        if (line[7]) {
            if (!line[8] || strlen(line + 8) > 32 || strchr(line + 8, ' ')) {
                return INVALID_ARGUMENTS;
            }
            strcpy(q->username, line + 8);
        }
    } else if (!strncmp(line, "PROFILEID ", 10)) {
        q->action = EXTRA_PROFILE;
        if (!session_impl_number_arg(line + 10, &q->number, &tail) || *tail ||
            q->number > MEMBER_MAX) {
            return INVALID_ARGUMENTS;
        }
    } else if (s->core.user && (!strcmp(line, "HANDLE") || !strncmp(line, "HANDLE ", 7))) {
        q->action = EXTRA_HANDLE;
        if (line[6]) {
            if (!bounded_text_line(line + 7, BOARD_TITLE)) {
                return INVALID_ARGUMENTS;
            }
            strcpy(q->title, line + 7);
        }
    } else if (!strcmp(line, "BIO") || !strncmp(line, "BIO ", 4)) {
        q->action = EXTRA_BIO;
        if (line[3]) {
            if (!bounded_text_line(line + 4, PROFILE_TEXT_BYTES)) {
                return INVALID_ARGUMENTS;
            }
            strcpy(q->body, line + 4);
        }
    } else if (!strcmp(line, "PROFILES") || !strncmp(line, "PROFILES ", 9) ||
               !strncmp(line, "PROFILESFROM ", 13)) {
        uint32_t cursor = 1;
        if (!strncmp(line, "PROFILESFROM ", 13)) {
            arg = session_impl_page_filter(line + 13, MEMBER_MAX, &cursor);
            if (!arg) {
                return INVALID_ARGUMENTS;
            }
        } else {
            /* A fresh search clears the old group even when its filter is invalid. */
            rtbbs(s)->reading.profile_filter = 0;
            rtbbs(s)->reading.profile_group = 0;
            arg = line[8] ? line + 9 : "*";
        }
        if (!*arg || !bounded_text_line(arg, BOARD_TITLE)) {
            return INVALID_ARGUMENTS;
        }
        session_profile_page_request(q, rtbbs(s)->reading.profile_filter,
                                     rtbbs(s)->reading.profile_group, cursor, arg);
    } else {
        return NOT_MATCHED;
    }
    return REQUEST_READY;
}

static int extended_board_command(Session *s, const char *line) {
    BoardRequest q = {0};
    q.op = 'Z';

    ParseResult result = parse_article_request(line, &q);
    if (result == NOT_MATCHED) {
        result = parse_member_request(s, line, &q);
    }
    if (result == NOT_MATCHED) {
        return 0;
    }
    if (result == INVALID_ARGUMENTS) {
        session_impl_emit(s, "ERR extended syntax\r\n");
        return 1;
    }
    if (!s->core.board_enabled) {
        session_impl_emit(s, "ERR no board\r\n");
        return 1;
    }
    if (q.action == EXTRA_SCAN) {
        session_rtbbs_start_scan(s, &q);
    } else {
        session_impl_submit(s, &q);
    }
    return 1;
}

int session_impl_extended_command(Session *s, char *line) {
    static int (*const handlers[])(Session *, const char *) = {
        session_rtbbs_extended_transfer,
        extended_vault_command,
        check_command,
        board_group_command,
        application_command,
        member_profile_command,
        profile_edit_command,
        profile_shortcut,
        extended_board_command,
    };
    for (size_t i = 0; i < sizeof(handlers) / sizeof(handlers[0]); i++) {
        if (handlers[i](s, line)) {
            return 1;
        }
    }
    return 0;
}
