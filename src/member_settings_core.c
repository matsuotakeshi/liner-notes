#include "member_core_internal.h"
#include "member_settings_repository.h"
#include "ui_profile.h"
#include "app_limits.h"
#include <string.h>

/** A stale actor must be rejected before probing the settings repository. */
static MemberOutcome settings_authorize(const MemberActor *actor) {
    MemberOutcome result = member_require_login(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    return member_settings_repository_ready() ? MEMBER_CORE_OK : MEMBER_CORE_SETTINGS_STORAGE;
}

MemberOutcome member_core_ui_get(const MemberActor *actor, char out[32]) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    *out = 0;
    MemberOutcome result = settings_authorize(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (!member_settings_repository_ui_get(actor->user, out)) {
        return MEMBER_CORE_SETTINGS_STORAGE;
    }
    if (*out && !ui_profile_valid(out)) {
        *out = 0;
        return MEMBER_CORE_SETTINGS_STORAGE;
    }
    return MEMBER_CORE_OK;
}

MemberOutcome member_core_ui_save(const MemberActor *actor, const char *name) {
    MemberOutcome result = settings_authorize(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (!name || (*name && !ui_profile_valid(name))) {
        return MEMBER_CORE_INVALID;
    }
    return member_settings_repository_ui_save(actor->user, name) ? MEMBER_CORE_OK
                                                                 : MEMBER_CORE_SETTINGS_STORAGE;
}

MemberOutcome member_core_language_get(const MemberActor *actor, char out[LOCALE_TAG_SIZE]) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    *out = 0;
    MemberOutcome result = settings_authorize(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    return member_settings_repository_language_get(actor->user, out) ? MEMBER_CORE_OK
                                                                     : MEMBER_CORE_SETTINGS_STORAGE;
}

MemberOutcome member_core_language_save(const MemberActor *actor, const char *tag) {
    MemberOutcome result = settings_authorize(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (!locale_tag_valid(tag)) {
        return MEMBER_CORE_INVALID;
    }
    return member_settings_repository_language_save(actor->user, tag)
               ? MEMBER_CORE_OK
               : MEMBER_CORE_SETTINGS_STORAGE;
}

MemberOutcome member_core_theme_get(const MemberActor *actor, DisplayTheme *out) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    *out = DISPLAY_THEME_UNSET;
    MemberOutcome result = settings_authorize(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    return member_settings_repository_theme_get(actor->user, out) ? MEMBER_CORE_OK
                                                                  : MEMBER_CORE_SETTINGS_STORAGE;
}

MemberOutcome member_core_theme_save(const MemberActor *actor, DisplayTheme theme) {
    MemberOutcome result = settings_authorize(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (theme != DISPLAY_THEME_UNSET && !display_theme_valid(theme)) {
        return MEMBER_CORE_INVALID;
    }
    return member_settings_repository_theme_save(actor->user, theme) ? MEMBER_CORE_OK
                                                                     : MEMBER_CORE_SETTINGS_STORAGE;
}

MemberOutcome member_core_charset_get(const MemberActor *actor, TerminalEncoding *out) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    *out = CHARSET_UNSET;
    MemberOutcome result = settings_authorize(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    return member_settings_repository_charset_get(actor->user, out) ? MEMBER_CORE_OK
                                                                    : MEMBER_CORE_SETTINGS_STORAGE;
}

MemberOutcome member_core_charset_save(const MemberActor *actor, TerminalEncoding encoding) {
    MemberOutcome result = settings_authorize(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (encoding != CHARSET_UNSET && !terminal_encoding_valid(encoding)) {
        return MEMBER_CORE_INVALID;
    }
    return member_settings_repository_charset_save(actor->user, encoding)
               ? MEMBER_CORE_OK
               : MEMBER_CORE_SETTINGS_STORAGE;
}

MemberOutcome member_core_login_display(const MemberActor *actor, MemberLoginDisplay *out) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    *out = (MemberLoginDisplay){.theme = DISPLAY_THEME_UNSET, .charset = CHARSET_UNSET};
    MemberOutcome result = member_core_ui_get(actor, out->ui);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (member_core_language_get(actor, out->language) != MEMBER_CORE_OK) {
        out->language[0] = 0;
    }
    if (member_core_theme_get(actor, &out->theme) != MEMBER_CORE_OK) {
        out->theme = DISPLAY_THEME_UNSET;
    }
    if (member_core_charset_get(actor, &out->charset) != MEMBER_CORE_OK) {
        out->charset = CHARSET_UNSET;
    }
    return MEMBER_CORE_OK;
}

MemberOutcome member_core_menu_get(const MemberActor *actor, MemberMenuMode *out) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    *out = 0;
    MemberOutcome result = settings_authorize(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    unsigned mode = 0;
    if (!member_settings_repository_menu_get(actor->user, &mode) || mode > MEMBER_MENU_EXPERT) {
        return MEMBER_CORE_SETTINGS_STORAGE;
    }
    *out = (MemberMenuMode)mode;
    return MEMBER_CORE_OK;
}

MemberOutcome member_core_menu_save(const MemberActor *actor, MemberMenuMode mode) {
    MemberOutcome result = settings_authorize(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (mode < MEMBER_MENU_BEGINNER || mode > MEMBER_MENU_EXPERT) {
        return MEMBER_CORE_INVALID;
    }
    return member_settings_repository_menu_save(actor->user, (unsigned)mode)
               ? MEMBER_CORE_OK
               : MEMBER_CORE_SETTINGS_STORAGE;
}
static int valid_file_scope(const char *scope) {
    enum { MAX_PATH_BYTES = 48 };
    for (size_t i = 0; scope[i]; i++) {
        unsigned char c = (unsigned char)scope[i];
        if (i == MAX_PATH_BYTES || c < 32 || c == 127 || c == '|') {
            return 0;
        }
    }
    return 1;
}

static int valid_board_scope(const char *scope) {
    if (*scope < '1' || *scope > '9') {
        return 0;
    }
    uint32_t board = 0;
    while (*scope >= '0' && *scope <= '9') {
        board = board * 10 + (unsigned)(*scope - '0');
        if (board > CATALOG_MAX) {
            return 0;
        }
        scope++;
    }
    return *scope == ':' && (scope[1] == '0' || scope[1] == '2') && !scope[2];
}

/** Check only the stored cursor key. Content access is checked by the respective service. */
static int check_scope(MemberCheckKind kind, const char *scope) {
    if (kind < MEMBER_CHECK_ARTICLES || kind >= MEMBER_CHECK_KIND_COUNT || !scope) {
        return 0;
    }
    if (!*scope) {
        return 1;
    }
    switch (kind) {
    case MEMBER_CHECK_FILES:
        return valid_file_scope(scope);
    case MEMBER_CHECK_ARTICLES:
    case MEMBER_CHECK_VS:
        return valid_board_scope(scope);
    default:
        return 0;
    }
}

static MemberOutcome validate_timestamp(uint64_t stamp) {
    uint64_t now = 0;
    if (!member_settings_repository_now(&now) || now > INT64_MAX) {
        return MEMBER_CORE_SETTINGS_STORAGE;
    }
    return stamp > now ? MEMBER_CORE_INVALID : MEMBER_CORE_OK;
}

MemberOutcome member_core_check_begin(const MemberActor *actor, MemberCheckKind kind,
                                      const char *scope, MemberCheckWindow *out) {
    if (!out) {
        return MEMBER_CORE_INVALID;
    }
    memset(out, 0, sizeof(*out));
    MemberOutcome result = settings_authorize(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (!check_scope(kind, scope)) {
        return MEMBER_CORE_INVALID;
    }
    uint64_t since = 0;
    uint64_t until = 0;
    if (!member_settings_repository_check_get(actor->user, (unsigned)kind, scope, &since) ||
        since > INT64_MAX || !member_settings_repository_now(&until) || until > INT64_MAX) {
        return MEMBER_CORE_SETTINGS_STORAGE;
    }
    out->since = since;
    out->until = until;
    return MEMBER_CORE_OK;
}

MemberOutcome member_core_check_commit(const MemberActor *actor, MemberCheckKind kind,
                                       const char *scope, uint64_t until) {
    MemberOutcome result = settings_authorize(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (!check_scope(kind, scope) || until > INT64_MAX) {
        return MEMBER_CORE_INVALID;
    }
    result = validate_timestamp(until);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    return member_settings_repository_check_save(actor->user, (unsigned)kind, scope, until)
               ? MEMBER_CORE_OK
               : MEMBER_CORE_SETTINGS_STORAGE;
}

MemberOutcome member_core_sequencer_set(const MemberActor *actor, MemberCheckKind kind,
                                        uint64_t stamp) {
    MemberOutcome result = settings_authorize(actor);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    if (kind != MEMBER_CHECK_MMM && kind != MEMBER_CHECK_WANI && kind != MEMBER_CHECK_NET_COCK &&
        kind != MEMBER_CHECK_VS && kind != MEMBER_CHECK_WWIV_MENU &&
        kind != MEMBER_CHECK_WWIV_FILES && kind != MEMBER_CHECK_ERIKA_MODE) {
        return MEMBER_CORE_INVALID;
    }
    result = validate_timestamp(stamp);
    if (result != MEMBER_CORE_OK) {
        return result;
    }
    return member_settings_repository_sequencer_set(actor->user, (unsigned)kind, stamp)
               ? MEMBER_CORE_OK
               : MEMBER_CORE_SETTINGS_STORAGE;
}

MemberOutcome member_core_mmm_set(const MemberActor *actor, uint64_t stamp) {
    return member_core_sequencer_set(actor, MEMBER_CHECK_MMM, stamp);
}
