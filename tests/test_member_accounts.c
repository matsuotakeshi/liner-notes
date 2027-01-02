/* Exercise the same account state immediately after creation and after journal replay. */
#include "members.h"
#include <assert.h>
#include <string.h>

static const char owner[] = "0123456789abcdefghij_klmnopqr-st";

static void register_accounts(void) {
    assert(members_count() == 0);
    assert(members_first_id(owner));
    assert(members_id_format("ln", 5));
    members_id_mode(1);
    members_registration(2);
    assert(!members_auth("ignored", "first-account", 1));
    assert(members_count() == 0);

    members_registration(0);
    assert(members_auth("ignored", "first-account", 1) == 1);
    members_id_mode(0);
    assert(members_auth("ln00003", "second-account", 1) == 2);
    assert(members_remove(2, 1, 3) == 1);
    assert(!members_auth("ln00003", "second-account", 1));

    members_id_mode(1);
    members_registration(1);
    assert(members_auth("ignored", "third-account", 1) == 3);
}

static void check_missing_account(uint32_t id) {
    assert(!members_name(id) && !members_active(id) && !members_deleted(id));
    assert(!members_pending(id) && !members_level(id) && !members_groups(id));
    assert(!members_approved(id));
    MemberAccess missing = members_access(id);
    assert(!missing.level);
    for (unsigned i = 0; i < 4; i++) {
        assert(!missing.groups[i]);
    }
    int language = -1, pager = -1;
    PreferenceRecord absent = {.language = -1, .columns = 132};
    assert(!members_read_preferences(id, &absent));
    assert(absent.language == -1 && absent.columns == 132);
    assert(!members_save_preferences(id, 1, 1));
    assert(!members_save_ui_preferences(id, 1, 0, 1, 132, 43, 9));
    static MemberDraft draft = {.board = 5, .revision = 81, .title = "untouched"};
    assert(!members_draft(id, &draft));
    assert(draft.board == 5 && draft.revision == 81 && !strcmp(draft.title, "untouched"));
    uint32_t unchanged = 77;
    assert(members_store_draft(id, &draft, 0, 0, &unchanged) == -1 && unchanged == 77);
    assert(!members_preferences(id, &language, &pager));
    assert(language == -1 && pager == -1);
    int editor = 1;
    unsigned columns = 1, rows = 1, aux = 1;
    members_ui_preferences(id, &editor, &columns, &rows, &aux);
    assert(!editor && !columns && !rows && !aux);
    int deny = 1;
    uint32_t revision = 1;
    members_mail_notify(id, &deny, &revision);
    assert(!deny && !revision);
    ChatPreferences chat;
    memset(&chat, 0xaa, sizeof(chat));
    members_chat_preferences(id, &chat);
    assert(!chat.deny && !chat.revision && !*chat.muted[0]);
}

static void check_accounts(void) {
    check_missing_account(0);
    check_missing_account(4);
    check_missing_account(UINT32_MAX);
    assert(members_count() == 3 && members_find("ignored") == 0);
    assert(strlen(owner) == 32 && members_find(owner) == 1);
    assert(!strcmp(members_name(1), owner));
    assert(members_level(1) == 2 && !members_pending(1));
    assert(members_auth(owner, "first-account", 0) == 1);
    assert(members_find("ln00003") == 2 && members_deleted(2));
    assert(members_deleted(2) == 3 && !members_active(2) && !members_pending(2));
    assert(!strcmp(members_name(2), "ln00003") && members_level(2) == 2);
    assert(members_active(3) && !members_deleted(3));
    assert(members_find("ln00004") == 3 && members_pending(3));
    assert(members_approved(1) && !members_approved(2) && !members_approved(3));
    assert(members_level(3) == 2 && members_groups(3) == 0);
    assert(members_access(2).level == 2 && members_access(3).level == 2);
    assert(!members_auth("ln00004", "third-account", 0));
}

/** IDs 1 and 2 are pending. Actor 160 is outside the first cache window. */
static void check_removals(int replay) {
    if (!replay) {
        assert(!members_remove(1, 160, 0));
        assert(!members_remove(3, 160, 5));
        assert(!members_remove(3, 161, 4));
        for (unsigned kind = 1; kind <= 4; kind++) {
            assert(!members_remove(kind <= 2 ? 3 : 5, 160, kind));
            assert(members_remove(kind, 160, kind) == 1);
            assert(!members_remove(kind, 160, kind));
            assert(!members_remove(6, kind, 4));
        }
        assert(members_remove(160, 160, 3) == 1);
    }
    for (unsigned id = 1; id <= 4; id++) {
        assert(!members_active(id) && members_deleted(id) == (int)id);
        assert(!members_approved(id));
    }
    assert(members_pending(5) && members_active(6));
    assert(!members_approved(5) && members_approved(6));
    assert(!members_active(160) && members_deleted(160) == 3);
    assert(!members_broken());
}

static void check_draft(uint32_t revision, const MemberDraft *expected) {
    static MemberDraft saved;
    memset(&saved, 0xaa, sizeof(saved));
    assert(members_draft(1, &saved) == (expected != NULL));
    assert(!members_broken() && saved.revision == revision);
    if (!expected) {
        assert(!saved.board && !saved.parent && !*saved.title && !*saved.body);
        return;
    }
    assert(saved.board == expected->board && saved.parent == expected->parent);
    assert(!strcmp(saved.title, expected->title) && !strcmp(saved.body, expected->body));
}

static void replace_draft(int resume) {
    static MemberDraft draft = {.board = 5, .parent = 3};
    uint32_t revision = 99;
    if (resume) {
        check_draft(2, NULL);
        assert(!members_store_draft(1, NULL, 2, 1, &revision) && revision == 99);
        /* A stale nonzero revision cannot replace the deletion marker. */
        assert(!members_store_draft(1, &draft, 1, 0, &revision) && revision == 99);
        check_draft(2, NULL);
        strcpy(draft.title, "short");
        assert(members_store_draft(1, &draft, 0, 0, &revision) == 1 && revision == 3);
        check_draft(3, &draft);
        return;
    }
    memset(draft.title, 't', 80);
    strcpy(draft.body, "reply\r\n");
    assert(members_store_draft(1, &draft, 0, 0, &revision) == 1 && revision == 1);
    assert(!members_store_draft(1, NULL, 0, 1, &revision) && revision == 1);
    /* Detect conflicts before validating the replacement. Neither outcome
     * may publish a new revision or alter the original draft. */
    static const MemberDraft invalid = {.title = "no board"};
    uint32_t unchanged = 77;
    assert(!members_store_draft(1, &invalid, 0, 0, &unchanged) && unchanged == 77);
    assert(members_store_draft(1, &invalid, 1, 0, &unchanged) == -1 && unchanged == 77);
    assert(!members_store_draft(1, &draft, 2, 0, &unchanged) && unchanged == 77);
    check_draft(1, &draft);
    assert(members_store_draft(1, NULL, 1, 1, &revision) == 1 && revision == 2);
    check_draft(2, NULL);
}

static void write_drafts(const char *target) {
    static MemberDraft draft = {.board = 7, .title = "T"};
    uint32_t revision = 0;
    const size_t lengths[] = {1024, 1025, CONTENT_BODY};
    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
        memset(draft.body, 'b', lengths[i] - 2);
        strcpy(draft.body + lengths[i] - 2, "\r\n");
        assert(members_store_draft(1, &draft, revision, 0, &revision) == 1);
        assert(revision == i + 1);
        check_draft(revision, &draft);
    }
    assert(members_compact(target));
    assert(!members_compact(target));
    assert(!members_broken());
    assert(members_mark(1, 4096, 1));
}

/* Keep the target and the actor far apart in the account cache. */
static void check_rights_changes(int replay) {
    if (!replay) {
        assert(members_pending(1));
        static const uint32_t missing[] = {0, 161, UINT32_MAX};
        for (size_t i = 0; i < sizeof(missing) / sizeof(missing[0]); i++) {
            uint32_t id = missing[i];
            assert(!members_approve(1, id) && !members_approve(id, 160));
            assert(!members_rights(1, id, 5, 1) && !members_rights(id, 160, 5, 1));
            assert(!members_group_change(1, id, 99, 1));
            assert(!members_group_change(id, 160, 99, 1));
            assert(!members_group_move(id, 1, 100));
        }
        assert(!members_approve(160, 1));
        assert(members_approve(1, 160) == 1 && !members_approve(1, 160));
        assert(members_group_change(1, 160, 100, 1) == 1);
        assert(!members_rights(1, 160, -1, 1) && !members_rights(1, 160, 6, 1));
        assert(members_rights(1, 160, 4, 1) == 1);
        assert(members_rights(1, 160, 4, 1) == 2);
        assert(members_group_change(1, 160, 100, 1) == 2);
        assert(members_group_change(160, 160, 32, 1) == 1);
    }
    assert(!members_pending(1) && members_level(1) == 4 && members_groups(1) == 1);
    assert(members_in_group(1, 100) && !members_in_group(1, 99));
    assert(members_level(160) == 2 && members_groups(160) == UINT32_C(0x80000000));
    assert(!members_in_group(160, 100));
}

static void write_groups(const char *target) {
    const unsigned groups[] = {1, 32, 33, 64, 65, 96, 97, 100};
    assert(!members_group_change(1, 2, 0, 1));
    assert(!members_group_change(1, 2, 101, 1));
    assert(!members_group_change(3, 2, 1, 1));
    assert(!members_group_change(1, 3, 1, 1));
    for (size_t i = 0; i < sizeof(groups) / sizeof(groups[0]); i++) {
        assert(members_group_change(1, 2, groups[i], 1) == 1);
        assert(members_group_change(1, 2, groups[i], 1) == 2);
        assert(members_in_group(1, groups[i]));
    }
    assert(members_group_change(1, 2, 64, 0) == 1);
    assert(members_group_change(1, 2, 64, 0) == 2);
    assert(!members_in_group(1, 64));
    assert(members_rights(1, 2, 3, 2) == 1);
    assert(members_rights(1, 2, 3, 2) == 2);
    MemberAccess access = members_access(1);
    assert(access.level == 3);
    for (unsigned i = 0; i < 4; i++) {
        assert(access.groups[i] == members_group_word(1, i));
    }
    assert(members_group_word(1, 0) == 2);
    assert(members_group_word(1, 1) == 1);
    assert(members_group_word(1, 2) == UINT32_C(0x80000001));
    assert(members_group_word(1, 3) == 9);
    assert(members_group_word(1, 4) == 0);
    assert(members_group_word(3, 0) == 0);
    assert(members_compact(target));
}

static void check_key_list(const char *path, int valid) {
    const char proof[] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    members_keys_path(path);
#ifdef _WIN32
    /* The Windows backend always declines member keys. */
    valid = 0;
#endif
    assert(members_key_auth("owner", proof) == valid);
    assert(!members_key_auth("other", proof));
    assert(members_pending(3) && members_deleted(4) && members_find("retired") == 4);
    assert(!members_key_auth("retired", proof));
    assert(!members_key_auth("missing", proof));
    assert(!members_key_auth("Owner", proof));
    assert(!members_key_auth("waiting", proof));
    assert(!members_key_auth("owner", NULL));
    assert(!members_key_auth("owner", proof + 1));
    char changed[66];
    strcpy(changed, proof);
    changed[63] = 'F';
    assert(!members_key_auth("owner", changed));
    strcpy(changed, proof);
    strcat(changed, "0");
    assert(!members_key_auth("owner", changed));
}

static void move_groups(const char *target) {
    assert(!members_group_move(3, 32, 33));
    assert(!members_group_move(2, 0, 33));
    assert(!members_group_move(2, 32, 101));
    assert(!members_group_move(2, 32, 32));
    const unsigned path[] = {32, 33, 64, 100, 1};
    for (size_t i = 1; i < sizeof(path) / sizeof(path[0]); i++) {
        assert(members_group_move(2, path[i - 1], path[i]) == 1);
        for (uint32_t user = 1; user <= 2; user++) {
            assert(!members_in_group(user, path[i - 1]));
            assert(members_in_group(user, path[i]));
        }
    }
    assert(members_compact(target));
}

static void password_changes(int replay) {
    char replacement[129];
    memset(replacement, 'm', sizeof(replacement) - 1);
    replacement[sizeof(replacement) - 1] = 0;
    /* One byte beyond the valid replacement must never be treated as its prefix. */
    char longer[130];
    memset(longer, 'm', sizeof(longer) - 1);
    longer[sizeof(longer) - 1] = 0;
    if (!replay) {
        assert(!members_auth("too-long", longer, 1));
        assert(!members_auth("too-short", "1234567", 1));
        assert(members_count() == 3);
        assert(!members_password(1, "first-account", longer));
        assert(!members_reset_password(1, 3, longer));
        assert(!members_password(1, "first-account", "first-account"));
        assert(!members_password(1, "first-account", "short"));
        assert(!members_password(1, "different", "changed1"));
        assert(members_password(1, "first-account", "changed1") == 1);
        assert(members_auth(owner, "changed1", 0) == 1);
        assert(members_reset_password(1, 2, replacement) == -1);
        assert(members_reset_password(1, 3, "short") == 0);
        assert(members_reset_password(1, 3, replacement) == 1);
    }
    assert(!members_auth(owner, "changed1", 0));
    assert(!members_auth(owner, longer, 0));
    assert(!members_password(1, longer, "changed1"));
    assert(members_auth(owner, replacement, 0) == 1);
    assert(!members_broken());
}

static void check_seen_pages(int replay) {
    assert(members_count() == 2);
    assert(members_find("owner") == 1 && members_find("other") == 2);
    assert(!members_find("unknown"));
    const uint32_t articles[] = {1, 7, 8, 4095, 4096, 4097, 8192, 12287, CONTENT_ID_MAX};
    size_t count = sizeof(articles) / sizeof(articles[0]);
    assert(!members_seen(1, 0) && !members_mark(1, 0, 1));
    assert(!members_seen(3, 8) && !members_mark(3, 8, 1));
    assert(!members_seen(0, 1) && !members_mark(0, 1, 1));
    assert(!members_seen(UINT32_MAX, 1) && !members_mark(UINT32_MAX, 1, 1));
    assert(!members_seen(1, CONTENT_ID_MAX + 1) && !members_mark(1, CONTENT_ID_MAX + 1, 1));
    assert(!members_seen(1, UINT32_MAX) && !members_mark(1, UINT32_MAX, 1));
    if (!replay) {
        for (size_t i = count; i > 0; i--) {
            assert(!members_seen(1, articles[i - 1]));
            assert(members_mark(1, articles[i - 1], 1));
            assert(members_mark(1, articles[i - 1], 1));
        }
        assert(members_mark(2, 4096, 1));
        assert(members_mark(1, 4096, 0));
        assert(members_mark(1, 4096, 0));
    }
    for (size_t i = 0; i < count; i++) {
        assert(members_seen(1, articles[i]) == (articles[i] != 4096));
        assert(members_seen(2, articles[i]) == (articles[i] == 4096));
    }
    assert(!members_seen(1, CONTENT_ID_MAX - 1));
    assert(!members_broken());
}

static void check_preferences(int create, const char *snapshot) {
    int language = -1, pager = -1, editor = -1;
    unsigned columns = 0, rows = 0, aux = 0;
    if (create) {
        assert(!members_preferences(1, &language, &pager));
        assert(members_save_ui_preferences(1, 1, 0, 1, 132, 43, 9));
        assert(members_save_preferences(1, 0, 1));
    }
    /* Legacy changes retain the full settings. Neither repeated form writes a row. */
    assert(members_save_preferences(1, 0, 1));
    assert(members_save_ui_preferences(1, 0, 1, 1, 132, 43, 9));
    assert(!members_save_ui_preferences(1, 1, 0, 1, 132, 43, 16));
    assert(members_preferences(1, &language, &pager));
    members_ui_preferences(1, &editor, &columns, &rows, &aux);
    assert(!language && pager && editor && columns == 132 && rows == 43 && aux == 9);
    PreferenceRecord value;
    assert(members_read_preferences(1, &value));
    assert(value.language == language && value.pager == pager && value.editor == editor);
    assert(value.columns == columns && value.rows == rows && value.aux == aux);
    if (snapshot) {
        assert(members_compact(snapshot));
    }
}

/* Both journals reserve the same names under different IDs. Reuse one caller buffer. */
static void check_name_index(const char *first, const char *second) {
    char name[33];
    for (unsigned pass = 0; pass < 4; pass++) {
        assert(members_count() == 2);
        strcpy(name, "owner");
        assert(members_find(name) == (pass % 2 ? 2U : 1U));
        strcpy(name, "unknown");
        assert(!members_find(name));
        strcpy(name, "other");
        assert(members_find(name) == (pass % 2 ? 1U : 2U));
        members_close();
        assert(!members_find(name));
        assert(members_open(pass % 2 ? first : second));
    }
}

static void check_failed_replay(const char *path) {
    assert(!members_open(path));
    assert(!members_enabled());
    assert(!members_find("partial"));
    assert(!members_count());
    /* The offline client closes even when opening failed. */
    members_close();
    assert(!members_enabled() && !members_count());
}

int main(int argc, char **argv) {
    if (argc == 3 && !strcmp(argv[2], "reject")) {
        check_failed_replay(argv[1]);
        return 0;
    }
    assert((argc == 3 || argc == 4) && members_open(argv[1]));
    if (argc == 4 && (!strcmp(argv[2], "keys") || !strcmp(argv[2], "invalid-keys"))) {
        check_key_list(argv[3], !strcmp(argv[2], "keys"));
    } else if (argc == 4 && !strcmp(argv[2], "names")) {
        check_name_index(argv[1], argv[3]);
    } else if (argc == 4 && !strcmp(argv[2], "preferences")) {
        check_preferences(1, argv[3]);
    } else if (argc == 3 && !strcmp(argv[2], "verify-preferences")) {
        check_preferences(0, NULL);
    } else if (argc == 4 && !strcmp(argv[2], "move")) {
        move_groups(argv[3]);
    } else if (argc == 4 && !strcmp(argv[2], "groups")) {
        write_groups(argv[3]);
    } else if (argc == 4) {
        assert(!strcmp(argv[2], "drafts"));
        write_drafts(argv[3]);
    } else if (!strcmp(argv[2], "rights") || !strcmp(argv[2], "verify-rights")) {
        check_rights_changes(!strcmp(argv[2], "verify-rights"));
    } else if (!strcmp(argv[2], "change") || !strcmp(argv[2], "verify-change")) {
        password_changes(!strcmp(argv[2], "verify-change"));
    } else if (!strcmp(argv[2], "remove") || !strcmp(argv[2], "removed")) {
        check_removals(!strcmp(argv[2], "removed"));
    } else if (!strcmp(argv[2], "erase") || !strcmp(argv[2], "replace")) {
        replace_draft(!strcmp(argv[2], "replace"));
    } else if (!strcmp(argv[2], "mark") || !strcmp(argv[2], "seen")) {
        check_seen_pages(!strcmp(argv[2], "seen"));
    } else if (!strcmp(argv[2], "create")) {
        register_accounts();
        check_accounts();
    } else {
        assert(!strcmp(argv[2], "replay"));
        check_accounts();
        assert(members_approve(3, 1) == 1);
        assert(members_approved(3));
        assert(members_auth("ln00004", "third-account", 0) == 3);
    }
    members_close();
    return 0;
}
