#define _POSIX_C_SOURCE 200809L
#include "app_limits.h"
#include "article_core.h"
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
#include "traversal_protocol.h"
#include "session_vault_input.h"
#include "session_vault_request.h"
#include "command_word.h"
#include "vault_commands.h"
#include "vault_types.h"
#include <stdio.h>
#include <string.h>

enum { PROFILE_TEXT_BYTES = 320, APPLICATION_KEY_BYTES = 32 };
_Static_assert(APPLICATION_KEY_BYTES <= BOARD_TITLE, "application key must fit in title");

typedef enum { RT_VAULT_PASSWORD_HANDLED, RT_VAULT_PASSWORD_CLEAR } VaultPasswordStep;

/* Only a confirmed removal continues to submission. A prompt or error
 * consumes the command here without allocating a worker request. */
static VaultPasswordStep vault_password_command(Session *s, RtbbsVaultInput input) {
    int set = input.action == VAULT_CMD_PASSWORD;
    const char *p = input.argument;
    size_t n = strcspn(p, " ");
    if (!s->core.user || !n || n > VAULT_CATEGORY_BYTES ||
        (p[n] && strcmp(p + n, " NONE CONFIRM"))) {
        session_impl_emit(s, "ERR command\r\n");
        return RT_VAULT_PASSWORD_HANDLED;
    }
    memcpy(rtbbs(s)->auth.filepass_path, p, n);
    rtbbs(s)->auth.filepass_path[n] = 0;
    if (p[n]) {
        if (!set) {
            session_impl_emit(s, "ERR command\r\n");
            return RT_VAULT_PASSWORD_HANDLED;
        }
        return RT_VAULT_PASSWORD_CLEAR;
    }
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
    return RT_VAULT_PASSWORD_HANDLED;
}

static const char *vault_syntax_error(RtbbsVaultInput input) {
    if (input.arguments == VAULT_OPTION_FIELDS) {
        return "ERR command\r\n";
    }
    return input.action == VAULT_CMD_COPY ? "ERR file copy\r\n" : "ERR vault syntax\r\n";
}

/* Construct exactly one request, after local prompts and errors have returned. */
static int submit_extended_vault(Session *s, RtbbsVaultInput input) {
    BoardRequest q = {0};
    if (input.arguments == VAULT_PASSWORD_FIELDS) {
        session_vault_password_request(&q, input.action, rtbbs(s)->auth.filepass_path, "");
    } else if (!session_vault_prepare_request(&q, &input)) {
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

/* Only the extended FILE verbs share this route. Service and ordinary vault
 * commands have different dispatch positions and board availability rules. */
static int extended_vault_command(Session *s, const char *line) {
    RtbbsVaultInput input;
    if (!session_vault_input(RT_VAULT_EXTENDED, line, &input)) {
        return 0;
    }
    if (input.arguments == VAULT_PASSWORD_FIELDS &&
        vault_password_command(s, input) != RT_VAULT_PASSWORD_CLEAR) {
        return 1;
    }
    if (input.arguments == VAULT_OPTIONAL_PATH && !input.argument) {
        input.argument = input.action == VAULT_CMD_CHILDREN
                             ? vault_navigation_path(&rtbbs(s)->files.vault)
                             : "-";
    }
    return submit_extended_vault(s, input);
}

/* NEXT prepares its own page request. Keep the start/commit request
 * off that call path and out of local mode and cancellation handling. */
static int check_request(Session *s, const char *kind) {
    CheckTraversal *check = &rtbbs(s)->reading.check;
    BoardRequest q = {0};
    if (!strcmp(kind, "DONE")) {
        if (!session_check_commit_request(&q, check)) {
            session_impl_emit(s, "ERR finish CHECK NEXT first\r\n");
            return 1;
        }
        session_impl_submit(s, &q);
        rtbbs(s)->reading.check.committing = s->core.pending;
        return 1;
    }
    if (!session_check_start_request(&q, check, kind, s->core.board)) {
        session_impl_emit(
            s, "ERR CHECK ARTICLES [HERE|SUBTREE|ALL]|MAIL|FILES [path]|NEXT|DONE|CANCEL\r\n");
    } else {
        session_impl_submit(s, &q);
    }
    return 1;
}

static int check_command(Session *s, const char *line) {
    const char *kind;
    if (command_exact_argument(line, "CHECKMODE", &kind)) {
        if (!kind || !check_traversal_mode(&rtbbs(s)->reading.check, kind)) {
            return 0;
        }
        session_impl_emit(s, rtbbs(s)->reading.check.automatic ? "CHECKMODE AUTO\r\n"
                                                               : "CHECKMODE MANUAL\r\n");
        return 1;
    }
    if (!command_exact_argument(line, "CHECK", &kind) || !kind) {
        return 0;
    }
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
    return check_request(s, kind);
}

/* The board-specific and global operations share the exact confirmation
 * suffix, but store their group numbers in different request fields. */
static int confirmed_group_change(const char *arg, uint32_t *from, uint32_t *to) {
    const char *tail;
    return session_impl_number_arg(arg, from, &tail) && *tail == ' ' &&
           session_impl_number_arg(tail + 1, to, &tail) && !strcmp(tail, " CONFIRM");
}

static int board_group_command(Session *s, const char *line) {
    const char *arg;
    int sigop = command_exact_argument(line, "SIGOPGROUP", &arg);
    if ((!sigop && !command_exact_argument(line, "BOARDGROUP", &arg)) || !arg) {
        return 0;
    }
    BoardRequest q = {0};
    q.op = '}';
    q.action = sigop ? 'G' : 'g';
    const char *tail;
    if (!session_impl_number_arg(arg, &q.number, &tail) || *tail != ' ') {
        goto invalid;
    }
    if (sigop) {
        if (!session_impl_number_arg(tail + 1, &q.cursor, &tail) || *tail) {
            goto invalid;
        }
    } else if (!confirmed_group_change(tail + 1, &q.cursor, &q.audit_actor)) {
        goto invalid;
    }
    session_impl_submit(s, &q);
    return 1;
invalid:
    session_impl_emit(s, "ERR command\r\n");
    return 1;
}

/* Application keys preserve case and may name an application-only note.
 * MEMBERPROFILE folds its key and sends only the resolved field number. */
static const char *parse_member_update(BoardRequest *q, uint32_t member, const char *fields,
                                       int application) {
    char profile_key_text[32];
    char *key = application ? q->title : profile_key_text;
    size_t capacity = application ? APPLICATION_KEY_BYTES + 1 : sizeof(profile_key_text);
    const char *value;
    if (!command_key_value(fields, key, capacity, &value) ||
        (value && !bounded_text_fits(value, application ? PROFILE_TEXT_BYTES : BOARD_BODY))) {
        return "ERR command\r\n";
    }
    if (!application) {
        command_upper_bytes(key, key, strlen(key));
    }
    int field = profile_field(key);
    if (field >= 0) {
        session_profile_admin_request(q, member, (uint32_t)field);
    } else if (application) {
        q->op = '}';
        q->action = 'a';
        q->number = member;
    } else {
        return "ERR profile field\r\n";
    }
    if (value) {
        strcpy(q->body, value);
    }
    return NULL;
}

static int member_profile_command(Session *s, const char *line) {
    const char *arg;
    int display = command_exact_argument(line, "APPLICATION", &arg);
    int application = !display && command_exact_argument(line, "APPLICATIONSET", &arg);
    if (!display && !application && !command_exact_argument(line, "MEMBERPROFILE", &arg)) {
        return 0;
    }
    if (!arg) {
        return 0;
    }
    uint32_t member;
    const char *tail;
    if (!session_impl_number_arg(arg, &member, &tail) || (display ? *tail != 0 : *tail != ' ')) {
        session_impl_emit(s, "ERR command\r\n");
        return 1;
    }
    BoardRequest q = {0};
    if (display) {
        q.op = '}';
        q.action = 'A';
        q.number = member;
        session_rtbbs_submit_display(s, &q);
        return 1;
    }

    const char *error = parse_member_update(&q, member, tail + 1, application);
    if (error) {
        session_impl_emit(s, error);
    } else {
        session_impl_submit(s, &q);
    }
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
        q.action = 'G';
        if (!confirmed_group_change(arg, &q.number, &q.cursor)) {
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
static ParseResult parse_article_listing(const char *arg, int continuation, BoardRequest *q) {
    if (continuation) {
        arg = session_impl_page_filter(arg, CONTENT_ID_MAX + 1u, &q->cursor);
        if (!arg) {
            return INVALID_ARGUMENTS;
        }
    } else {
        q->cursor = 1;
    }
    if (q->action == EXTRA_NEWS) {
        const char *date;
        if (command_exact_argument(arg, "ALL", &date) && date) {
            q->scope = ARTICLE_ALL;
            arg = date;
        } else if (command_exact_argument(arg, "HERE", &date) && date) {
            arg = date;
        }
        uint64_t stamp;
        if (!date_filter(arg, &stamp)) {
            return INVALID_ARGUMENTS;
        }
        strcpy(q->title, arg);
        return REQUEST_READY;
    }

    const char *filter;
    int descending;
    if (q->action == EXTRA_SCAN && session_impl_scan_direction(arg, &descending, &filter) &&
        filter) {
        arg = filter;
        q->descending = descending;
        if (descending) {
            q->cursor = UINT32_MAX;
        }
    }
    return session_impl_find_arguments(arg, q) ? REQUEST_READY : INVALID_ARGUMENTS;
}

/* Only bare INFO may omit its number. Once a separator is present,
 * an empty argument is a syntax error, even for INFO. */
static ParseResult parse_numbered_target(const char *arg, BoardRequest *q) {
    const char *tail;
    if (!arg) {
        return q->action == EXTRA_BOARD_INFO ? REQUEST_READY : INVALID_ARGUMENTS;
    }
    if (!session_impl_number_arg(arg, &q->number, &tail)) {
        return INVALID_ARGUMENTS;
    }
    switch (q->action) {
    case EXTRA_WITHDRAW:
        if (*tail && strcmp(tail, " CONFIRM")) {
            return INVALID_ARGUMENTS;
        }
        q->cursor = *tail ? 1 : 0;
        return REQUEST_READY;
    case EXTRA_RETITLE:
        if (*tail != ' ' || !tail[1] || !bounded_text_line(tail + 1, BOARD_TITLE)) {
            return INVALID_ARGUMENTS;
        }
        strcpy(q->title, tail + 1);
        return REQUEST_READY;
    case EXTRA_DIRECT:
    case EXTRA_BOARD_INFO:
        return *tail ? INVALID_ARGUMENTS : REQUEST_READY;
    default:
        return INVALID_ARGUMENTS;
    }
}

static ParseResult parse_article_request(const char *line, BoardRequest *q) {
    static const struct {
        const char *verb;
        int action;
        int continuation;
    } listings[] = {
        {"NEWS", EXTRA_NEWS, 0},     {"NEWSFROM", EXTRA_NEWS, 1}, {"FIND", EXTRA_FIND, 0},
        {"FINDFROM", EXTRA_FIND, 1}, {"SCAN", EXTRA_SCAN, 0},
    };
    const char *arg;
    if (command_exact_argument(line, "WITHDRAW", &arg) && arg) {
        q->action = EXTRA_WITHDRAW;
    } else if (command_exact_argument(line, "RETITLE", &arg) && arg) {
        q->action = EXTRA_RETITLE;
    } else if (command_exact_argument(line, "READGLOBAL", &arg) && arg) {
        q->action = EXTRA_DIRECT;
    } else if (command_exact_argument(line, "INFO", &arg)) {
        q->action = EXTRA_BOARD_INFO;
    } else {
        for (size_t i = 0; i < sizeof(listings) / sizeof(*listings); i++) {
            if (command_exact_argument(line, listings[i].verb, &arg) && arg) {
                q->action = listings[i].action;
                return parse_article_listing(arg, listings[i].continuation, q);
            }
        }
        return NOT_MATCHED;
    }
    return parse_numbered_target(arg, q);
}

static ParseResult parse_profile_listing(Session *s, const char *line, BoardRequest *q) {
    const char *arg;
    uint32_t cursor = 1;
    if (command_exact_argument(line, "PROFILES", &arg)) {
        /* A fresh search clears the old group even when its filter is invalid. */
        rtbbs(s)->reading.profile_filter = 0;
        rtbbs(s)->reading.profile_group = 0;
        if (!arg) {
            arg = "*";
        }
    } else if (command_exact_argument(line, "PROFILESFROM", &arg) && arg) {
        arg = session_impl_page_filter(arg, MEMBER_MAX, &cursor);
    } else {
        return NOT_MATCHED;
    }
    if (!arg || !*arg || !bounded_text_line(arg, BOARD_TITLE)) {
        return INVALID_ARGUMENTS;
    }
    session_profile_page_request(q, rtbbs(s)->reading.profile_filter,
                                 rtbbs(s)->reading.profile_group, cursor, arg);
    return REQUEST_READY;
}

static ParseResult parse_member_request(Session *s, const char *line, BoardRequest *q) {
    const char *arg;
    if (command_exact_argument(line, "PROFILE", &arg)) {
        q->action = EXTRA_PROFILE;
        if (arg && (!*arg || strchr(arg, ' ') ||
                    !bounded_text_copy(q->username, sizeof(q->username), arg))) {
            return INVALID_ARGUMENTS;
        }
    } else if (command_exact_argument(line, "PROFILEID", &arg) && arg) {
        const char *tail;
        q->action = EXTRA_PROFILE;
        if (!session_impl_number_arg(arg, &q->number, &tail) || *tail || q->number > MEMBER_MAX) {
            return INVALID_ARGUMENTS;
        }
    } else if (s->core.user && command_exact_argument(line, "HANDLE", &arg)) {
        q->action = EXTRA_HANDLE;
        if (arg && !bounded_text_line(arg, BOARD_TITLE)) {
            return INVALID_ARGUMENTS;
        }
        strcpy(q->title, arg ? arg : "");
    } else if (command_exact_argument(line, "BIO", &arg)) {
        q->action = EXTRA_BIO;
        if (arg && !bounded_text_line(arg, PROFILE_TEXT_BYTES)) {
            return INVALID_ARGUMENTS;
        }
        strcpy(q->body, arg ? arg : "");
    } else {
        return parse_profile_listing(s, line, q);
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
