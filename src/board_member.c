#define _POSIX_C_SOURCE 200809L
#include "board_member.h"
#include "board_request.h"
#include "article_repository.h"
#include "catalog.h"
#include "member_core.h"
#include "member_fields.h"
#include "members.h"
#include "moderation.h"
#include "vault_worker.h"
#include <stdio.h>
#include <string.h>

/* Legacy single-line fields allow an empty value to clear the field. */
static int profile_line_valid(const char *text, size_t max) {
    if (strlen(text) > max) {
        return 0;
    }
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        if (*p < 32 || *p == 127) {
            return 0;
        }
    }
    return 1;
}

static void show_profile(const BoardRequest *q, BoardResult *r) {
    ArticleMetadata article;
    uint32_t target = q->number;
    const char *login = *q->username ? q->username : NULL;
    if (q->action == EXTRA_AUTHOR_PROFILE) {
        /* Keep a job-local copy of the author while the profile store is queried. */
        if (!q->number || q->number > article_repository_count() ||
            article_repository_unavailable(q->number) ||
            !article_repository_find(q->number, &article) ||
            !catalog_read(article.board, q->user)) {
            board_fail(r, "ERR no article\r\n");
            return;
        }
        target = 0;
        login = article.author;
    }
    MemberActor actor = {q->user, q->user_epoch};
    MemberProfile profile;
    MemberOutcome result = member_core_profile_get(&actor, target, login, &profile);
    if (result != MEMBER_CORE_OK) {
        board_member_result(result, r);
        return;
    }
    OPERATION_PAGE(r, PROFILE, profile, profile);
    size_t used =
        (size_t)snprintf(r->text, sizeof(r->text), "PROFILE %u %s\r\n", profile.user, profile.name);
    for (unsigned field = 0; field < PROFILE_FIELDS; field++) {
        const char *value = member_profile_value(&profile, field);
        if (field >= 7 && !*value) {
            continue;
        }
        if (field == 1 && strchr(value, '\n')) {
            used += (size_t)snprintf(r->text + used, sizeof(r->text) - used, "BIO \r\n");
        } else {
            used += (size_t)snprintf(r->text + used, sizeof(r->text) - used, "%s %s\r\n",
                                     profile_key(field), value);
        }
    }
    if (strchr(profile.bio, '\n')) {
        used += (size_t)snprintf(r->text + used, sizeof(r->text) - used, "PROFILEBODY %zu\r\n%s",
                                 strlen(profile.bio), profile.bio);
    }
    snprintf(r->text + used, sizeof(r->text) - used, "END PROFILE\r\n");
}

static void save_profile_field(const BoardRequest *q, BoardResult *r, unsigned field) {
    const char *text = q->action == EXTRA_HANDLE ? q->title : q->body;
    if (!profile_line_valid(text, q->action == EXTRA_HANDLE ? 80 : 320)) {
        board_fail(r, "ERR profile text\r\n");
        return;
    }
    MemberActor actor = {q->user, q->user_epoch};
    MemberOutcome result = member_core_profile_set(&actor, field, text);
    if (result != MEMBER_CORE_OK) {
        board_member_result(
            result == MEMBER_CORE_PROFILE_TEXT ? MEMBER_CORE_EXTRAS_STORAGE : result, r);
        return;
    }
    strcpy(r->text, "PROFILE SAVED\r\n");
}

static void find_profiles(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    MemberProfilePage page;
    MemberProfileQuery query = {q->scope == 100 ? MEMBER_PROFILE_GROUP
                                : q->scope      ? MEMBER_PROFILE_FIELD
                                                : MEMBER_PROFILE_ALL,
                                q->scope ? q->scope - 1 : 0,
                                q->number,
                                q->cursor,
                                q->notes_unread ? 1u : 8u,
                                q->title};
    MemberOutcome result = member_core_profile_search(&actor, &query, &page);
    if (result != MEMBER_CORE_OK) {
        board_member_result(result, r);
        return;
    }
    OPERATION_PAGE(r, PROFILES, profiles, page);
    size_t pos = (size_t)snprintf(r->text, sizeof(r->text), "PROFILES %s\r\n", q->title);
    if (q->notes_unread && page.count) {
        MemberProfile profile;
        result = member_core_profile_get(&actor, page.rows[0].user, NULL, &profile);
        if (result != MEMBER_CORE_OK) {
            board_member_result(result, r);
            return;
        }
        OPERATION_PAGE(r, PROFILE, profile, profile);
        pos = (size_t)snprintf(r->text, sizeof(r->text), "PROFILE %u %s\r\n", profile.user,
                               profile.name);
        for (unsigned field = 0; field < PROFILE_FIELDS; field++) {
            const char *value = member_profile_value(&profile, field);
            if (*value) {
                pos += (size_t)snprintf(r->text + pos, sizeof(r->text) - pos, "%s %s\r\n",
                                        profile_key(field), value);
            }
        }
    } else {
        for (unsigned i = 0; i < page.count; i++) {
            const MemberProfileRow *row = &page.rows[i];
            pos += (size_t)snprintf(r->text + pos, sizeof(r->text) - pos, "%u %s %s\r\n", row->user,
                                    row->name, row->handle);
        }
    }
    board_end_listing(r, pos, page.next);
}

void board_member_extra(const BoardRequest *q, BoardResult *r) {
    /* Profile requests and unknown actions require login at this point. */
    if (!q->user) {
        board_fail(r, "ERR login required\r\n");
        return;
    }
    switch (q->action) {
    case EXTRA_PROFILE:
    case EXTRA_AUTHOR_PROFILE:
        show_profile(q, r);
        return;
    case EXTRA_HANDLE:
    case EXTRA_BIO:
        save_profile_field(q, r, q->action - EXTRA_HANDLE);
        return;
    case EXTRA_LOCATION:
    case EXTRA_OCCUPATION:
    case EXTRA_INTERESTS:
    case EXTRA_WEBSITE:
    case EXTRA_CONTACT:
        save_profile_field(q, r, 2 + q->action - EXTRA_LOCATION);
        return;
    case EXTRA_PROFILES:
        find_profiles(q, r);
        return;
    default:
        board_fail(r, "ERR command\r\n");
    }
}

static void move_member_group(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    MemberGroupMove change;
    MemberOutcome outcome = member_core_group_move(&actor, q->number, q->cursor, &change);
    if (outcome != MEMBER_CORE_OK) {
        board_member_result(outcome, r);
        return;
    }
    for (uint32_t u = 1; u <= change.through; u++) {
        if (members_name(u)) {
            vault_worker_account(u, moderation_epoch(u));
        }
    }
    r->all_accounts_changed = 1;
    r->password_changed = 1;
    r->account_epoch = change.actor_epoch;
    strcpy(r->text, "GROUP MOVED\r\n");
}

static void edit_member_profile(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    MemberOutcome result = member_core_profile_admin_set(&actor, q->cursor, q->number, q->body);
    if (result == MEMBER_CORE_OK) {
        r->setting_display = (SettingDisplayResult){SETTING_DISPLAY_MEMBER_PROFILE, q->cursor, 0};
        strcpy(r->text, "PROFILE SAVED\r\n");
    } else {
        board_member_result(
            result == MEMBER_CORE_EXTRAS_STORAGE ? MEMBER_CORE_PROFILE_EDIT : result, r);
    }
}

static void execute_profile(const BoardRequest *q, BoardResult *r) {
    if (!q->user) {
        board_fail(r, "ERR login required\r\n");
        return;
    }
    if (q->action == 'G') {
        move_member_group(q, r);
        return;
    }
    if (q->action == 'A') {
        edit_member_profile(q, r);
        return;
    }
    MemberActor actor = {q->user, q->user_epoch};
    if (q->action == 'I' || q->action == 'E') {
        MemberDocument kind =
            q->action == 'I' && q->number == 1 ? MEMBER_DOCUMENT_BIO : MEMBER_DOCUMENT_BUFFER;
        MemberOutcome result =
            member_core_document_get(&actor, kind, r->draft_body, sizeof(r->draft_body));
        if (result != MEMBER_CORE_OK) {
            board_member_result(result, r);
            return;
        }
        r->service_action = q->action == 'I' ? '8' : '9';
        r->service_number = q->number;
        if (q->action == 'I') {
            strcpy(r->text, "DOCUMENT EDIT\r\n");
        }
        return;
    }
    MemberOutcome result =
        q->action == 'V' ? member_core_profile_visibility(&actor, q->number, q->cursor)
        : (q->action == 'B' || q->action == 'C')
            ? member_core_document_save(
                  &actor, q->action == 'B' ? MEMBER_DOCUMENT_BIO : MEMBER_DOCUMENT_BUFFER, q->body)
            : member_core_profile_set(&actor, q->number, q->body);
    if (result != MEMBER_CORE_OK) {
        board_member_result(result, r);
        return;
    }
    if (q->action == 'V') {
        r->board_refresh = 1;
    }
    if (q->action == 'B' || q->action == 'C') {
        r->service_action = '0';
        r->service_number = q->scope ? 0 : 1;
    }
    strcpy(r->text, "PROFILE SAVED\r\n");
}

static const char *member_state_text(MemberState state) {
    return state == MEMBER_STATE_PENDING     ? "pending"
           : state == MEMBER_STATE_SUSPENDED ? "suspended"
                                             : "active";
}

static void member_rights_result(BoardResult *r, const MemberRights *rights) {
    r->member_display = MEMBER_DISPLAY_RIGHTS;
    r->member_rights = *rights;
    char groups[401] = "";
    size_t used = 0;
    for (unsigned i = 0; i < sizeof(rights->groups); i++) {
        if (rights->groups[i]) {
            used += (size_t)snprintf(groups + used, sizeof(groups) - used, "%s%u", used ? "," : "",
                                     i + 1);
        }
    }
    snprintf(r->text, sizeof(r->text), "RIGHTS %u LEVEL %d GROUPS %s STATUS %s\r\n", rights->user,
             rights->level, *groups ? groups : "-", member_state_text(rights->state));
}

static void remove_member(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    MemberChange change;
    MemberOutcome result = member_core_remove(&actor, q->number, (unsigned)q->action, &change);
    if (result != MEMBER_CORE_OK) {
        board_member_result(result, r);
        return;
    }
    r->account_user = change.user;
    r->account_epoch = change.epoch;
    r->member_display = MEMBER_DISPLAY_REMOVED;
    r->member_removal = (unsigned)q->action;
    snprintf(r->text, sizeof(r->text), "MEMBER REMOVED %u KIND %d\r\n", change.user, q->action);
}

static void list_applications(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    MemberPage page;
    MemberOutcome outcome = member_core_applications(&actor, q->cursor, &page);
    if (outcome != MEMBER_CORE_OK) {
        board_member_result(outcome, r);
        return;
    }
    OPERATION_PAGE(r, MEMBERS, members, page);
    r->member_display = MEMBER_DISPLAY_APPLICATIONS;
    size_t used = (size_t)snprintf(r->text, sizeof(r->text), "APPLICATIONS\r\n");
    for (unsigned i = 0; i < page.count; i++) {
        used += (size_t)snprintf(r->text + used, sizeof(r->text) - used, "APPLICATION %u %s\r\n",
                                 page.rows[i].id, page.rows[i].name);
    }
    board_end_listing(r, used, page.next);
}

static void execute_rights(const BoardRequest *q, BoardResult *r) {
    uint32_t target = q->number ? q->number : q->user;
    if (!q->action) {
        MemberActor actor = {q->user, q->user_epoch};
        MemberRights rights;
        MemberOutcome outcome = member_core_rights(&actor, target, &rights);
        if (outcome != MEMBER_CORE_OK) {
            board_member_result(outcome, r);
            return;
        }
        member_rights_result(r, &rights);
        return;
    }
    if (q->action == 'P') {
        list_applications(q, r);
        return;
    }
    if (q->action == 'A' || q->action == 'L' || q->action == 'G' || q->action == 'D') {
        MemberActor actor = {q->user, q->user_epoch};
        MemberChange change;
        MemberOutcome outcome;
        if (q->action == 'A') {
            outcome = member_core_approve(&actor, target, &change);
        } else if (q->action == 'L') {
            outcome = member_core_level(&actor, target, q->cursor, &change);
        } else {
            outcome =
                member_core_group(&actor, q->board, target, q->cursor, q->action == 'G', &change);
        }
        if (outcome != MEMBER_CORE_OK) {
            board_member_result(outcome, r);
            return;
        }
        r->account_user = change.user;
        r->account_epoch = change.epoch;
    } else {
        if (!members_name(q->user)) {
            board_fail(r, "ERR login required\r\n");
            return;
        }
        if (!moderation_admin(q->user)) {
            board_fail(r, "ERR admin required\r\n");
            return;
        }
        if (!members_active(target)) {
            board_fail(r, "ERR no member\r\n");
            return;
        }
    }
    /* The mutation can change the epoch. Read back the committed rights without
     * resubmitting the request under the caller's previous epoch. */
    MemberRights rights = {.user = target,
                           .level = members_level(target),
                           .state = members_pending(target)        ? MEMBER_STATE_PENDING
                                    : moderation_suspended(target) ? MEMBER_STATE_SUSPENDED
                                                                   : MEMBER_STATE_ACTIVE};
    for (unsigned i = 0; i < sizeof(rights.groups); i++) {
        rights.groups[i] = members_in_group(target, i + 1) != 0;
    }
    member_rights_result(r, &rights);
}

static void report_role(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    MemberRole role;
    MemberOutcome result = member_core_role(&actor, &role);
    if (result != MEMBER_CORE_OK) {
        board_member_result(result, r);
        return;
    }
    r->feedback.reported_role = role;
    snprintf(r->text, sizeof(r->text), "ROLE %s\r\n",
             role == MEMBER_ROLE_ADMIN    ? "admin"
             : role == MEMBER_ROLE_MEMBER ? "member"
                                          : "guest");
}

int board_member_service(const BoardRequest *q, BoardResult *r) {
    switch (q->op) {
    case BOARD_MEMBER_LIFECYCLE:
        remove_member(q, r);
        break;
    case '%':
        execute_rights(q, r);
        break;
    case 'z':
        report_role(q, r);
        break;
    default:
        return 0;
    }
    return 1;
}

static void save_charset(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    MemberOutcome outcome = member_core_charset_save(&actor, q->charset);
    if (outcome != MEMBER_CORE_OK) {
        board_member_result(outcome, r);
        return;
    }
    r->saved_charset = q->charset;
    strcpy(r->text,
           q->charset == CHARSET_UNSET ? "CHARSET SAVED DEFAULT\r\n" : "CHARSET SAVED\r\n");
}

static void save_theme(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    MemberOutcome outcome = member_core_theme_save(&actor, q->display_theme);
    if (outcome != MEMBER_CORE_OK) {
        board_member_result(outcome, r);
        return;
    }
    r->saved_theme = q->display_theme;
    strcpy(r->text, r->saved_theme == DISPLAY_THEME_UNSET ? "THEME RESET\r\n" : "THEME SAVED\r\n");
}

static void save_language(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    r->feedback.display_language_reply = 1;
    MemberOutcome outcome = member_core_language_save(&actor, q->title);
    if (outcome != MEMBER_CORE_OK) {
        board_member_result(outcome, r);
        return;
    }
    snprintf(r->display_language, sizeof(r->display_language), "%.*s",
             (int)sizeof(r->display_language) - 1, q->title);
    snprintf(r->text, sizeof(r->text), "LANG SAVED %s\r\n", q->title);
}

static void execute_ui_preference(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    MemberOutcome outcome = q->number == 4 ? member_core_ui_save(&actor, q->title)
                                           : member_core_ui_get(&actor, r->ui_profile);
    if (outcome != MEMBER_CORE_OK) {
        board_member_result(outcome, r);
        return;
    }
    if (q->number == 4) {
        strcpy(r->ui_profile, q->title);
        r->feedback.ui_profile_saved = 1;
    }
    snprintf(r->text, sizeof(r->text), "UI PREF %s %s\r\n", q->number == 4 ? "SAVED" : "STORED",
             *r->ui_profile ? r->ui_profile : "DEFAULT");
}

static void execute_member_preferences(const BoardRequest *q, BoardResult *r) {
    if (!q->user) {
        board_fail(r, "ERR login required\r\n");
        return;
    }
    if (q->number > 2 || (q->number == 1 && (q->cursor > 1 || q->title[0] < '0' ||
                                             q->title[0] > '1' || q->title[1]))) {
        board_fail(r, "ERR preferences\r\n");
        return;
    }
    MemberActor actor = {q->user, q->user_epoch};
    MemberPreferences preferences;
    MemberOutcome result;
    if (q->number == 1) {
        MemberPreferences input = {0,        (int)q->cursor,   q->title[0] - '0',
                                   q->scope, q->audit_article, q->audit_actor,
                                   q->ui_aux};
        result = member_core_save_preferences(&actor, &input, &preferences);
    } else {
        result = member_core_preferences(&actor, &preferences);
    }
    if (result != MEMBER_CORE_OK) {
        board_member_result(result, r);
        return;
    }
    OPERATION_PAGE(r, PREFERENCES, preferences, preferences);
    if (!preferences.present) {
        strcpy(r->text, "PREFS NONE\r\n");
        return;
    }
    if (q->number == 2) {
        MemberMenuMode menu_mode;
        result = member_core_menu_get(&actor, &menu_mode);
        if (result != MEMBER_CORE_OK) {
            board_member_result(result, r);
            return;
        }
        r->preferences = 1;
        r->menu_mode = (int)menu_mode;
        r->language = preferences.language;
        r->pager = preferences.pager;
        r->editor_preference = preferences.editor;
        r->columns = preferences.columns;
        r->rows = preferences.rows;
        r->ui_aux = preferences.aux;
    }
    r->feedback.preferences_saved = q->number == 1;
    snprintf(r->text, sizeof(r->text), "PREFS %s %s %s\r\n",
             q->number == 1   ? "SAVED"
             : q->number == 2 ? "LOADED"
                              : "STORED",
             preferences.language ? "en" : "ja", preferences.pager ? "ON" : "OFF");
}

static void execute_preferences(const BoardRequest *q, BoardResult *r) {
    if (r->feedback.display_theme_reply) {
        save_theme(q, r);
    } else if (q->number == 5) {
        save_language(q, r);
    } else if (q->number == 3 || q->number == 4) {
        execute_ui_preference(q, r);
    } else {
        execute_member_preferences(q, r);
    }
}

static void reset_member_password(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    MemberChange change;
    if (!q->action) {
        MemberOutcome result = member_core_reset_check(&actor, q->number);
        if (result != MEMBER_CORE_OK) {
            board_member_result(result, r);
            return;
        }
        r->service_action = 'p';
        r->service_number = q->number;
        strcpy(r->text, "NEW PASSWORD\r\n");
        return;
    }
    MemberOutcome result = member_core_reset_password(&actor, q->number, q->new_password, &change);
    if (result != MEMBER_CORE_OK) {
        board_member_result(result, r);
        return;
    }
    r->account_user = change.user;
    r->account_epoch = change.epoch;
    snprintf(r->text, sizeof(r->text), "PASSWORD RESET %u\r\n", change.user);
}

static void change_member_password(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    MemberChange change;
    MemberOutcome result = member_core_password(&actor, q->password, q->new_password, &change);
    if (result != MEMBER_CORE_OK) {
        board_member_result(result, r);
        return;
    }
    r->password_changed = 1;
    r->account_user = change.user;
    r->account_epoch = change.epoch;
    strcpy(r->text, "PASSWORD CHANGED\r\n");
}

static void list_members(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    MemberOutcome result;
    if (q->op == 't') {
        MemberSummary member;
        result = member_core_get(&actor, q->number, &member);
        if (result != MEMBER_CORE_OK) {
            board_member_result(result, r);
            return;
        }
        OPERATION_PAGE(r, MEMBER_DETAIL, member, member);
        snprintf(r->text, sizeof(r->text), "MEMBER %u %s %s\r\n", member.id, member.name,
                 member_state_text(member.state));
        return;
    }
    MemberPage page;
    result = member_core_list(&actor, q->number, &page);
    if (result != MEMBER_CORE_OK) {
        board_member_result(result, r);
        return;
    }
    OPERATION_PAGE(r, MEMBERS, members, page);
    size_t pos = (size_t)snprintf(r->text, sizeof(r->text), "MEMBERS\r\n");
    for (unsigned i = 0; i < page.count; i++) {
        const MemberSummary *member = &page.rows[i];
        pos += (size_t)snprintf(r->text + pos, sizeof(r->text) - pos, "MEMBER %u %s %s\r\n",
                                member->id, member->name, member_state_text(member->state));
    }
    board_end_listing(r, pos, page.next);
}

static void set_member_suspension(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    MemberChange change;
    MemberOutcome result = member_core_suspend(&actor, q->number, q->op == 'x', &change);
    if (result != MEMBER_CORE_OK) {
        board_member_result(result, r);
        return;
    }
    r->account_user = change.user;
    r->account_epoch = change.epoch;
    r->member_display = q->op == 'x' ? MEMBER_DISPLAY_SUSPENDED : MEMBER_DISPLAY_RESUMED;
    snprintf(r->text, sizeof(r->text), "%s %u\r\n", q->op == 'x' ? "SUSPENDED" : "RESUMED",
             change.user);
}

int board_member_execute(const BoardRequest *q, BoardResult *r) {
    switch (q->op) {
    case ')':
        execute_profile(q, r);
        break;
    case BOARD_SAVE_CHARSET:
        save_charset(q, r);
        break;
    case 'V':
        execute_preferences(q, r);
        break;
    case '~':
        reset_member_password(q, r);
        break;
    case 'k':
        change_member_password(q, r);
        break;
    case 'l':
    case 't':
        list_members(q, r);
        break;
    case 'x':
    case 'y':
        set_member_suspension(q, r);
        break;
    default:
        return 0;
    }
    return 1;
}

void board_member_settings(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    MemberCheckWindow window;
    MemberOutcome result;
    switch (q->action) {
    case 'v':
        result = member_core_menu_save(&actor, (MemberMenuMode)q->number);
        break;
    case 'N':
        result = member_core_check_begin(&actor, (MemberCheckKind)q->number, q->title, &window);
        break;
    case 'n':
        result = member_core_check_commit(&actor, (MemberCheckKind)q->number, q->title, q->until);
        break;
    default:
        board_fail(r, "ERR command\r\n");
        return;
    }
    if (result == MEMBER_CORE_INVALID) {
        board_fail(r, "ERR command\r\n");
    } else if (result != MEMBER_CORE_OK) {
        board_member_result(result, r);
    } else if (q->action == 'v') {
        r->service_number = q->number;
        strcpy(r->text, "MENU MODE SAVED\r\n");
    } else if (q->action == 'N') {
        r->service_action = 'n';
        r->service_number = q->number;
        r->since = window.since;
        r->until = window.until;
    } else {
        r->feedback.checkpoint_saved = 1;
        strcpy(r->text, "CHECKPOINT SAVED\r\n");
    }
}

static void application_reply(const MemberApplication *data, BoardResult *r) {
    OPERATION_PAGE(r, APPLICATION, application, *data);
    size_t n = (size_t)snprintf(r->text, sizeof(r->text), "APPLICATION %u %s\r\n",
                                data->profile.user, data->profile.name);
    for (unsigned f = 0; f < PROFILE_FIELDS; f++) {
        n += (size_t)snprintf(r->text + n, sizeof(r->text) - n, "%s %s\r\n", profile_key(f),
                              member_profile_value(&data->profile, f));
    }
    const char *keys[] = {"FROMBBS", "SYSOPNOTE"};
    for (unsigned f = 0; f < 2; f++) {
        if (data->notes.present[f]) {
            n += (size_t)snprintf(r->text + n, sizeof(r->text) - n, "%s %s\r\n", keys[f],
                                  data->notes.values[f]);
        }
    }
    snprintf(r->text + n, sizeof(r->text) - n, "END APPLICATION\r\n");
}

void board_member_application(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    if (q->action == 'A') {
        MemberApplication application;
        MemberOutcome result = member_core_application_get(&actor, q->number, &application);
        if (result != MEMBER_CORE_OK) {
            board_member_result(result, r);
            return;
        }
        application_reply(&application, r);
        return;
    }
    if (q->action != 'a') {
        board_fail(r, "ERR command\r\n");
        return;
    }
    ApplicationNoteField field = !strcmp(q->title, "FROMBBS")     ? APPLICATION_FROM_BBS
                                 : !strcmp(q->title, "SYSOPNOTE") ? APPLICATION_SYSOP_NOTE
                                                                  : (ApplicationNoteField)-1;
    MemberOutcome result = member_core_application_set(&actor, q->number, field, q->body);
    if (result != MEMBER_CORE_OK) {
        board_member_result(result, r);
        return;
    }
    r->setting_display = (SettingDisplayResult){SETTING_DISPLAY_APPLICATION, q->number, 0};
    strcpy(r->text, "APPLICATION SAVED\r\n");
}
