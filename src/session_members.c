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
#include "member_fields.h"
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
                                     sizeof(text)))
        return 0;
    size_t used = strlen(text);
    for (unsigned i = 0; i < page->count; i++) {
        const DisplayListRow row = {.id = page->rows[i].id, .title = page->rows[i].name};
        if (!session_display_render_menu(s, DISPLAY_RTBBS_APPLICATIONS_ROW,
                                         &(DisplayMenuView){.row = &row}, 1, text + used,
                                         sizeof(text) - used))
            return 0;
        used += strlen(text + used);
    }
    if (!session_display_render_menu(s, DISPLAY_RTBBS_APPLICATIONS_FOOTER, &menu, 1, text + used,
                                     sizeof(text) - used))
        return 0;
    session_impl_queue_text(s, text);
    return 1;
}

static int render_application(Session *s, const MemberApplication *application) {
    char text[DISPLAY_OUTPUT_MAX];
    DisplayListRow row = {.id = application->profile.user, .title = application->profile.name};
    const DisplayMenuView menu = {.row = &row};
    if (!session_display_render_menu(s, DISPLAY_RTBBS_APPLICATION_DETAIL, &menu, 1, text,
                                     sizeof(text)))
        return 0;
    size_t used = strlen(text);
    static const char *const keys[] = {"FROMBBS", "SYSOPNOTE"};
    for (unsigned i = 0; i < PROFILE_FIELDS + sizeof(keys) / sizeof(*keys); i++) {
        if (i < PROFILE_FIELDS) {
            row.action_label = profile_key(i);
            row.description = member_profile_value(&application->profile, i);
        } else {
            const unsigned note = i - PROFILE_FIELDS;
            if (!application->notes.present[note])
                continue;
            row.action_label = keys[note];
            row.description = application->notes.values[note];
        }
        if (!session_display_render_menu(s, DISPLAY_RTBBS_APPLICATION_FIELD, &menu, 1, text + used,
                                         sizeof(text) - used))
            return 0;
        used += strlen(text + used);
    }
    if (!session_display_render_menu(s, DISPLAY_RTBBS_APPLICATION_END, &menu, 1, text + used,
                                     sizeof(text) - used))
        return 0;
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
                                         sizeof(text)))
            goto unavailable;
        size_t used = strlen(text);
        for (unsigned i = 0; i < roles->count; i++) {
            const DisplayListRow row = {.id = roles->rows[i].board, .parent = roles->rows[i].user};
            if (!session_display_render_menu(s, DISPLAY_GUIDE_RT_SIGOP_ROW,
                                             &(DisplayMenuView){.row = &row}, 1, text + used,
                                             sizeof(text) - used))
                goto unavailable;
            used += strlen(text + used);
        }
        session_impl_queue_text(s, text);
        return 1;
    }
    if (page && page->kind == OPERATION_PAGE_APPLICATION) {
        if (!render_application(s, &page->data.application))
            goto unavailable;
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
    if (!kind || kind >= sizeof(screens) / sizeof(*screens))
        return 0;
    const DisplayListRow row = {.id = r->setting_display.target,
                                .parent = r->setting_display.related};
    session_display_menu_or_notice(s, screens[kind], &(DisplayMenuView){.row = &row});
    return 1;
unavailable:
    session_display_unavailable(s);
    return 1;
}

int session_rtbbs_member_display(Session *s, const OperationResult *r, SessionResultView view) {
    if (!session_rtbbs_display_available(s) || view.status != SESSION_RESULT_OK)
        return 0;
    if (r->feedback.reported_role != MEMBER_ROLE_NONE) {
        static const DisplayScreen roles[] = {[MEMBER_ROLE_GUEST] = DISPLAY_RT_ROLE_GUEST,
                                              [MEMBER_ROLE_MEMBER] = DISPLAY_RT_ROLE_MEMBER,
                                              [MEMBER_ROLE_ADMIN] = DISPLAY_RT_ROLE_ADMIN};
        unsigned role = (unsigned)r->feedback.reported_role;
        if (role < sizeof(roles) / sizeof(*roles))
            session_display_menu_or_notice(s, roles[role], NULL);
        else
            session_display_unavailable(s);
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
        for (unsigned i = 0; i < sizeof(rights->groups); i++)
            if (rights->groups[i])
                used += (size_t)snprintf(groups + used, sizeof(groups) - used, "%s%u",
                                         used ? "," : "", i + 1);
        row.id = rights->user;
        row.group = *groups ? groups : "-";
        menu.rights = rights;
        screen = DISPLAY_RTBBS_MEMBER_RIGHTS;
        break;
    }
    case MEMBER_DISPLAY_APPLICATIONS:
        if (!view.page || view.page->kind != OPERATION_PAGE_MEMBERS ||
            !render_applications(s, &view.page->data.members))
            session_display_unavailable(s);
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

int session_impl_member_rights_command(Session *s, char *line) {
    if (!strncmp(line, "REJECT ", 7) || !strncmp(line, "DELETEAPPLICATION ", 18) ||
        !strncmp(line, "DELETEUSER ", 11) || !strncmp(line, "RETIRE", 6)) {
        BoardRequest q = {0};
        q.op = BOARD_MEMBER_LIFECYCLE;
        if (!strcmp(line, "RETIRE CONFIRM"))
            q.action = 3;
        else if (!strncmp(line, "RETIRE", 6)) {
            if (!strcmp(line, "RETIRE") && s->core.user && session_rtbbs_display_available(s) &&
                session_display_emit(s, DISPLAY_MEMBER_RETIRE_CONFIRM))
                return 1;
            session_impl_emit(s, "ERR command\r\n");
            return 1;
        } else {
            const char *tail, *arg = strchr(line, ' ');
            q.action = !strncmp(line, "REJECT ", 7)               ? 1
                       : !strncmp(line, "DELETEAPPLICATION ", 18) ? 2
                                                                  : 4;
            if (!session_impl_number_arg(arg + 1, &q.number, &tail) || q.number > MEMBER_MAX) {
                session_impl_emit(s, "ERR command\r\n");
                return 1;
            }
            if (!*tail && session_rtbbs_display_available(s)) {
                DisplayScreen screen = q.action == 1   ? DISPLAY_ADMIN_MEMBER_REJECT
                                       : q.action == 2 ? DISPLAY_ADMIN_APPLICATION_DELETE
                                                       : DISPLAY_ADMIN_MEMBER_DELETE;
                if (session_display_emit_menu(s, screen,
                                              &(DisplayMenuView){.admin_target = q.number}))
                    return 1;
            }
            if (strcmp(tail, " CONFIRM")) {
                session_impl_emit(s, "ERR command\r\n");
                return 1;
            }
        }
        session_impl_submit(s, &q);
        return 1;
    }
    if (!strcmp(line, "RIGHTS") || !strncmp(line, "RIGHTS ", 7) || !strncmp(line, "LEVEL ", 6) ||
        !strncmp(line, "GROUP ", 6) || !strncmp(line, "UNGROUP ", 8) ||
        !strncmp(line, "APPROVE ", 8) || !strcmp(line, "APPLICATIONS") ||
        !strncmp(line, "APPLICATIONS ", 13)) {
        BoardRequest q = {0};
        q.op = '%';
        const char *tail = "";
        if (!strncmp(line, "APPLICATIONS", 12)) {
            q.action = 'P';
            if (line[12] && (!session_impl_number_arg(line + 13, &q.cursor, &tail) || *tail ||
                             q.cursor > MEMBER_MAX))
                goto rights_error;
        } else {
            const char *arg = strchr(line, ' ');
            if (arg &&
                (!session_impl_number_arg(arg + 1, &q.number, &tail) || q.number > MEMBER_MAX))
                goto rights_error;
            if (!strncmp(line, "LEVEL ", 6))
                q.action = 'L';
            else if (!strncmp(line, "GROUP ", 6))
                q.action = 'G';
            else if (!strncmp(line, "UNGROUP ", 8))
                q.action = 'D';
            else if (!strncmp(line, "APPROVE ", 8))
                q.action = 'A';
            if (q.action && q.action != 'A') {
                if (*tail != ' ' ||
                    (!session_impl_audit_number(tail + 1, &q.cursor) &&
                     !(q.action == 'L' && !strcmp(tail + 1, "0"))) ||
                    q.cursor > (q.action == 'L' ? 5u : 100u) || (q.action != 'L' && !q.cursor))
                    goto rights_error;
            } else if (*tail)
                goto rights_error;
        }
        if (q.action == 'P')
            session_rtbbs_submit_display(s, &q);
        else
            session_impl_submit(s, &q);
        return 1;
    rights_error:
        if (!session_rtbbs_display_available(s) ||
            !session_display_emit(s, DISPLAY_RTBBS_RIGHTS_SYNTAX))
            session_impl_emit(s, "ERR rights syntax\r\n");
        return 1;
    }

    return 0;
}

int session_impl_member_directory_command(Session *s, char *line) {
    if (!strcmp(line, "MEMBERS") || !strncmp(line, "MEMBERS ", 8) || !strncmp(line, "MEMBER ", 7) ||
        !strncmp(line, "SUSPEND ", 8) || !strncmp(line, "RESUME ", 7)) {
        if (!s->core.board_enabled) {
            session_impl_emit(s, "ERR no board\r\n");
            return 1;
        }
        BoardRequest q = {0};
        q.op = !strncmp(line, "MEMBERS", 7)   ? 'l'
               : !strncmp(line, "MEMBER ", 7) ? 't'
               : line[0] == 'S'               ? 'x'
                                              : 'y';
        q.number = q.op == 'l' ? 1 : 0;
        const char *arg = strchr(line, ' ');
        if (arg) {
            const char *tail;
            if (!session_impl_number_arg(arg + 1, &q.number, &tail) || *tail ||
                q.number > MEMBER_MAX) {
                session_impl_emit(s, "ERR member number\r\n");
                return 1;
            }
        }
        if (q.op == 'l' || q.op == 't')
            session_rtbbs_submit_display(s, &q);
        else
            session_impl_submit(s, &q);
        return 1;
    }
    if (!strcmp(line, "ADMIN") || !strcmp(line, "HIDE") || !strncmp(line, "HIDE ", 5) ||
        !strcmp(line, "RESTORE") || !strncmp(line, "RESTORE ", 8) || !strcmp(line, "INSPECT") ||
        !strncmp(line, "INSPECT ", 8)) {
        if (!s->core.board_enabled) {
            session_impl_emit(s, "ERR no board\r\n");
            return 1;
        }
        BoardRequest q = {0};
        q.op = !strcmp(line, "ADMIN") ? 'z' : line[0] == 'H' ? 'h' : line[0] == 'R' ? 'r' : 'i';
        q.number = s->core.current;
        const char *arg = strchr(line, ' ');
        if (arg) {
            const char *tail;
            if (!session_impl_number_arg(arg + 1, &q.number, &tail) || *tail) {
                session_impl_emit(s, "ERR article number\r\n");
                return 1;
            }
        }
        session_impl_submit(s, &q);
        return 1;
    }

    return 0;
}
