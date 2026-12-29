/* Link the worker repositories against an isolated SQLite connection. */
#include "member_core.h"
#include "member_settings_repository.h"
#include "mmm_notes_repository.h"
#include "ui_profile.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "board_feature_fixture.inc"

static void sql(const char *text) {
    assert(sqlite3_exec(features_db, text, NULL, NULL, NULL) == SQLITE_OK);
}

static void unique_board_names(void) {
    char label[MMM_LABEL_MAX + 1];
    uint32_t board;
    assert(mmm_notes_label_get(2, label) && !*label);
    assert(mmm_notes_label_save(2, "audio") == 1);
    assert(mmm_notes_label_save(3, "retro") == 1);
    assert(mmm_notes_label_save(3, "audio") == -1);
    assert(mmm_notes_label_get(3, label) && !strcmp(label, "retro"));
    assert(mmm_notes_label_lookup("audio", &board) && board == 2);
    assert(mmm_notes_label_save(2, "") == 1);
    assert(mmm_notes_label_lookup("audio", &board) && !board);
}

static void signature_round_trip(void) {
    MmmSignature signature = {.body = "Tester\r\n", .automatic = 1}, loaded;
    assert(mmm_signature_store(1, &signature));
    assert(mmm_signature_load(1, &loaded) && loaded.automatic &&
           !strcmp(loaded.body, signature.body));
    assert(mmm_signature_load(2, &loaded) && !loaded.automatic && !*loaded.body);
    assert(mmm_signature_store(1, &loaded));
    assert(mmm_signature_load(1, &loaded) && !*loaded.body);
}

static void mmm_names_and_order(void) {
    sql(MMM_NOTES_SCHEMA);
    unique_board_names();

    uint32_t boards[MMM_SCAN_MAX];
    unsigned count = 99;
    const uint32_t preferred[] = {8, 3, 6}, duplicate[] = {2, 2};
    MmmScanTargets rules = {
        .count = 2,
        .targets = {{.label = "a*", .mode = MMM_SCAN_FALLBACK}, {.board = 9, .exclude = 1}}};
    assert(mmm_notes_scanlist_replace(1, preferred, 3, &rules));
    assert(!mmm_notes_scanlist_replace(1, duplicate, 2, NULL));
    assert(mmm_notes_scanlist_load(1, boards, &count) && count == 3 &&
           !memcmp(boards, preferred, sizeof(preferred)));
    assert(mmm_notes_scanlist_load(2, boards, &count) && !count);
    assert(flat_scanlist_replace(FLAT_SCAN_BIG_MODEL, 1, preferred, 3));
    assert(!flat_scanlist_replace(FLAT_SCAN_BIG_MODEL, 1, duplicate, 2));
    assert(flat_scanlist_load(FLAT_SCAN_BIG_MODEL, 1, boards, &count) && count == 3 &&
           !memcmp(boards, preferred, sizeof(preferred)));
    assert(flat_scanlist_load(FLAT_SCAN_BIG_MODEL, 2, boards, &count) && !count);
    assert(flat_scanlist_load(FLAT_SCAN_WWIV, 1, boards, &count) && !count);
    assert(flat_scanlist_replace(FLAT_SCAN_WWIV, 1, preferred + 1, 1));
    assert(flat_scanlist_load(FLAT_SCAN_WWIV, 1, boards, &count) && count == 1 &&
           boards[0] == preferred[1]);
    assert(flat_scanlist_load(FLAT_SCAN_ERIKA, 1, boards, &count) && !count);
    assert(flat_scanlist_replace(FLAT_SCAN_ERIKA, 1, preferred, 1));
    assert(flat_scanlist_load(FLAT_SCAN_ERIKA, 1, boards, &count) && count == 1 &&
           boards[0] == preferred[0]);
    assert(flat_scanlist_load(FLAT_SCAN_WWIV, 1, boards, &count) && count == 1 &&
           boards[0] == preferred[1]);
    assert(flat_scanlist_load(FLAT_SCAN_BIG_MODEL, 1, boards, &count) && count == 3);

    sql("PRAGMA query_only=ON");
    assert(!mmm_notes_scanlist_replace(1, NULL, 0, NULL));
    assert(mmm_notes_scanlist_load(1, boards, &count) && count == 3);
    sql("PRAGMA query_only=OFF");
    MmmScanTargets restored;
    assert(mmm_notes_scan_rules_load(1, &restored) && restored.count == 2);
    assert(!strcmp(restored.targets[0].label, "a*") &&
           restored.targets[0].mode == MMM_SCAN_FALLBACK);
    assert(restored.targets[1].board == 9 && restored.targets[1].exclude);
    assert(mmm_notes_scan_rules_load(2, &restored) && !restored.count);
    /* A late rule failure must undo the new board order and the first rule
     * without rolling back other writes by the caller. */
    sql("CREATE TEMP TRIGGER reject_second BEFORE INSERT ON mmm_scan_rules "
        "WHEN NEW.position=2 BEGIN SELECT RAISE(ABORT,'second rule'); END");
    sql("BEGIN");
    assert(flat_scanlist_replace(FLAT_SCAN_WWIV, 2, preferred, 3));
    rules.targets[0].label[0] = 'b';
    assert(!mmm_notes_scanlist_replace(1, preferred + 1, 2, &rules));
    assert(!sqlite3_get_autocommit(features_db));
    sql("COMMIT");
    sql("DROP TRIGGER reject_second");
    assert(mmm_notes_scanlist_load(1, boards, &count) && count == 3 &&
           !memcmp(boards, preferred, sizeof(preferred)));
    assert(mmm_notes_scan_rules_load(1, &restored) && restored.count == 2);
    assert(!strcmp(restored.targets[0].label, "a*") && restored.targets[1].board == 9);
    assert(flat_scanlist_load(FLAT_SCAN_WWIV, 2, boards, &count) && count == 3 &&
           !memcmp(boards, preferred, sizeof(preferred)));
    sql("BEGIN");
    assert(flat_scanlist_replace(FLAT_SCAN_ERIKA, 1, preferred + 1, 1));
    assert(!flat_scanlist_replace(FLAT_SCAN_WWIV, 2, duplicate, 2));
    assert(flat_scanlist_load(FLAT_SCAN_ERIKA, 1, boards, &count) && count == 1 &&
           boards[0] == preferred[1]);
    sql("ROLLBACK");
    assert(flat_scanlist_load(FLAT_SCAN_ERIKA, 1, boards, &count) && count == 1 &&
           boards[0] == preferred[0]);
    puts("PASS: late MMM rule failure and flat scanlist rollback preserve the caller transaction");
    assert(mmm_notes_scanlist_replace(1, NULL, 0, NULL));
    assert(mmm_notes_scan_rules_load(1, &restored) && !restored.count);
    signature_round_trip();
    assert(mmm_notes_scanlist_load(1, boards, &count) && !count);
    assert(flat_scanlist_load(FLAT_SCAN_BIG_MODEL, 1, boards, &count) && count == 3);
    assert(flat_scanlist_replace(FLAT_SCAN_BIG_MODEL, 1, NULL, 0));
    assert(flat_scanlist_load(FLAT_SCAN_BIG_MODEL, 1, boards, &count) && !count);
    puts("PASS: unique MMM aliases, isolated MMM/BIG-Model scan order, atomic rollback and reset");
}

static void scan_order_and_rule_delete(void) {
    uint32_t order[MMM_SCAN_MAX], loaded[MMM_SCAN_MAX];
    MmmScanTargets rules = {.count = MMM_SCAN_MAX}, restored;
    unsigned count;
    for (unsigned i = 0; i < MMM_SCAN_MAX; i++) {
        order[i] = MMM_SCAN_MAX - i;
        rules.targets[i].board = order[i];
        rules.targets[i].mode = MMM_SCAN_INDEX;
    }
    assert(mmm_notes_scanlist_replace(3, order, MMM_SCAN_MAX, &rules));
    sql("CREATE TEMP TRIGGER reject_clear BEFORE DELETE ON mmm_scan_rules "
        "WHEN OLD.user=3 BEGIN SELECT RAISE(ABORT,'clear'); END");
    sql("BEGIN");
    assert(flat_scanlist_replace(FLAT_SCAN_ERIKA, 3, order, MMM_SCAN_MAX));
    assert(!mmm_notes_scanlist_replace(3, NULL, 0, NULL));
    assert(!sqlite3_get_autocommit(features_db));
    sql("COMMIT");
    sql("DROP TRIGGER reject_clear");
    assert(mmm_notes_scanlist_load(3, loaded, &count) && count == MMM_SCAN_MAX &&
           !memcmp(loaded, order, sizeof(order)));
    assert(mmm_notes_scan_rules_load(3, &restored) && restored.count == MMM_SCAN_MAX);
    for (unsigned i = 0; i < restored.count; i++) {
        assert(restored.targets[i].board == order[i] && restored.targets[i].mode == MMM_SCAN_INDEX);
    }
    assert(mmm_notes_scanlist_replace(3, NULL, 0, NULL));
    assert(mmm_notes_scanlist_load(3, loaded, &count) && !count);
    assert(mmm_notes_scan_rules_load(3, &restored) && !restored.count);
    assert(flat_scanlist_load(FLAT_SCAN_ERIKA, 3, loaded, &count) && count == MMM_SCAN_MAX &&
           !memcmp(loaded, order, sizeof(order)));
    assert(sqlite3_next_stmt(features_db, NULL) == NULL);
}

static void check_scan_owners(void) {
    const uint32_t owner = UINT32_MAX, other = 4;
    uint32_t order[MMM_SCAN_MAX], loaded[MMM_SCAN_MAX];
    MmmScanTargets rules = {.count = MMM_SCAN_MAX}, restored;
    unsigned count;
    for (unsigned i = 0; i < MMM_SCAN_MAX; i++) {
        order[i] = i + 1;
        if (i % 2 == 0) {
            rules.targets[i].board = order[i];
            rules.targets[i].mode = MMM_SCAN_INDEX;
        } else {
            strcpy(rules.targets[i].label, "retro*");
            rules.targets[i].exclude = 1;
        }
    }
    sql("BEGIN");
    assert(mmm_notes_scanlist_replace(owner, order, MMM_SCAN_MAX, &rules));
    assert(flat_scanlist_replace(FLAT_SCAN_WWIV, owner, order, MMM_SCAN_MAX));
    assert(mmm_notes_scanlist_replace(other, order + 1, 1, NULL));
    assert(flat_scanlist_replace(FLAT_SCAN_WWIV, other, order + 1, 1));

    /* Reject the last rule after all the new board positions were inserted. */
    sql("CREATE TEMP TRIGGER reject_last BEFORE INSERT ON mmm_scan_rules "
        "WHEN NEW.position=64 BEGIN SELECT RAISE(ABORT,'last rule'); END");
    assert(!mmm_notes_scanlist_replace(owner, order + 2, 1, &rules));
    assert(mmm_notes_scanlist_load(owner, loaded, &count) && count == MMM_SCAN_MAX &&
           !memcmp(loaded, order, sizeof(order)));
    assert(mmm_notes_scan_rules_load(owner, &restored) && restored.count == MMM_SCAN_MAX);
    for (unsigned i = 0; i < restored.count; i++) {
        const MmmBoardTarget *row = &restored.targets[i];
        if (i % 2 == 0) {
            assert(row->board == order[i] && !*row->label && !row->exclude);
            assert(row->mode == MMM_SCAN_INDEX);
        } else {
            assert(!row->board && !strcmp(row->label, "retro*") && row->exclude);
            assert(row->mode == MMM_SCAN_NEW);
        }
    }
    assert(flat_scanlist_load(FLAT_SCAN_WWIV, owner, loaded, &count) && count == MMM_SCAN_MAX &&
           !memcmp(loaded, order, sizeof(order)));
    assert(mmm_notes_scanlist_load(other, loaded, &count) && count == 1 && loaded[0] == 2);
    assert(mmm_notes_scan_rules_load(other, &restored) && !restored.count);
    assert(flat_scanlist_load(FLAT_SCAN_WWIV, other, loaded, &count) && count == 1 &&
           loaded[0] == 2);
    assert(sqlite3_next_stmt(features_db, NULL) == NULL);
    sql("ROLLBACK");
    puts("PASS: separate scan owners, alternating pattern and board rules, last rule rollback");
}

static void check_note_text(void) {
    MmmSignature signature = {.body = "first", .automatic = 1}, loaded;
    char label[MMM_LABEL_MAX + 1] = "old";
    sql("BEGIN");
    assert(mmm_signature_store(1, &signature));
    sql("UPDATE mmm_signatures SET body='x'||char(0)||'y' WHERE user=1");
    loaded = signature;
    assert(!mmm_signature_load(1, &loaded) && !*loaded.body && !loaded.automatic);
    assert(mmm_notes_label_save(4, "legacy") == 1);
    sql("UPDATE mmm_board_labels SET label='x'||char(0)||'y' WHERE board=4");
    assert(!mmm_notes_label_get(4, label) && !*label);
    assert(sqlite3_next_stmt(features_db, NULL) == NULL);
    sql("ROLLBACK");
    assert(mmm_notes_label_get(4, label) && !*label);
    puts("PASS: malformed signature and alias leave no stale text");
}

static void malformed_display_settings(void) {
    char profile[32] = "mmm";
    char tag[LOCALE_TAG_SIZE] = "ja";
    unsigned mode = 2;
    assert(!member_settings_repository_menu_get(0, &mode) && !mode);
    assert(!member_settings_repository_ui_get(0, profile) && !*profile);
    assert(!member_settings_repository_language_get(0, tag) && !*tag);
    sql("BEGIN");
    sql("INSERT INTO menu_preferences VALUES(2,3)");
    assert(!member_settings_repository_menu_get(2, &mode) && !mode);
    sql("INSERT INTO ui_preferences VALUES(2,'de-AT')");
    sql("INSERT INTO display_languages VALUES(2,'rtbbs1')");
    assert(!member_settings_repository_ui_get(2, profile) && !*profile);
    assert(!member_settings_repository_language_get(2, tag) && !*tag);
    sql("UPDATE ui_preferences SET profile='mmm'||char(0)||'x' WHERE user=2");
    sql("UPDATE display_languages SET tag='ja'||char(0)||'x' WHERE user=2");
    strcpy(profile, "rtbbs");
    strcpy(tag, "en");
    assert(!member_settings_repository_ui_get(2, profile) && !*profile);
    assert(!member_settings_repository_language_get(2, tag) && !*tag);
    assert(sqlite3_next_stmt(features_db, NULL) == NULL);
    sql("ROLLBACK");
    assert(member_settings_repository_menu_get(2, &mode) && mode == 1);
    assert(member_settings_repository_ui_get(2, profile) && !*profile);
    assert(member_settings_repository_language_get(2, tag) && !*tag);
}

static void check_member_keys(void) {
    const uint32_t owner = UINT32_MAX;
    const unsigned kind = MEMBER_CHECK_VS;
    const char *scope = "2:0";
    uint64_t stamp = 0;
    unsigned mode = 99;
    char profile[32];
    char language[LOCALE_TAG_SIZE];
    sql("BEGIN");
    assert(member_settings_repository_menu_save(owner, 0));
    sql("UPDATE menu_preferences SET value=2 WHERE id=4294967295");
    assert(member_settings_repository_menu_get(owner, &mode) && mode == 2);
    assert(member_settings_repository_menu_save(owner, 0));
    assert(member_settings_repository_ui_save(owner, "vs"));
    assert(member_settings_repository_language_save(owner, "ja"));
    assert(member_settings_repository_check_save(owner, kind, "", 700));
    assert(member_settings_repository_check_save(owner, kind, scope, 701));
    assert(member_settings_repository_check_save(1, kind, scope, 702));

    /* An explicit rewind must leave the board cursor and the other owner alone. */
    assert(member_settings_repository_sequencer_set(owner, kind, 50));
    assert(member_settings_repository_check_save(owner, kind, scope, 60));
    assert(member_settings_repository_check_get(owner, kind, "", &stamp) && stamp == 50);
    assert(member_settings_repository_check_get(owner, kind, scope, &stamp) && stamp == 701);
    assert(member_settings_repository_check_get(1, kind, scope, &stamp) && stamp == 702);
    assert(!member_settings_repository_check_save(owner, MEMBER_CHECK_MMM, scope, 10));
    assert(!member_settings_repository_check_get(owner, MEMBER_CHECK_MMM, scope, &stamp));
    assert(!stamp);
    assert(!member_settings_repository_sequencer_set(owner, MEMBER_CHECK_FILES, 10));
    assert(!member_settings_repository_sequencer_set(owner, kind, UINT64_MAX));

    sql("CREATE TRIGGER keep_ui BEFORE DELETE ON ui_preferences "
        "BEGIN SELECT RAISE(ABORT,'keep ui'); END");
    assert(!member_settings_repository_ui_save(owner, ""));
    assert(member_settings_repository_ui_get(owner, profile) && !strcmp(profile, "vs"));
    sql("DROP TRIGGER keep_ui");
    assert(member_settings_repository_ui_save(owner, ""));
    assert(member_settings_repository_ui_get(owner, profile) && !*profile);
    assert(!member_settings_repository_language_save(owner, ""));
    assert(member_settings_repository_language_get(owner, language) && !strcmp(language, "ja"));
    assert(member_settings_repository_menu_get(owner, &mode) && !mode);
    assert(member_settings_repository_menu_get(1, &mode) && mode == 1);
    assert(sqlite3_next_stmt(features_db, NULL) == NULL);
    sql("ROLLBACK");
    assert(member_settings_repository_check_get(owner, kind, scope, &stamp) && !stamp);
    assert(member_settings_repository_menu_get(owner, &mode) && mode == 1);
    puts("PASS: independent VS cursors, explicit rewind and member setting removal");
}

static void language_round_trip(char tag[LOCALE_TAG_SIZE]) {
    assert(member_settings_repository_language_get(1, tag) && !*tag);
    assert(member_settings_repository_language_save(1, "de-AT"));
    assert(!member_settings_repository_language_save(1, "de-at"));
    assert(!member_settings_repository_language_save(1, "../en"));
    assert(!member_settings_repository_language_save(0, "ja"));
    assert(member_settings_repository_language_get(1, tag) && !strcmp(tag, "de-AT"));
    assert(member_settings_repository_language_get(2, tag) && !*tag);
}

static void display_settings_round_trip(void) {
    sql(MEMBER_CHARSET_SCHEMA);
    TerminalEncoding encoding;
    assert(member_settings_repository_charset_get(1, &encoding) && encoding == CHARSET_UNSET);
    assert(member_settings_repository_charset_save(1, CHARSET_CP932));
    assert(member_settings_repository_charset_save(2, CHARSET_UTF8));
    assert(!member_settings_repository_charset_save(0, CHARSET_EUC_JP));
    assert(!member_settings_repository_charset_save(1, CHARSET_COUNT));
    assert(member_settings_repository_charset_get(1, &encoding) && encoding == CHARSET_CP932);
    assert(member_settings_repository_charset_get(2, &encoding) && encoding == CHARSET_UTF8);
    sql("PRAGMA query_only=ON");
    assert(!member_settings_repository_charset_save(1, CHARSET_UNSET));
    assert(member_settings_repository_charset_get(1, &encoding) && encoding == CHARSET_CP932);
    sql("PRAGMA query_only=OFF");
    assert(member_settings_repository_charset_save(1, CHARSET_UNSET));
    assert(member_settings_repository_charset_get(1, &encoding) && encoding == CHARSET_UNSET);

    sql(MEMBER_THEME_SCHEMA);
    DisplayTheme theme;
    assert(member_settings_repository_theme_get(1, &theme) && theme == DISPLAY_THEME_UNSET);
    assert(member_settings_repository_theme_save(1, DISPLAY_THEME_MONOCHROME));
    assert(member_settings_repository_theme_save(2, DISPLAY_THEME_DEFAULT));
    assert(!member_settings_repository_theme_save(0, DISPLAY_THEME_CONTRAST));
    assert(!member_settings_repository_theme_save(1, DISPLAY_THEME_COUNT));
    sql("PRAGMA query_only=ON");
    assert(!member_settings_repository_theme_save(1, DISPLAY_THEME_UNSET));
    assert(member_settings_repository_theme_get(1, &theme) && theme == DISPLAY_THEME_MONOCHROME);
    sql("PRAGMA query_only=OFF");
    assert(member_settings_repository_theme_save(1, DISPLAY_THEME_UNSET));
    assert(member_settings_repository_theme_get(1, &theme) && theme == DISPLAY_THEME_UNSET);
    assert(member_settings_repository_theme_get(2, &theme) && theme == DISPLAY_THEME_DEFAULT);

    /* Both values pass SQLite range checks but are not integers. */
    sql("BEGIN");
    sql("UPDATE display_themes SET theme=1.5 WHERE user=2");
    sql("UPDATE terminal_charsets SET encoding=0.5 WHERE user=2");
    assert(!member_settings_repository_theme_get(2, &theme) && theme == DISPLAY_THEME_UNSET);
    assert(!member_settings_repository_charset_get(2, &encoding) && encoding == CHARSET_UNSET);
    sql("ROLLBACK");
    assert(member_settings_repository_theme_get(2, &theme) && theme == DISPLAY_THEME_DEFAULT);
    assert(member_settings_repository_charset_get(2, &encoding) && encoding == CHARSET_UTF8);
    puts("PASS: malformed theme and charset rows are not missing preferences");
}

static void preferred_ui_rollback(void) {
    char profile[32];
    assert(member_settings_repository_ui_get(1, profile) && !*profile);
    assert(member_settings_repository_ui_save(1, "future-ui"));
    assert(member_settings_repository_ui_get(1, profile) && !strcmp(profile, "future-ui"));
    sql("BEGIN");
    assert(member_settings_repository_ui_save(1, "rtbbs"));
    sql("ROLLBACK");
    assert(member_settings_repository_ui_get(1, profile) && !strcmp(profile, "future-ui"));
    assert(!member_settings_repository_ui_save(1, "INVALID UI"));
    assert(!member_settings_repository_ui_save(0, "rtbbs"));
    assert(member_settings_repository_ui_save(1, ""));
    assert(member_settings_repository_ui_get(1, profile) && !*profile);
}

static void read_only_preferences(char tag[LOCALE_TAG_SIZE], unsigned mode, uint64_t stamp) {
    sql("PRAGMA query_only=ON");
    assert(!member_settings_repository_language_save(1, "ja"));
    assert(!member_settings_repository_ui_save(1, "mmm"));
    assert(!member_settings_repository_sequencer_set(1, 3, 30));
    assert(!member_settings_repository_check_save(1, 3, "", 700));
    assert(sqlite3_next_stmt(features_db, NULL) == NULL);
    assert(member_settings_repository_language_get(1, tag) && !strcmp(tag, "de-AT"));
    char saved_ui[32];
    assert(member_settings_repository_ui_get(1, saved_ui) && !*saved_ui);
    assert(member_settings_repository_check_get(1, 3, "", &stamp) && stamp == 50);
    assert(!member_settings_repository_menu_save(1, 0));
    assert(!member_settings_repository_check_save(1, 0, "2:0", 600));
    assert(member_settings_repository_menu_get(1, &mode) && mode == 2);
    assert(member_settings_repository_check_get(1, 0, "2:0", &stamp) && stamp == 200);
    sql("PRAGMA query_only=OFF");
}

static void reject_unreadable_preferences(void) {
    unsigned mode;
    uint64_t stamp;
    const char *bad[] = {"-1", "'broken'", "1.5", "NULL"};
    for (unsigned i = 0; i < 4; i++) {
        char command[256];
        snprintf(command, sizeof(command), "UPDATE menu_preferences SET value=%s", bad[i]);
        sql(command);
        mode = 99;
        assert(!member_settings_repository_menu_get(1, &mode) && !mode);
        if (i < 3) {
            snprintf(command, sizeof(command), "UPDATE news_scoped SET stamp=%s", bad[i]);
            sql(command);
            stamp = 99;
            assert(!member_settings_repository_check_get(1, 0, "2:0", &stamp) && !stamp);
        }
    }
    sql("DROP TABLE news;DROP TABLE menu_preferences");
    stamp = 99;
    assert(!member_settings_repository_check_get(1, 0, "", &stamp) && !stamp);
    mode = 99;
    assert(!member_settings_repository_menu_get(1, &mode) && !mode);
    features_broken = 1;
    assert(!member_settings_repository_ready());
    assert(!member_settings_repository_check_get(1, 0, "2:0", &stamp) && !stamp);
}

static void menu_and_checkpoints(char tag[LOCALE_TAG_SIZE]) {
    unsigned mode = 99;
    uint64_t stamp = 99;
    assert(member_settings_repository_menu_get(1, &mode) && mode == 1);
    assert(member_settings_repository_check_get(1, 0, "", &stamp) && !stamp);
    assert(member_settings_repository_check_get(1, 0, "2:0", &stamp) && !stamp);
    for (unsigned i = 0; i < 3; i++) {
        assert(member_settings_repository_menu_save(1, i));
        assert(member_settings_repository_menu_get(1, &mode) && mode == i);
        assert(member_settings_repository_check_save(1, i, "", 100 + i));
    }
    assert(member_settings_repository_menu_get(2, &mode) && mode == 1);
    assert(member_settings_repository_check_save(1, 0, "2:0", 200));
    assert(member_settings_repository_check_save(1, 0, "2:2", 300));
    assert(member_settings_repository_check_save(1, 2, "quote'path", 400));
    assert(member_settings_repository_check_get(1, 2, "quote'path", &stamp) && stamp == 400);
    assert(member_settings_repository_check_get(1, 0, "2:0", &stamp) && stamp == 200);
    assert(member_settings_repository_check_get(1, 0, "2:2", &stamp) && stamp == 300);
    assert(member_settings_repository_check_get(1, 0, "", &stamp) && stamp == 100);
    assert(member_settings_repository_check_get(2, 0, "2:0", &stamp) && !stamp);
    assert(member_settings_repository_check_get(1, 1, "", &stamp) && stamp == 101);
    assert(member_settings_repository_check_get(1, 3, "", &stamp) && !stamp);
    assert(member_settings_repository_check_save(1, 3, "", 600));
    assert(member_settings_repository_check_save(1, 3, "", 590));
    assert(member_settings_repository_check_get(1, 3, "", &stamp) && stamp == 600);
    assert(member_settings_repository_check_get(1, 0, "", &stamp) && stamp == 100);
    assert(member_settings_repository_check_get(2, 3, "", &stamp) && !stamp);
    assert(!member_settings_repository_check_save(1, 3, "2:0", 610));
    assert(member_settings_repository_sequencer_set(1, 3, 50));
    assert(member_settings_repository_check_get(1, 3, "", &stamp) && stamp == 50);
    assert(member_settings_repository_check_get(1, 0, "", &stamp) && stamp == 100);
    puts(
        "PASS: existing schema/defaults, menu modes, per-user/kind/scope isolation and bound SQL text");
    assert(member_settings_repository_check_save(1, 0, "2:0", 199));
    assert(member_settings_repository_check_get(1, 0, "2:0", &stamp) && stamp == 200);
    assert(member_settings_repository_check_save(1, 0, "2:0", 200));
    assert(member_settings_repository_check_get(1, 0, "2:0", &stamp) && stamp == 200);
    assert(member_settings_repository_check_save(1, 0, "", INT64_MAX));
    assert(member_settings_repository_check_get(1, 0, "", &stamp) && stamp == INT64_MAX);
    assert(!member_settings_repository_check_save(1, 0, "", UINT64_MAX));
    sql("BEGIN");
    assert(member_settings_repository_menu_save(1, 0));
    assert(member_settings_repository_check_save(1, 0, "2:0", 500));
    sql("ROLLBACK");
    assert(member_settings_repository_menu_get(1, &mode) && mode == 2);
    assert(member_settings_repository_check_get(1, 0, "2:0", &stamp) && stamp == 200);
    puts("PASS: monotonic/idempotent commits, SQLite integer bounds and rollback preservation");
    read_only_preferences(tag, mode, stamp);
    reject_unreadable_preferences();
}

int main(void) {
    assert(sqlite3_open(":memory:", &features_db) == SQLITE_OK);
    sql("CREATE TABLE menu_preferences(id INTEGER PRIMARY KEY,value INTEGER);CREATE TABLE news(user INTEGER,kind INTEGER,stamp INTEGER NOT NULL,PRIMARY KEY(user,kind));CREATE TABLE news_scoped(user INTEGER,kind INTEGER,scope TEXT,stamp INTEGER NOT NULL,PRIMARY KEY(user,kind,scope));");
    sql(UI_PREFERENCE_SCHEMA);
    mmm_names_and_order();
    scan_order_and_rule_delete();
    check_scan_owners();
    check_note_text();
    sql(MEMBER_LOCALE_SCHEMA);
    malformed_display_settings();
    check_member_keys();
    char tag[LOCALE_TAG_SIZE];
    language_round_trip(tag);

    display_settings_round_trip();

    preferred_ui_rollback();
    menu_and_checkpoints(tag);
    assert(sqlite3_next_stmt(features_db, NULL) == NULL);
    assert(sqlite3_close(features_db) == SQLITE_OK);
    features_db = NULL;
    assert(!member_settings_repository_ready());
    puts(
        "PASS: read-only writes rejected; malformed/missing/failed reads never become defaults; statements finalized");
    return 0;
}
