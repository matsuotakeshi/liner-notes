#define _POSIX_C_SOURCE 200809L
#include "board_member.h"
#include "board_member_pages.h"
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

/* Map standard member failures once. Operation-specific translations stay
 * at the call site, including errors after a successful first lookup. */
static int member_request_failed(MemberOutcome outcome, BoardResult *r) {
    if (outcome == MEMBER_CORE_OK) {
        return 0;
    }
    board_member_result(outcome, r);
    return 1;
}

/* An unchanged account can succeed with an empty notification. Never infer
 * its identity from the request or forward a failed mutation to the vault. */
static int publish_member_change(MemberOutcome outcome, const MemberChange *change,
                                 BoardResult *r) {
    if (member_request_failed(outcome, r)) {
        return 0;
    }
    r->account_user = change->user;
    r->account_epoch = change->epoch;
    return 1;
}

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
    if (member_request_failed(result, r)) {
        return;
    }
    board_reply_profile(r, &profile);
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
    if (member_request_failed(result, r)) {
        return;
    }
    if (!q->notes_unread || !page.count) {
        board_reply_profiles(r, &page, q->title);
        return;
    }
    MemberProfile profile;
    result = member_core_profile_get(&actor, page.rows[0].user, NULL, &profile);
    if (result != MEMBER_CORE_OK) {
        /* Keep the successful search page if the second lookup was rejected. */
        OPERATION_PAGE(r, PROFILES, profiles, page);
        board_member_result(result, r);
        return;
    }
    board_reply_profile_match(r, &profile, page.next);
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
    if (member_request_failed(outcome, r)) {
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

/* Insertion always uses the shared editing buffer. Only an edit can
 * select the biography, even if both requests carry the same number. */
static void read_document(const BoardRequest *q, BoardResult *r, const MemberActor *actor) {
    int edit = q->action == 'I';
    MemberDocument kind = edit && q->number == 1 ? MEMBER_DOCUMENT_BIO : MEMBER_DOCUMENT_BUFFER;
    MemberOutcome result =
        member_core_document_get(actor, kind, r->draft_body, sizeof(r->draft_body));
    if (member_request_failed(result, r)) {
        return;
    }
    r->service_action = edit ? '8' : '9';
    r->service_number = q->number;
    if (edit) {
        strcpy(r->text, "DOCUMENT EDIT\r\n");
    }
}

static void execute_profile(const BoardRequest *q, BoardResult *r) {
    if (!q->user) {
        board_fail(r, "ERR login required\r\n");
        return;
    }
    MemberActor actor = {q->user, q->user_epoch};
    MemberOutcome result;
    switch (q->action) {
    case 'G':
        move_member_group(q, r);
        return;
    case 'A':
        edit_member_profile(q, r);
        return;
    case 'I':
    case 'E':
        read_document(q, r, &actor);
        return;
    case 'V':
        result = member_core_profile_visibility(&actor, q->number, q->cursor);
        if (result == MEMBER_CORE_OK) {
            r->board_refresh = 1;
        }
        break;
    case 'B':
    case 'C': {
        MemberDocument kind = q->action == 'B' ? MEMBER_DOCUMENT_BIO : MEMBER_DOCUMENT_BUFFER;
        result = member_core_document_save(&actor, kind, q->body);
        if (result == MEMBER_CORE_OK) {
            r->service_action = '0';
            r->service_number = q->scope ? 0 : 1;
        }
        break;
    }
    default:
        result = member_core_profile_set(&actor, q->number, q->body);
        break;
    }
    if (member_request_failed(result, r)) {
        return;
    }
    strcpy(r->text, "PROFILE SAVED\r\n");
}

static void remove_member(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    MemberChange change;
    MemberOutcome result = member_core_remove(&actor, q->number, (unsigned)q->action, &change);
    if (!publish_member_change(result, &change, r)) {
        return;
    }
    r->member_display = MEMBER_DISPLAY_REMOVED;
    r->member_removal = (unsigned)q->action;
    snprintf(r->text, sizeof(r->text), "MEMBER REMOVED %u KIND %d\r\n", change.user, q->action);
}

static void list_applications(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    MemberPage page;
    MemberOutcome outcome = member_core_applications(&actor, q->cursor, &page);
    if (member_request_failed(outcome, r)) {
        return;
    }
    board_reply_applications(r, &page);
}

static void reply_current_rights(uint32_t target, BoardResult *r) {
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
    board_reply_rights(r, &rights);
}

/* Legacy nonzero actions outside the mutation set are admin-only lookups. */
static void admin_rights_lookup(const BoardRequest *q, uint32_t target, BoardResult *r) {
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
    reply_current_rights(target, r);
}

static void execute_rights(const BoardRequest *q, BoardResult *r) {
    uint32_t target = q->number ? q->number : q->user;
    MemberActor actor = {q->user, q->user_epoch};
    MemberChange change;
    MemberOutcome outcome;
    switch (q->action) {
    case 0: {
        MemberRights rights;
        outcome = member_core_rights(&actor, target, &rights);
        if (member_request_failed(outcome, r)) {
            return;
        }
        board_reply_rights(r, &rights);
        return;
    }
    case 'P':
        list_applications(q, r);
        return;
    case 'A':
        outcome = member_core_approve(&actor, target, &change);
        break;
    case 'L':
        outcome = member_core_level(&actor, target, q->cursor, &change);
        break;
    case 'G':
    case 'D':
        outcome = member_core_group(&actor, q->board, target, q->cursor, q->action == 'G', &change);
        break;
    default:
        admin_rights_lookup(q, target, r);
        return;
    }
    if (publish_member_change(outcome, &change, r)) {
        reply_current_rights(target, r);
    }
}

static void report_role(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    MemberRole role;
    MemberOutcome result = member_core_role(&actor, &role);
    if (member_request_failed(result, r)) {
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

/* Legacy V request numbers. Theme replies also need the routing flag set
 * before dispatch, including when storage or session checks fail. */
enum {
    PREF_QUERY = 0,
    PREF_SAVE = 1,
    PREF_LOAD = 2,
    PREF_UI_QUERY = 3,
    PREF_UI_SAVE = 4,
    PREF_LANGUAGE_SAVE = 5
};

static void save_charset(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    MemberOutcome outcome = member_core_charset_save(&actor, q->charset);
    if (member_request_failed(outcome, r)) {
        return;
    }
    r->saved_charset = q->charset;
    strcpy(r->text,
           q->charset == CHARSET_UNSET ? "CHARSET SAVED DEFAULT\r\n" : "CHARSET SAVED\r\n");
}

static void save_theme(const MemberActor *actor, DisplayTheme theme, BoardResult *r) {
    MemberOutcome outcome = member_core_theme_save(actor, theme);
    if (member_request_failed(outcome, r)) {
        return;
    }
    r->saved_theme = theme;
    strcpy(r->text, theme == DISPLAY_THEME_UNSET ? "THEME RESET\r\n" : "THEME SAVED\r\n");
}

static void save_language(const MemberActor *actor, const char *tag, BoardResult *r) {
    r->feedback.display_language_reply = 1;
    MemberOutcome outcome = member_core_language_save(actor, tag);
    if (member_request_failed(outcome, r)) {
        return;
    }
    snprintf(r->display_language, sizeof(r->display_language), "%.*s",
             (int)sizeof(r->display_language) - 1, tag);
    snprintf(r->text, sizeof(r->text), "LANG SAVED %s\r\n", tag);
}

/* NULL queries the profile. An empty string explicitly clears the choice. */
static void ui_preference(const MemberActor *actor, const char *choice, BoardResult *r) {
    MemberOutcome outcome =
        choice ? member_core_ui_save(actor, choice) : member_core_ui_get(actor, r->ui_profile);
    if (member_request_failed(outcome, r)) {
        return;
    }
    if (choice) {
        strcpy(r->ui_profile, choice);
        r->feedback.ui_profile_saved = 1;
    }
    snprintf(r->text, sizeof(r->text), "UI PREF %s %s\r\n", choice ? "SAVED" : "STORED",
             *r->ui_profile ? r->ui_profile : "DEFAULT");
}

/* Only a save decodes the overloaded fields. Reject an out-of-range cursor
 * before converting to int and keep the single-character pager grammar. */
static MemberOutcome terminal_preferences(const MemberActor *actor, const BoardRequest *q,
                                          MemberPreferences *out) {
    if (!actor->user) {
        return MEMBER_CORE_LOGIN_REQUIRED;
    }
    switch (q->number) {
    case PREF_QUERY:
    case PREF_LOAD:
        return member_core_preferences(actor, out);
    case PREF_SAVE:
        break;
    default:
        return MEMBER_CORE_PREFERENCES;
    }
    if (q->cursor > 1 || (q->title[0] != '0' && q->title[0] != '1') || q->title[1]) {
        return MEMBER_CORE_PREFERENCES;
    }
    MemberPreferences input = {.language = (int)q->cursor,
                               .pager = q->title[0] - '0',
                               .editor = q->scope,
                               .columns = q->audit_article,
                               .rows = q->audit_actor,
                               .aux = q->ui_aux};
    return member_core_save_preferences(actor, &input, out);
}

static void apply_preferences(const MemberPreferences *p, MemberMenuMode mode, BoardResult *r) {
    r->preferences = 1;
    r->menu_mode = (int)mode;
    r->language = p->language;
    r->pager = p->pager;
    r->editor_preference = p->editor;
    r->columns = p->columns;
    r->rows = p->rows;
    r->ui_aux = p->aux;
}

static void execute_member_preferences(const MemberActor *actor, const BoardRequest *q,
                                       BoardResult *r) {
    MemberPreferences preferences;
    MemberOutcome result = terminal_preferences(actor, q, &preferences);
    if (member_request_failed(result, r)) {
        return;
    }
    /* Preserve the stored snapshot if a subsequent menu lookup fails.
     * Only a complete load requests a change to the current connection. */
    OPERATION_PAGE(r, PREFERENCES, preferences, preferences);
    if (!preferences.present) {
        strcpy(r->text, "PREFS NONE\r\n");
        return;
    }
    const char *status = "STORED";
    if (q->number == PREF_LOAD) {
        MemberMenuMode mode;
        result = member_core_menu_get(actor, &mode);
        if (member_request_failed(result, r)) {
            return;
        }
        apply_preferences(&preferences, mode, r);
        status = "LOADED";
    } else if (q->number == PREF_SAVE) {
        status = "SAVED";
    }
    r->feedback.preferences_saved = q->number == PREF_SAVE;
    snprintf(r->text, sizeof(r->text), "PREFS %s %s %s\r\n", status,
             preferences.language ? "en" : "ja", preferences.pager ? "ON" : "OFF");
}

static void execute_preferences(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    if (r->feedback.display_theme_reply) {
        save_theme(&actor, q->display_theme, r);
        return;
    }
    switch (q->number) {
    case PREF_UI_QUERY:
        ui_preference(&actor, NULL, r);
        break;
    case PREF_UI_SAVE:
        ui_preference(&actor, q->title, r);
        break;
    case PREF_LANGUAGE_SAVE:
        save_language(&actor, q->title, r);
        break;
    default:
        execute_member_preferences(&actor, q, r);
        break;
    }
}

static void reset_member_password(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    MemberChange change;
    if (!q->action) {
        MemberOutcome result = member_core_reset_check(&actor, q->number);
        if (member_request_failed(result, r)) {
            return;
        }
        r->service_action = 'p';
        r->service_number = q->number;
        strcpy(r->text, "NEW PASSWORD\r\n");
        return;
    }
    MemberOutcome result = member_core_reset_password(&actor, q->number, q->new_password, &change);
    if (!publish_member_change(result, &change, r)) {
        return;
    }
    snprintf(r->text, sizeof(r->text), "PASSWORD RESET %u\r\n", change.user);
}

static void change_member_password(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    MemberChange change;
    MemberOutcome result = member_core_password(&actor, q->password, q->new_password, &change);
    if (!publish_member_change(result, &change, r)) {
        return;
    }
    r->password_changed = 1;
    strcpy(r->text, "PASSWORD CHANGED\r\n");
}

static void list_members(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    MemberOutcome result;
    if (q->op == 't') {
        MemberSummary member;
        result = member_core_get(&actor, q->number, &member);
        if (member_request_failed(result, r)) {
            return;
        }
        board_reply_member(r, &member);
        return;
    }
    MemberPage page;
    result = member_core_list(&actor, q->number, &page);
    if (member_request_failed(result, r)) {
        return;
    }
    board_reply_members(r, &page);
}

static void set_member_suspension(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    MemberChange change;
    MemberOutcome result = member_core_suspend(&actor, q->number, q->op == 'x', &change);
    if (!publish_member_change(result, &change, r)) {
        return;
    }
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

/* Extended settings use the command error for an invalid mode, scope or stamp. */
static int settings_failed(MemberOutcome status, BoardResult *r) {
    if (status == MEMBER_CORE_INVALID) {
        board_fail(r, "ERR command\r\n");
        return 1;
    }
    return member_request_failed(status, r);
}

void board_member_settings(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    switch (q->action) {
    case 'v': {
        MemberOutcome status = member_core_menu_save(&actor, (MemberMenuMode)q->number);
        if (!settings_failed(status, r)) {
            r->service_number = q->number;
            strcpy(r->text, "MENU MODE SAVED\r\n");
        }
        return;
    }
    case 'N': {
        MemberCheckWindow window;
        MemberOutcome status =
            member_core_check_begin(&actor, (MemberCheckKind)q->number, q->title, &window);
        if (!settings_failed(status, r)) {
            r->service_action = 'n';
            r->service_number = q->number;
            r->since = window.since;
            r->until = window.until;
        }
        return;
    }
    case 'n': {
        MemberOutcome status =
            member_core_check_commit(&actor, (MemberCheckKind)q->number, q->title, q->until);
        if (!settings_failed(status, r)) {
            r->feedback.checkpoint_saved = 1;
            strcpy(r->text, "CHECKPOINT SAVED\r\n");
        }
        return;
    }
    default:
        board_fail(r, "ERR command\r\n");
        return;
    }
}

void board_member_application(const BoardRequest *q, BoardResult *r) {
    MemberActor actor = {q->user, q->user_epoch};
    if (q->action == 'A') {
        MemberApplication application;
        MemberOutcome result = member_core_application_get(&actor, q->number, &application);
        if (member_request_failed(result, r)) {
            return;
        }
        board_reply_application(r, &application);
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
    if (member_request_failed(result, r)) {
        return;
    }
    r->setting_display = (SettingDisplayResult){SETTING_DISPLAY_APPLICATION, q->number, 0};
    strcpy(r->text, "APPLICATION SAVED\r\n");
}
