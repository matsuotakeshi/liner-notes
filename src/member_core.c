#include "member_core.h"
#include "member_core_internal.h"
#include "member_login.h"
#include "group_epoch_internal.h"
#include "group_bits.h"
#include "members.h"
#include "moderation.h"
#include "extras.h"
#include "catalog.h"
#include "app_limits.h"
#include <string.h>

enum { LEVEL_LIMIT = 5 };

MemberOutcome member_account_health(void) {
    if (members_broken()) {
        return MEMBER_CORE_STORAGE;
    }
    if (moderation_broken()) {
        return MEMBER_CORE_MODERATION_STORAGE;
    }
    return MEMBER_CORE_OK;
}

/** Check the supplied session, allowing a guest only when admin is not required. */
static MemberOutcome authorize(const MemberActor *actor, int admin) {
    MemberOutcome result = member_account_health();
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    uint32_t user = actor ? actor->user : 0;
    if (user && (!members_name(user) || moderation_session_revoked(user, actor->epoch))) {
        return MEMBER_CORE_REVOKED;
    }
    if (admin && (!user || !moderation_admin(user))) {
        return MEMBER_CORE_ADMIN_REQUIRED;
    }
    return MEMBER_CORE_OK;
}

MemberOutcome member_require_login(const MemberActor *actor) {
    MemberOutcome result = authorize(actor, 0);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    return actor && actor->user ? MEMBER_CORE_OK : MEMBER_CORE_LOGIN_REQUIRED;
}

MemberOutcome member_core_role(const MemberActor *actor, MemberRole *out) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    *out = MEMBER_ROLE_NONE;
    MemberOutcome result = authorize(actor, 0);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    uint32_t user = actor ? actor->user : 0;
    if (!user) {
        *out = MEMBER_ROLE_GUEST;
    } else {
        *out = moderation_admin(user) ? MEMBER_ROLE_ADMIN : MEMBER_ROLE_MEMBER;
    }
    return MEMBER_CORE_OK;
}

static MemberState account_state(uint32_t id) {
    if (members_pending(id)) {
        return MEMBER_STATE_PENDING;
    }
    return moderation_suspended(id) ? MEMBER_STATE_SUSPENDED : MEMBER_STATE_ACTIVE;
}

typedef enum { DIRECTORY_ALL, DIRECTORY_PENDING } DirectoryMode;

/* Copy the borrowed name before account_state can replace its index cell.
 * The pending directory has already checked this account's status. */
static MemberOutcome read_summary(uint32_t id, const char *name, DirectoryMode mode,
                                  MemberSummary *out) {
    if (!name) {
        return MEMBER_CORE_NOT_FOUND;
    }
    size_t length = 0;
    while (length < sizeof(out->name) && name[length]) {
        length++;
    }
    if (length == sizeof(out->name)) {
        return MEMBER_CORE_STORAGE;
    }
    out->id = id;
    memcpy(out->name, name, length + 1);
    out->state = mode == DIRECTORY_PENDING ? MEMBER_STATE_PENDING : account_state(id);
    return member_account_health();
}

MemberOutcome member_core_get(const MemberActor *actor, uint32_t target, MemberSummary *out) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    memset(out, 0, sizeof(*out));
    MemberOutcome result = authorize(actor, 1);
    if (result == MEMBER_CORE_OK) {
        result = read_summary(target, members_name(target), DIRECTORY_ALL, out);
    }
    if (result != MEMBER_CORE_OK) {
        memset(out, 0, sizeof(*out));
    }
    return result;
}

MemberOutcome member_require_admin(const MemberActor *actor) {
    MemberOutcome result = member_require_login(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    return moderation_admin(actor->user) ? MEMBER_CORE_OK : MEMBER_CORE_ADMIN_REQUIRED;
}

/**
 * @brief Return up to one page and look ahead to the first eligible, undisplayed ID.
 * Directory requests and pending applications have different guest error codes.
 * Even a failure during lookahead invalidates every row in this response.
 */
static MemberOutcome directory_page(const MemberActor *actor, DirectoryMode mode, uint32_t start,
                                    MemberPage *out) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    memset(out, 0, sizeof(*out));
    MemberOutcome result =
        mode == DIRECTORY_PENDING ? member_require_admin(actor) : authorize(actor, 1);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    uint32_t total = members_count();
    if (total > MEMBER_MAX) {
        return MEMBER_CORE_STORAGE;
    }
    uint32_t id = start ? start : 1;
    for (; id <= total; id++) {
        /* Look ahead using only the field that decides eligibility. */
        const char *name = NULL;
        if (mode == DIRECTORY_PENDING) {
            if (!members_pending(id)) {
                continue;
            }
        } else {
            name = members_name(id);
            if (!name) {
                continue;
            }
        }
        if (out->count == sizeof(out->rows) / sizeof(out->rows[0])) {
            break;
        }
        if (mode == DIRECTORY_PENDING) {
            name = members_name(id);
        }
        result = read_summary(id, name, mode, &out->rows[out->count]);
        if (result != MEMBER_CORE_OK) {
            break;
        }
        out->count++;
    }
    MemberOutcome health = member_account_health();
    if (health != MEMBER_CORE_OK) {
        result = health;
    }
    if (result != MEMBER_CORE_OK) {
        memset(out, 0, sizeof(*out));
        return result;
    }
    out->next = id <= total ? id : 0;
    return MEMBER_CORE_OK;
}

MemberOutcome member_core_list(const MemberActor *actor, uint32_t start, MemberPage *out) {
    return directory_page(actor, DIRECTORY_ALL, start, out);
}

MemberOutcome member_core_applications(const MemberActor *actor, uint32_t start, MemberPage *out) {
    return directory_page(actor, DIRECTORY_PENDING, start, out);
}

/* Suspension and chat removal share audit capacity. Check both stores before
 * interpreting the request, but resolve the target using each operation's rules. */
static MemberOutcome moderation_operator(const MemberActor *actor) {
    MemberOutcome result = authorize(actor, 1);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (extras_broken()) {
        return MEMBER_CORE_EXTRAS_STORAGE;
    }
    return MEMBER_CORE_OK;
}

static MemberOutcome moderation_target(const MemberActor *actor, uint32_t target) {
    if (target == actor->user || moderation_protected(target)) {
        return MEMBER_CORE_PROTECTED;
    }
    if ((uint64_t)moderation_count() + extras_audit_count() >= UINT32_MAX) {
        return MEMBER_CORE_MODERATION_UNCERTAIN;
    }
    return MEMBER_CORE_OK;
}

MemberOutcome member_core_suspend(const MemberActor *actor, uint32_t target, int suspend,
                                  MemberChange *out) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    memset(out, 0, sizeof(*out));
    MemberOutcome result = moderation_operator(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (suspend != 0 && suspend != 1) {
        return MEMBER_CORE_INVALID;
    }
    if (!members_name(target)) {
        return MEMBER_CORE_NOT_FOUND;
    }
    result = moderation_target(actor, target);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (!moderation_suspend(target, actor->user, suspend)) {
        return MEMBER_CORE_MODERATION_UNCERTAIN;
    }
    out->user = target;
    out->epoch = moderation_epoch(target);
    return MEMBER_CORE_OK;
}

/** Publish once, after a committed mutation. Suspension advances its own epoch. */
static void publish_change(uint32_t target, MemberChange *out) {
    moderation_credentials_changed(target);
    out->user = target;
    out->epoch = moderation_epoch(target);
}

/** Approval and rights stores return 1 for a change and 2 for a successful no-op
 * where supported. Only a change invalidates existing connections. */
static MemberOutcome finish_rights_change(int saved, uint32_t target, MemberChange *out) {
    if (saved <= 0) {
        return saved < 0 ? MEMBER_CORE_STORAGE : MEMBER_CORE_RIGHTS_INVALID;
    }
    if (saved == 1) {
        publish_change(target, out);
    }
    return MEMBER_CORE_OK;
}

/* Only approval and level changes require this sequence. Group changes also
 * support scoped delegation, and legacy queries have their own error order. */
static MemberOutcome prepare_admin_rights_change(const MemberActor *actor, uint32_t target,
                                                 MemberChange *out) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    memset(out, 0, sizeof(*out));
    MemberOutcome result = member_require_admin(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    return members_active(target) ? MEMBER_CORE_OK : MEMBER_CORE_NOT_FOUND;
}

MemberOutcome member_core_approve(const MemberActor *actor, uint32_t target, MemberChange *out) {
    MemberOutcome result = prepare_admin_rights_change(actor, target, out);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    int saved = members_approve(target, actor->user);
    return finish_rights_change(saved, target, out);
}

/* Worker-owned, in-memory snapshot. Only after an authorized query or update. */
static void read_rights(uint32_t target, MemberRights *out) {
    _Static_assert(sizeof(out->groups) / sizeof(out->groups[0]) == GROUP_NUMBER_MAX,
                   "rights require one flag for each member group");
    MemberAccess access = members_access(target);
    out->user = target;
    out->level = access.level;
    for (unsigned i = 0; i < GROUP_NUMBER_MAX; i++) {
        GroupBit bit = group_bit(i + 1);
        out->groups[i] = (access.groups[bit.word] & bit.mask) != 0;
    }
    out->state = account_state(target);
}

MemberOutcome member_core_rights(const MemberActor *actor, uint32_t target, MemberRights *out) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    memset(out, 0, sizeof(*out));
    MemberOutcome result = member_require_login(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (target != actor->user && !moderation_admin(actor->user)) {
        return MEMBER_CORE_ADMIN_REQUIRED;
    }
    if (!members_active(target)) {
        return MEMBER_CORE_NOT_FOUND;
    }
    read_rights(target, out);
    if (members_broken() || out->level < 0 || out->level > LEVEL_LIMIT) {
        result = MEMBER_CORE_STORAGE;
    } else if (moderation_broken()) {
        result = MEMBER_CORE_MODERATION_STORAGE;
    }
    if (result != MEMBER_CORE_OK) {
        memset(out, 0, sizeof(*out));
    }
    return result;
}

MemberOutcome member_core_level(const MemberActor *actor, uint32_t target, unsigned level,
                                MemberChange *out) {
    MemberOutcome result = prepare_admin_rights_change(actor, target, out);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (level > LEVEL_LIMIT) {
        return MEMBER_CORE_RIGHTS_INVALID;
    }
    int saved = members_rights(target, actor->user, (int)level, members_groups(target));
    return finish_rights_change(saved, target, out);
}

MemberOutcome member_core_group(const MemberActor *actor, uint32_t board, uint32_t target,
                                unsigned group, int add, MemberChange *out) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    memset(out, 0, sizeof(*out));
    MemberOutcome result = member_require_login(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (!moderation_admin(actor->user) &&
        !(catalog_sigop(board, actor->user) && catalog_group(board, group) &&
          !moderation_protected(target))) {
        return MEMBER_CORE_ADMIN_REQUIRED;
    }
    if (!members_active(target)) {
        return MEMBER_CORE_NOT_FOUND;
    }
    if (!group_number_valid(group) || (add != 0 && add != 1)) {
        return MEMBER_CORE_RIGHTS_INVALID;
    }
    int saved = members_group_change(target, actor->user, group, add);
    return finish_rights_change(saved, target, out);
}

/* Nonstandard legacy lookups require an administrator even for self. Preserve
 * their login, role and target errors after the worker's availability checks. */
static MemberOutcome admin_rights_lookup(const MemberActor *actor, uint32_t target) {
    if (members_broken()) {
        return MEMBER_CORE_STORAGE;
    }
    if (!actor || !members_name(actor->user)) {
        return MEMBER_CORE_LOGIN_REQUIRED;
    }
    if (moderation_session_revoked(actor->user, actor->epoch)) {
        return MEMBER_CORE_REVOKED;
    }
    if (!moderation_admin(actor->user)) {
        return MEMBER_CORE_ADMIN_REQUIRED;
    }
    return members_active(target) ? MEMBER_CORE_OK : MEMBER_CORE_NOT_FOUND;
}

MemberOutcome member_core_manage_rights(const MemberActor *actor,
                                        const MemberRightsRequest *request,
                                        MemberRightsResult *out) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    memset(out, 0, sizeof(*out));
    if (!request) {
        return MEMBER_CORE_INVALID;
    }
    uint32_t target = request->target;
    MemberOutcome outcome;
    switch (request->action) {
    case MEMBER_RIGHTS_QUERY:
        return member_core_rights(actor, target, &out->rights);
    case MEMBER_RIGHTS_ADMIN_QUERY:
        outcome = admin_rights_lookup(actor, target);
        break;
    case MEMBER_RIGHTS_APPROVE:
        outcome = member_core_approve(actor, target, &out->change);
        break;
    case MEMBER_RIGHTS_LEVEL:
        outcome = member_core_level(actor, target, request->value, &out->change);
        break;
    case MEMBER_RIGHTS_ADD_GROUP:
    case MEMBER_RIGHTS_DROP_GROUP:
        outcome = member_core_group(actor, request->board, target, request->value,
                                    request->action == MEMBER_RIGHTS_ADD_GROUP, &out->change);
        break;
    default:
        return MEMBER_CORE_INVALID;
    }
    if (outcome == MEMBER_CORE_OK) {
        /* No-ops have no change.user. The authorized target still has rights. */
        read_rights(target, &out->rights);
    }
    return outcome;
}

MemberOutcome member_core_group_move(const MemberActor *actor, unsigned from, unsigned to,
                                     MemberGroupMove *out) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    memset(out, 0, sizeof(*out));
    MemberOutcome result = member_require_admin(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (!group_move_valid(from, to)) {
        return MEMBER_CORE_RIGHTS_INVALID;
    }
    uint32_t total = members_count();
    if (total > MEMBER_MAX) {
        return MEMBER_CORE_STORAGE;
    }
    int saved = members_group_move(actor->user, from, to);
    if (saved != 1) {
        return saved < 0 ? MEMBER_CORE_STORAGE : MEMBER_CORE_RIGHTS_INVALID;
    }
    *out = group_epoch_advance(GROUP_EPOCH_NAMED, total, actor->user);
    return MEMBER_CORE_OK;
}

MemberOutcome member_core_remove(const MemberActor *actor, uint32_t target, unsigned kind,
                                 MemberChange *out) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    memset(out, 0, sizeof(*out));
    MemberOutcome result = authorize(actor, 0);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    uint32_t user = actor ? actor->user : 0;
    if (kind != MEMBER_RETIRE && (!user || !moderation_admin(user))) {
        return MEMBER_CORE_ADMIN_REQUIRED;
    }
    if (kind == MEMBER_RETIRE) {
        target = user;
    }
    if (!user || !members_active(target)) {
        return MEMBER_CORE_NOT_FOUND;
    }
    if (moderation_protected(target) || (target == user && kind != MEMBER_RETIRE)) {
        return MEMBER_CORE_PROTECTED;
    }
    if (!member_removal_valid(kind)) {
        return MEMBER_CORE_STATE;
    }
    int saved = members_remove(target, user, kind);
    if (saved <= 0) {
        return saved < 0 ? MEMBER_CORE_STORAGE : MEMBER_CORE_STATE;
    }
    publish_change(target, out);
    return MEMBER_CORE_OK;
}

MemberOutcome member_core_reset_check(const MemberActor *actor, uint32_t target) {
    MemberOutcome result = authorize(actor, 1);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (!members_name(target)) {
        return MEMBER_CORE_NOT_FOUND;
    }
    if (target == actor->user || moderation_protected(target)) {
        return MEMBER_CORE_PROTECTED;
    }
    return MEMBER_CORE_OK;
}

/* Password writes have no successful no-op. Publish only a committed change
 * to the account whose password was written, including an administrator reset. */
static MemberOutcome finish_password_change(int changed, uint32_t target, MemberChange *out) {
    if (changed != 1) {
        return changed < 0 ? MEMBER_CORE_STORAGE : MEMBER_CORE_PASSWORD;
    }
    publish_change(target, out);
    return MEMBER_CORE_OK;
}

MemberOutcome member_core_reset_password(const MemberActor *actor, uint32_t target,
                                         const char *replacement, MemberChange *out) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    memset(out, 0, sizeof(*out));
    MemberOutcome result = member_core_reset_check(actor, target);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (!member_password_bytes(replacement)) {
        return MEMBER_CORE_PASSWORD;
    }
    int changed = members_reset_password(target, actor->user, replacement);
    return finish_password_change(changed, target, out);
}

MemberOutcome member_core_password(const MemberActor *actor, const char *current,
                                   const char *replacement, MemberChange *out) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    memset(out, 0, sizeof(*out));
    MemberOutcome result = member_require_login(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (!member_password_bytes(current) || !member_password_bytes(replacement)) {
        return MEMBER_CORE_PASSWORD;
    }
    int changed = members_password(actor->user, current, replacement);
    return finish_password_change(changed, actor->user, out);
}

static MemberOutcome preferences_read(uint32_t user, MemberPreferences *out) {
    PreferenceRecord value;
    int present = members_read_preferences(user, &value);
    MemberOutcome result = member_account_health();
    if (result != MEMBER_CORE_OK || !present) {
        memset(out, 0, sizeof(*out));
        return result;
    }
    *out = (MemberPreferences){.present = 1,
                               .language = value.language,
                               .pager = value.pager,
                               .editor = value.editor,
                               .columns = value.columns,
                               .rows = value.rows,
                               .aux = value.aux};
    return MEMBER_CORE_OK;
}

MemberOutcome member_core_preferences(const MemberActor *actor, MemberPreferences *out) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    memset(out, 0, sizeof(*out));
    MemberOutcome result = member_require_login(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    return preferences_read(actor->user, out);
}

MemberOutcome member_core_save_preferences(const MemberActor *actor, const MemberPreferences *input,
                                           MemberPreferences *out) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    memset(out, 0, sizeof(*out));
    MemberOutcome result = member_require_login(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (!input || input->language < 0 || input->language > 1 || input->pager < 0 ||
        input->pager > 1) {
        return MEMBER_CORE_PREFERENCES;
    }
    if (!members_save_ui_preferences(actor->user, input->language, input->pager, input->editor,
                                     input->columns, input->rows, input->aux)) {
        return MEMBER_CORE_STORAGE;
    }
    return preferences_read(actor->user, out);
}

MemberOutcome member_core_mail_notify(const MemberActor *actor, MemberNotifyAction action,
                                      MemberMailNotify *out) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    memset(out, 0, sizeof(*out));
    MemberOutcome result = member_require_login(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (action != MEMBER_NOTIFY_QUERY && action != MEMBER_NOTIFY_ON &&
        action != MEMBER_NOTIFY_OFF) {
        return MEMBER_CORE_INVALID;
    }
    if (action != MEMBER_NOTIFY_QUERY &&
        !members_set_mail_notify(actor->user, action == MEMBER_NOTIFY_OFF)) {
        return MEMBER_CORE_STORAGE;
    }
    members_mail_notify(actor->user, &out->deny, &out->revision);
    result = member_account_health();
    if (result != MEMBER_CORE_OK) {
        memset(out, 0, sizeof(*out));
    } else {
        out->user = actor->user;
    }
    return result;
}

MemberOutcome member_core_chat_kick(const MemberActor *actor, const char *login,
                                    MemberChatKick *out) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    memset(out, 0, sizeof(*out));
    MemberOutcome result = moderation_operator(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (!login) {
        return MEMBER_CORE_INVALID;
    }
    size_t length = member_login_length(login);
    if (!length) {
        return MEMBER_CORE_NOT_FOUND;
    }
    uint32_t total = members_count();
    if (total > MEMBER_MAX) {
        return MEMBER_CORE_STORAGE;
    }
    /* The existing name index also reserves retired names. Confirm the
     * allocated row before authorizing or recording a removal order. */
    uint32_t target = members_find(login);
    const char *name = target && target <= total ? members_name(target) : NULL;
    result = member_account_health();
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (!target) {
        return MEMBER_CORE_NOT_FOUND;
    }
    if (!name || strcmp(name, login)) {
        return MEMBER_CORE_STORAGE;
    }
    result = moderation_target(actor, target);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (!moderation_chat_kick(target, actor->user)) {
        return MEMBER_CORE_MODERATION_UNCERTAIN;
    }
    out->user = target;
    memcpy(out->name, login, length + 1);
    return MEMBER_CORE_OK;
}

MemberOutcome member_core_chat_preferences(const MemberActor *actor, ChatPreferenceAction action,
                                           const char *login, ChatPreferences *out) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    memset(out, 0, sizeof(*out));
    MemberOutcome result = member_require_login(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (action < CHAT_PREF_QUERY || action > CHAT_PREF_UNMUTE) {
        return MEMBER_CORE_INVALID;
    }
    if (action == CHAT_PREF_MUTE || action == CHAT_PREF_UNMUTE) {
        if (!member_login_length(login)) {
            return MEMBER_CORE_INVALID;
        }
    } else if (login) {
        return MEMBER_CORE_INVALID;
    }
    if (action != CHAT_PREF_QUERY) {
        int ok = members_chat_update(actor->user, action, login);
        if (ok < 0) {
            return MEMBER_CORE_STORAGE;
        }
        if (!ok) {
            return MEMBER_CORE_INVALID;
        }
    }
    members_chat_preferences(actor->user, out);
    result = member_account_health();
    if (result != MEMBER_CORE_OK) {
        memset(out, 0, sizeof(*out));
    }
    return result;
}
