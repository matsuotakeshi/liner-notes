#include "member_core.h"
#include "application_repository.h"
#include "member_core_internal.h"
#include "members.h"
#include "moderation.h"
#include "extras.h"
#include "profile_store.h"
#include "catalog.h"
#include "app_limits.h"
#include <string.h>

/* Indices in the persistent profile field table (member_fields.c). */
enum {
    FIELD_HANDLE = 0,
    FIELD_BIO = 1,
    FIELD_CONTACT = 6,
    FIELD_BIRTHDAY = 8,
    FIELD_REAL_NAME = 9,
    FIELD_ADDRESS = 11
};

static MemberOutcome authorize_profile(const MemberActor *actor) {
    MemberOutcome result = member_require_login(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (extras_broken() || profile_store_broken()) {
        return MEMBER_CORE_EXTRAS_STORAGE;
    }
    return MEMBER_CORE_OK;
}

static MemberOutcome profile_write_result(int saved, MemberOutcome rejected) {
    if (saved == 1) {
        return MEMBER_CORE_OK;
    }
    return saved < 0 ? rejected : MEMBER_CORE_EXTRAS_STORAGE;
}

MemberOutcome member_core_profile_set(const MemberActor *actor, unsigned field, const char *text) {
    MemberOutcome result = authorize_profile(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (!text || field > PROFILE_BUFFER) {
        return MEMBER_CORE_PROFILE_TEXT;
    }
    if (members_rtbbs_policy && !moderation_admin(actor->user) &&
        (field == FIELD_BIRTHDAY || field == FIELD_ADDRESS)) {
        return MEMBER_CORE_PROFILE_ADMINISTRATOR;
    }
    int saved = profile_set(actor->user, field, text);
    return profile_write_result(saved, MEMBER_CORE_PROFILE_TEXT);
}

/* The line commands and search share byte limits and control-byte rules.
 * Stored field UTF-8 and multiline document rules are defined in member_fields.c. */
static int profile_line_valid(const char *text, size_t limit) {
    if (!text) {
        return 0;
    }
    for (size_t i = 0; text[i]; i++) {
        unsigned char byte = (unsigned char)text[i];
        if (i == limit || byte < 32 || byte == 127) {
            return 0;
        }
    }
    return 1;
}

MemberOutcome member_core_profile_line_set(const MemberActor *actor, unsigned field,
                                           const char *text) {
    if (field > FIELD_CONTACT || !profile_line_valid(text, field == FIELD_HANDLE ? 80 : 320)) {
        return MEMBER_CORE_PROFILE_TEXT;
    }
    MemberOutcome result = member_core_profile_set(actor, field, text);
    return result == MEMBER_CORE_PROFILE_TEXT ? MEMBER_CORE_EXTRAS_STORAGE : result;
}

MemberOutcome member_core_profile_visibility(const MemberActor *actor, unsigned field,
                                             unsigned mode) {
    MemberOutcome result = authorize_profile(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (field >= PROFILE_FIELDS || mode > 2 || (field == FIELD_HANDLE && mode != 1) ||
        (mode == 2 && field != FIELD_BIRTHDAY)) {
        return MEMBER_CORE_PROFILE_TEXT;
    }
    int saved = profile_visibility(actor->user, field, mode);
    return profile_write_result(saved, MEMBER_CORE_PROFILE_TEXT);
}

static MemberOutcome profile_health(void) {
    MemberOutcome health = member_account_health();
    if (health != MEMBER_CORE_OK) {
        return health;
    }
    if (extras_broken() || profile_store_broken()) {
        return MEMBER_CORE_EXTRAS_STORAGE;
    }
    return MEMBER_CORE_OK;
}

static int profile_copy(char *out, size_t size, const char *value) {
    if (!value) {
        return 0;
    }
    size_t n = 0;
    while (n < size && value[n]) {
        n++;
    }
    if (n == size) {
        return 0;
    }
    memcpy(out, value, n + 1);
    return 1;
}

const char *member_profile_value(const MemberProfile *profile, unsigned field) {
    if (!profile || field >= PROFILE_FIELDS) {
        return "";
    }
    if (field == FIELD_HANDLE) {
        return profile->handle;
    }
    return field == FIELD_BIO ? profile->bio : profile->fields[field - 2];
}

static int copy_profile_field(MemberProfile *out, unsigned field, const char *value) {
    if (field == FIELD_HANDLE) {
        return profile_copy(out->handle, sizeof(out->handle), value);
    }
    if (field == FIELD_BIO) {
        return profile_copy(out->bio, sizeof(out->bio), value);
    }
    return profile_copy(out->fields[field - 2], sizeof(out->fields[0]), value);
}

/** Only pending-application review may request all private fields. */
static MemberOutcome profile_snapshot(uint32_t target, uint32_t viewer, int review,
                                      MemberProfile *out) {
    MemberOutcome result = MEMBER_CORE_OK;
    const char *name = members_name(target);
    if (!profile_copy(out->name, sizeof(out->name), name)) {
        result = MEMBER_CORE_STORAGE;
    }
    for (unsigned field = 0; result == MEMBER_CORE_OK && field < PROFILE_FIELDS; field++) {
        char scratch[16];
        const char *value =
            review ? profile_value(target, field) : profile_visible(target, viewer, field, scratch);
        if (!copy_profile_field(out, field, value)) {
            result = MEMBER_CORE_EXTRAS_STORAGE;
        }
    }
    if (result == MEMBER_CORE_OK) {
        result = profile_health();
    }
    if (result != MEMBER_CORE_OK) {
        memset(out, 0, sizeof(*out));
    } else {
        out->user = target;
    }
    return result;
}

MemberOutcome member_core_profile_get(const MemberActor *actor, uint32_t target, const char *login,
                                      MemberProfile *out) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    memset(out, 0, sizeof(*out));
    MemberOutcome result = authorize_profile(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (login) {
        if (target || !member_login_length(login)) {
            return MEMBER_CORE_PROFILE_UNAVAILABLE;
        }
        target = members_find(login);
    } else if (!target) {
        target = actor->user;
    }
    if (!members_name(target) || moderation_suspended(target)) {
        return MEMBER_CORE_PROFILE_UNAVAILABLE;
    }
    return profile_snapshot(target, actor->user, 0, out);
}

static int has_sigop_assignment(uint32_t user) {
    for (uint32_t board = 1; board <= CATALOG_MAX; board++) {
        if (catalog_sigop(board, user)) {
            return 1;
        }
    }
    return 0;
}

/** Preserve error precedence: scope and range, then policy, then query text. */
static MemberOutcome validate_profile_query(uint32_t viewer, const MemberProfileQuery *query,
                                            size_t capacity) {
    if (!query || query->scope < MEMBER_PROFILE_ALL || query->scope > MEMBER_PROFILE_GROUP ||
        !query->limit || query->limit > capacity ||
        (query->scope == MEMBER_PROFILE_FIELD && query->field >= PROFILE_FIELDS) ||
        (query->scope == MEMBER_PROFILE_GROUP &&
         (!query->group || query->group > MEMBER_GROUP_LIMIT))) {
        return MEMBER_CORE_PROFILE_TEXT;
    }
    if (members_rtbbs_policy && !moderation_admin(viewer)) {
        if (query->scope == MEMBER_PROFILE_FIELD && query->field >= FIELD_REAL_NAME) {
            return MEMBER_CORE_PROFILE_SEARCH_DENIED;
        }
        if (query->scope == MEMBER_PROFILE_GROUP && !has_sigop_assignment(viewer)) {
            return MEMBER_CORE_PROFILE_SEARCH_DENIED;
        }
    }
    enum { QUERY_MAX_BYTES = 80 };
    if (!profile_line_valid(query->text, QUERY_MAX_BYTES) || !*query->text) {
        return MEMBER_CORE_PROFILE_TEXT;
    }
    return MEMBER_CORE_OK;
}

static int matches_profile(uint32_t id, const char *name, uint32_t viewer,
                           const MemberProfileQuery *query) {
    switch (query->scope) {
    case MEMBER_PROFILE_GROUP:
        return members_in_group(id, query->group);
    case MEMBER_PROFILE_FIELD:
        return profile_match(id, viewer, (int)query->field, query->text);
    case MEMBER_PROFILE_ALL:
        return !strcmp(query->text, "*") || strstr(name, query->text) ||
               profile_match(id, viewer, -1, query->text);
    default:
        return 0;
    }
}

/** Copy the name before the next store lookup can reuse borrowed memory. */
static int copy_profile_row(MemberProfileRow *row, uint32_t id, const char *name, uint32_t viewer) {
    if (!profile_copy(row->name, sizeof(row->name), name)) {
        return 0;
    }
    char scratch[16];
    const char *handle = profile_visible(id, viewer, FIELD_HANDLE, scratch);
    if (!profile_copy(row->handle, sizeof(row->handle), handle)) {
        return 0;
    }
    row->user = id;
    return 1;
}

MemberOutcome member_core_profile_search(const MemberActor *actor, const MemberProfileQuery *query,
                                         MemberProfilePage *out) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    memset(out, 0, sizeof(*out));
    MemberOutcome result = authorize_profile(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    result = validate_profile_query(actor->user, query, sizeof(out->rows) / sizeof(out->rows[0]));
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    uint32_t total = members_count();
    if (total > MEMBER_MAX) {
        return MEMBER_CORE_STORAGE;
    }
    /* Unlike directory_page, stop before inspecting the next candidate. */
    uint32_t id = query->start ? query->start : 1;
    for (; id <= total && out->count < query->limit; id++) {
        const char *name = members_name(id);
        if (!name || moderation_suspended(id) || !matches_profile(id, name, actor->user, query)) {
            continue;
        }
        if (!copy_profile_row(&out->rows[out->count], id, name, actor->user)) {
            memset(out, 0, sizeof(*out));
            return MEMBER_CORE_EXTRAS_STORAGE;
        }
        out->count++;
    }
    result = profile_health();
    if (result != MEMBER_CORE_OK) {
        memset(out, 0, sizeof(*out));
        return result;
    }
    out->next = id <= total ? id : 0;
    return MEMBER_CORE_OK;
}

MemberOutcome member_core_profile_admin_set(const MemberActor *actor, uint32_t target,
                                            unsigned field, const char *text) {
    MemberOutcome result = authorize_profile(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (!moderation_admin(actor->user) || !members_active(target) || field >= PROFILE_FIELDS ||
        !text) {
        return MEMBER_CORE_PROFILE_EDIT;
    }
    int saved = profile_admin_set(actor->user, target, field, text);
    return profile_write_result(saved, MEMBER_CORE_PROFILE_EDIT);
}

MemberOutcome member_core_application_get(const MemberActor *actor, uint32_t target,
                                          MemberApplication *out) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    memset(out, 0, sizeof(*out));
    MemberOutcome result = member_require_admin(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    result = profile_health();
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (!target || target > MEMBER_MAX || !members_pending(target)) {
        return MEMBER_CORE_APPLICATION_INVALID;
    }
    result = profile_snapshot(target, actor->user, 1, &out->profile);
    if (result == MEMBER_CORE_OK && !application_repository_load(target, &out->notes)) {
        result = MEMBER_CORE_SETTINGS_STORAGE;
    }
    if (result == MEMBER_CORE_OK) {
        result = profile_health();
    }
    if (result != MEMBER_CORE_OK) {
        memset(out, 0, sizeof(*out));
    }
    return result;
}

MemberOutcome member_core_application_set(const MemberActor *actor, uint32_t target,
                                          ApplicationNoteField field, const char *value) {
    MemberOutcome result = member_require_admin(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    result = profile_health();
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (!target || target > MEMBER_MAX || !members_pending(target) ||
        field < APPLICATION_FROM_BBS || field > APPLICATION_SYSOP_NOTE || !value) {
        return MEMBER_CORE_APPLICATION_INVALID;
    }
    size_t n = 0;
    while (n <= 320 && value[n]) {
        n++;
    }
    if (n > 320) {
        return MEMBER_CORE_APPLICATION_INVALID;
    }
    return application_repository_save(target, field, value) ? MEMBER_CORE_OK
                                                             : MEMBER_CORE_SETTINGS_STORAGE;
}

static int document_field(MemberDocument kind, unsigned *field, size_t *limit) {
    if (kind == MEMBER_DOCUMENT_BIO) {
        *field = FIELD_BIO;
        *limit = 8192;
        return 1;
    }
    if (kind == MEMBER_DOCUMENT_BUFFER) {
        *field = PROFILE_BUFFER;
        *limit = CONTENT_BODY;
        return 1;
    }
    return 0;
}

MemberOutcome member_core_document_get(const MemberActor *actor, MemberDocument kind, char *body,
                                       size_t capacity) {
    if (body && capacity) {
        memset(body, 0, capacity);
    }
    MemberOutcome result = authorize_profile(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    unsigned field;
    size_t limit;
    if (!body || !capacity || !document_field(kind, &field, &limit)) {
        return MEMBER_CORE_INVALID;
    }
    const char *value = profile_value(actor->user, field);
    result = profile_health();
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (!value) {
        return MEMBER_CORE_EXTRAS_STORAGE;
    }
    size_t length = 0;
    while (length <= limit && value[length]) {
        length++;
    }
    if (length > limit) {
        return MEMBER_CORE_EXTRAS_STORAGE;
    }
    if (length >= capacity) {
        return MEMBER_CORE_PROFILE_TEXT;
    }
    memcpy(body, value, length + 1);
    return MEMBER_CORE_OK;
}

MemberOutcome member_core_document_save(const MemberActor *actor, MemberDocument kind,
                                        const char *body) {
    MemberOutcome result = authorize_profile(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    unsigned field;
    size_t limit;
    if (!document_field(kind, &field, &limit)) {
        return MEMBER_CORE_INVALID;
    }
    if (!body) {
        return MEMBER_CORE_PROFILE_TEXT;
    }
    size_t n = 0;
    while (n <= limit && body[n]) {
        n++;
    }
    if (n > limit) {
        return MEMBER_CORE_PROFILE_TEXT;
    }
    int saved = profile_set(actor->user, field, body);
    result = profile_write_result(saved, MEMBER_CORE_PROFILE_TEXT);
    return result == MEMBER_CORE_OK ? profile_health() : result;
}
