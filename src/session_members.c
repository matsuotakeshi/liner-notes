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
#include "session_display.h"
#include "command_word.h"
#include "decimal_input.h"
#include "member_fields.h"
#include "member_removal.h"
#include "menu.h"
#include "chat.h"
#include "date_filter.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <openssl/crypto.h>

static int render_applications(Session *s, const MemberPage *page) {
    char text[DISPLAY_OUTPUT_MAX];
    const DisplayMenuView menu = {.list = {.next = page->next}, .row_count = page->count};
    if (page->count > sizeof(page->rows) / sizeof(*page->rows) ||
        !session_display_render_menu(s, DISPLAY_RTBBS_APPLICATIONS_HEADING, &menu, 1, text,
                                     sizeof(text))) {
        return 0;
    }
    size_t used = strlen(text);
    for (unsigned i = 0; i < page->count; i++) {
        const DisplayListRow row = {.id = page->rows[i].id, .title = page->rows[i].name};
        if (!session_display_render_menu(s, DISPLAY_RTBBS_APPLICATIONS_ROW,
                                         &(DisplayMenuView){.row = &row}, 1, text + used,
                                         sizeof(text) - used)) {
            return 0;
        }
        used += strlen(text + used);
    }
    if (!session_display_render_menu(s, DISPLAY_RTBBS_APPLICATIONS_FOOTER, &menu, 1, text + used,
                                     sizeof(text) - used)) {
        return 0;
    }
    session_impl_queue_text(s, text);
    return 1;
}

static int render_application(Session *s, const MemberApplication *application) {
    char text[DISPLAY_OUTPUT_MAX];
    DisplayListRow row = {.id = application->profile.user, .title = application->profile.name};
    const DisplayMenuView menu = {.row = &row};
    if (!session_display_render_menu(s, DISPLAY_RTBBS_APPLICATION_DETAIL, &menu, 1, text,
                                     sizeof(text))) {
        return 0;
    }
    size_t used = strlen(text);
    static const char *const keys[] = {"FROMBBS", "SYSOPNOTE"};
    for (unsigned i = 0; i < PROFILE_FIELDS + sizeof(keys) / sizeof(*keys); i++) {
        if (i < PROFILE_FIELDS) {
            row.action_label = profile_key(i);
            row.description = member_profile_value(&application->profile, i);
        } else {
            const unsigned note = i - PROFILE_FIELDS;
            if (!application->notes.present[note]) {
                continue;
            }
            row.action_label = keys[note];
            row.description = application->notes.values[note];
        }
        if (!session_display_render_menu(s, DISPLAY_RTBBS_APPLICATION_FIELD, &menu, 1, text + used,
                                         sizeof(text) - used)) {
            return 0;
        }
        used += strlen(text + used);
    }
    if (!session_display_render_menu(s, DISPLAY_RTBBS_APPLICATION_END, &menu, 1, text + used,
                                     sizeof(text) - used)) {
        return 0;
    }
    session_impl_queue_text(s, text);
    return 1;
}

static int render_settings(Session *s, const OperationResult *r, const OperationPage *page) {
    if (page && page->kind == OPERATION_PAGE_MEMBER_DETAIL) {
        const MemberSummary *member = &page->data.member;
        const DisplayListRow row = {.id = member->id, .author = member->name, .member = member};
        session_display_menu_or_notice(s, DISPLAY_RT_MEMBER_ROW, &(DisplayMenuView){.row = &row});
        return 1;
    }
    if (page && page->kind == OPERATION_PAGE_BOARD_ROLES) {
        const CatalogRoles *roles = &page->data.board_roles;
        char text[DISPLAY_OUTPUT_MAX];
        if (!session_display_render_menu(s, DISPLAY_GUIDE_RT_SIGOPS_HEADER, NULL, 1, text,
                                         sizeof(text))) {
            goto unavailable;
        }
        size_t used = strlen(text);
        for (unsigned i = 0; i < roles->count; i++) {
            const DisplayListRow row = {.id = roles->rows[i].board, .parent = roles->rows[i].user};
            if (!session_display_render_menu(s, DISPLAY_GUIDE_RT_SIGOP_ROW,
                                             &(DisplayMenuView){.row = &row}, 1, text + used,
                                             sizeof(text) - used)) {
                goto unavailable;
            }
            used += strlen(text + used);
        }
        session_impl_queue_text(s, text);
        return 1;
    }
    if (page && page->kind == OPERATION_PAGE_APPLICATION) {
        if (!render_application(s, &page->data.application)) {
            goto unavailable;
        }
        return 1;
    }
    if (page && page->kind == OPERATION_PAGE_BOARD_OPTIONS) {
        const DisplayListRow row = {.id = page->data.board_options.board};
        session_display_menu_or_notice(
            s, DISPLAY_RTBBS_BOARD_OPTIONS,
            &(DisplayMenuView){.row = &row, .board_options = &page->data.board_options.settings});
        return 1;
    }
    if (page && page->kind == OPERATION_PAGE_BOARD_SETTINGS) {
        const CatalogConfig *info = &page->data.board_settings;
        const DisplayListRow row = {.id = info->id,
                                    .parent = info->parent,
                                    .title = info->title,
                                    .description = info->description,
                                    .before = info->read_acl,
                                    .after = info->write_acl};
        session_display_menu_or_notice(s, DISPLAY_RTBBS_BOARD_INFO,
                                       &(DisplayMenuView){.row = &row});
        return 1;
    }
    static const DisplayScreen screens[] = {
        [SETTING_DISPLAY_APPLICATION] = DISPLAY_RTBBS_APPLICATION_UPDATED,
        [SETTING_DISPLAY_MEMBER_PROFILE] = DISPLAY_RTBBS_ADMIN_PROFILE_SAVED,
        [SETTING_DISPLAY_BOARD] = DISPLAY_RTBBS_BOARD_UPDATED,
        [SETTING_DISPLAY_SIGOP] = DISPLAY_RTBBS_SIGOP_SET,
        [SETTING_DISPLAY_SIGOP_GROUP] = DISPLAY_RTBBS_SIGOP_GROUP,
        [SETTING_DISPLAY_BOARD_GROUP] = DISPLAY_RTBBS_BOARD_GROUP,
    };
    const unsigned kind = (unsigned)r->setting_display.kind;
    if (!kind || kind >= sizeof(screens) / sizeof(*screens)) {
        return 0;
    }
    const DisplayListRow row = {.id = r->setting_display.target,
                                .parent = r->setting_display.related};
    session_display_menu_or_notice(s, screens[kind], &(DisplayMenuView){.row = &row});
    return 1;
unavailable:
    session_display_unavailable(s);
    return 1;
}

int session_rtbbs_member_display(Session *s, const OperationResult *r, SessionResultView view) {
    if (!session_rtbbs_display_available(s) || view.status != SESSION_RESULT_OK) {
        return 0;
    }
    if (r->feedback.reported_role != MEMBER_ROLE_NONE) {
        static const DisplayScreen roles[] = {[MEMBER_ROLE_GUEST] = DISPLAY_RT_ROLE_GUEST,
                                              [MEMBER_ROLE_MEMBER] = DISPLAY_RT_ROLE_MEMBER,
                                              [MEMBER_ROLE_ADMIN] = DISPLAY_RT_ROLE_ADMIN};
        unsigned role = (unsigned)r->feedback.reported_role;
        if (role < sizeof(roles) / sizeof(*roles)) {
            session_display_menu_or_notice(s, roles[role], NULL);
        } else {
            session_display_unavailable(s);
        }
        return 1;
    }
    DisplayListRow row = {.id = r->account_user};
    DisplayMenuView menu = {.row = &row, .member_removal = r->member_removal};
    DisplayScreen screen;
    char groups[401] = "";
    switch (r->member_display) {
    case MEMBER_DISPLAY_RIGHTS: {
        const MemberRights *rights = &r->member_rights;
        size_t used = 0;
        for (unsigned i = 0; i < sizeof(rights->groups); i++) {
            if (rights->groups[i]) {
                used += (size_t)snprintf(groups + used, sizeof(groups) - used, "%s%u",
                                         used ? "," : "", i + 1);
            }
        }
        row.id = rights->user;
        row.group = *groups ? groups : "-";
        menu.rights = rights;
        screen = DISPLAY_RTBBS_MEMBER_RIGHTS;
        break;
    }
    case MEMBER_DISPLAY_APPLICATIONS:
        if (!view.page || view.page->kind != OPERATION_PAGE_MEMBERS ||
            !render_applications(s, &view.page->data.members)) {
            session_display_unavailable(s);
        }
        return 1;
    case MEMBER_DISPLAY_SUSPENDED:
        screen = DISPLAY_RTBBS_MEMBER_SUSPENDED;
        break;
    case MEMBER_DISPLAY_RESUMED:
        screen = DISPLAY_RTBBS_MEMBER_RESUMED;
        break;
    case MEMBER_DISPLAY_REMOVED:
        screen = DISPLAY_RTBBS_MEMBER_REMOVED;
        break;
    default:
        return render_settings(s, r, view.page);
    }
    session_display_menu_or_notice(s, screen, &menu);
    return 1;
}

static void retire_command(Session *s, const char *line) {
    if (!strcmp(line, "RETIRE CONFIRM")) {
        BoardRequest q = {0};
        q.op = BOARD_MEMBER_LIFECYCLE;
        q.action = MEMBER_RETIRE;
        session_impl_submit(s, &q);
        return;
    }
    if (!strcmp(line, "RETIRE") && s->core.user && session_rtbbs_display_available(s) &&
        session_display_emit(s, DISPLAY_MEMBER_RETIRE_CONFIRM)) {
        return;
    }
    session_impl_emit(s, "ERR command\r\n");
}

static void member_lifecycle_command(Session *s, const char *arg, int action,
                                     DisplayScreen screen) {
    BoardRequest q = {0};
    q.op = BOARD_MEMBER_LIFECYCLE;
    q.action = action;
    const char *tail = decimal_prefix(arg, 1, MEMBER_MAX, &q.number);
    if (tail) {
        if (!*tail && session_rtbbs_display_available(s) &&
            session_display_emit_menu(s, screen, &(DisplayMenuView){.admin_target = q.number})) {
            return;
        }
        if (!strcmp(tail, " CONFIRM")) {
            session_impl_submit(s, &q);
            return;
        }
    }
    session_impl_emit(s, "ERR command\r\n");
}

static int rights_arguments(BoardRequest *q, const char *arg) {
    if (!arg) {
        return q->action == 'P' || !q->action;
    }
    if (q->action == 'P') {
        return decimal_bounded_field(arg, 1, MEMBER_MAX, &q->cursor);
    }
    const char *tail = decimal_prefix(arg, 1, MEMBER_MAX, &q->number);
    if (!tail) {
        return 0;
    }
    if (!q->action || q->action == 'A') {
        return !*tail;
    }
    if (*tail != ' ') {
        return 0;
    }
    /* Zero is legal exclusively as the literal level "0". */
    if (q->action == 'L' && !strcmp(tail + 1, "0")) {
        return 1;
    }
    return session_impl_audit_number(tail + 1, &q->cursor) &&
           q->cursor <= (q->action == 'L' ? 5u : 100u);
}

static void rights_command(Session *s, int action, const char *arg) {
    BoardRequest q = {0};
    q.op = '%';
    q.action = action;
    if (!rights_arguments(&q, arg)) {
        if (!session_rtbbs_display_available(s) ||
            !session_display_emit(s, DISPLAY_RTBBS_RIGHTS_SYNTAX)) {
            session_impl_emit(s, "ERR rights syntax\r\n");
        }
        return;
    }
    session_rtbbs_submit_reply(s, &q, q.action == 'P' ? RTBBS_DISPLAY_REPLY : RTBBS_DEFAULT_REPLY);
}

int session_impl_member_rights_command(Session *s, char *line) {
    const char *arg;
    /* RETIRE owns malformed suffixes too. Other verbs distinguish a missing
     * separator from an empty argument, which is handled by their parser. */
    if (!strncmp(line, "RETIRE", sizeof("RETIRE") - 1)) {
        retire_command(s, line);
    } else if (command_exact_argument(line, "REJECT", &arg) && arg) {
        member_lifecycle_command(s, arg, MEMBER_REJECT, DISPLAY_ADMIN_MEMBER_REJECT);
    } else if (command_exact_argument(line, "DELETEAPPLICATION", &arg) && arg) {
        member_lifecycle_command(s, arg, MEMBER_DELETE_APPLICATION,
                                 DISPLAY_ADMIN_APPLICATION_DELETE);
    } else if (command_exact_argument(line, "DELETEUSER", &arg) && arg) {
        member_lifecycle_command(s, arg, MEMBER_DELETE, DISPLAY_ADMIN_MEMBER_DELETE);
    } else if (command_exact_argument(line, "RIGHTS", &arg)) {
        rights_command(s, 0, arg);
    } else if (command_exact_argument(line, "APPLICATIONS", &arg)) {
        rights_command(s, 'P', arg);
    } else if (command_exact_argument(line, "LEVEL", &arg) && arg) {
        rights_command(s, 'L', arg);
    } else if (command_exact_argument(line, "GROUP", &arg) && arg) {
        rights_command(s, 'G', arg);
    } else if (command_exact_argument(line, "UNGROUP", &arg) && arg) {
        rights_command(s, 'D', arg);
    } else if (command_exact_argument(line, "APPROVE", &arg) && arg) {
        rights_command(s, 'A', arg);
    } else {
        return 0;
    }
    return 1;
}

typedef enum {
    DIRECTORY_LIST,    /* Optional first member, default 1. */
    DIRECTORY_MEMBER,  /* A separator is required, even for an invalid empty number. */
    DIRECTORY_ADMIN,   /* Bare command only. */
    DIRECTORY_ARTICLE  /* Optional article, default to the current selection. */
} DirectoryTarget;

typedef struct {
    const char *verb;
    char op;
    DirectoryTarget target;
} DirectoryCommand;

static const DirectoryCommand *directory_command(const char *line, const char **number) {
    static const DirectoryCommand commands[] = {
        {"MEMBERS", 'l', DIRECTORY_LIST},
        {"MEMBER", 't', DIRECTORY_MEMBER},
        {"SUSPEND", 'x', DIRECTORY_MEMBER},
        {"RESUME", 'y', DIRECTORY_MEMBER},
        {"ADMIN", 'z', DIRECTORY_ADMIN},
        {"HIDE", 'h', DIRECTORY_ARTICLE},
        {"RESTORE", 'r', DIRECTORY_ARTICLE},
        {"INSPECT", 'i', DIRECTORY_ARTICLE},
    };
    for (size_t i = 0; i < sizeof(commands) / sizeof(*commands); i++) {
        const DirectoryCommand *cmd = &commands[i];
        if (!command_exact_argument(line, cmd->verb, number)) {
            continue;
        }
        if ((cmd->target == DIRECTORY_MEMBER && !*number) ||
            (cmd->target == DIRECTORY_ADMIN && *number)) {
            return NULL;
        }
        return cmd;
    }
    return NULL;
}

int session_impl_member_directory_command(Session *s, char *line) {
    const char *number;
    const DirectoryCommand *cmd = directory_command(line, &number);
    if (!cmd) {
        return 0;
    }
    if (!s->core.board_enabled) {
        session_impl_emit(s, "ERR no board\r\n");
        return 1;
    }
    const int member = cmd->target == DIRECTORY_LIST || cmd->target == DIRECTORY_MEMBER;
    BoardRequest q = {.op = cmd->op};
    const uint32_t maximum = member ? MEMBER_MAX : CONTENT_ID_MAX + 1u;
    if (!number) {
        q.number = cmd->target == DIRECTORY_LIST ? 1 : s->core.current;
    } else if (!decimal_bounded_field(number, 1, maximum, &q.number)) {
        session_impl_emit(s, member ? "ERR member number\r\n" : "ERR article number\r\n");
        return 1;
    }
    if (member) {
        session_rtbbs_submit_reply(
            s, &q, q.op == 'l' || q.op == 't' ? RTBBS_DISPLAY_REPLY : RTBBS_DEFAULT_REPLY);
    } else {
        session_impl_submit(s, &q);
    }
    return 1;
}
