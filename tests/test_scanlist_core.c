/* Use the real SQLite scan repositories with controlled identity and board outcomes. */
#include "mmm_notes_repository.h"
#include "catalog.h"
#include "identity_legacy.h"
#include "moderation.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "board_feature_fixture.inc"

static const ArticleActor member = {.user = 7, .epoch = 9};
static unsigned entrances;
static uint32_t failed_board;
static int hide_all;

static int resolve(void *context, uint32_t user, uint32_t epoch, Principal *out) {
    (void)context;
    memset(out, 0, sizeof(*out));
    return user == member.user && epoch == member.epoch;
}

IdentityProvider identity_legacy_provider(void) {
    return (IdentityProvider){.resolve = resolve};
}

int moderation_admin(uint32_t user) {
    (void)user;
    return 0;
}

int catalog_exists(uint32_t id) {
    return id > 0 && id <= MMM_SCAN_MAX + 4;
}

int catalog_known(uint32_t id) {
    return catalog_exists(id);
}

ArticleOutcome article_enter_board(const ArticleActor *actor, uint32_t id, ArticleBoardEntry *out) {
    assert(actor->user == member.user && actor->epoch == member.epoch);
    entrances++;
    if (id == failed_board) {
        return ARTICLE_POLICY_STORAGE;
    }
    if (hide_all || !catalog_exists(id) || id == 2) {
        return ARTICLE_BOARD_DENIED;
    }
    *out = (ArticleBoardEntry){.id = id, .password_board = id == 3 ? 1u : 0u, .menu = id == 4};
    snprintf(out->title, sizeof(out->title), "board-%u", id);
    return ARTICLE_OK;
}

static void assert_empty(const MmmScanList *out) {
    assert(!out->count && !out->custom);
    for (unsigned i = 0; i < MMM_SCAN_MAX; i++) {
        assert(!out->rows[i].board && !*out->rows[i].title && !*out->rows[i].label);
    }
}

static void saved_targets(void) {
    const uint32_t order[] = {5, 4, 3, 1, 2};
    const FlatScanProfile profiles[] = {FLAT_SCAN_BIG_MODEL, FLAT_SCAN_WWIV, FLAT_SCAN_ERIKA};
    MmmScanList out;
    assert(mmm_note_scanlist(&member, &out) == ARTICLE_OK);
    assert_empty(&out);
    assert(mmm_notes_label_save(5, "music") == 1);
    assert(mmm_notes_scanlist_replace(member.user, order, 5, NULL));
    assert(mmm_note_scanlist(&member, &out) == ARTICLE_OK);
    assert(out.custom && out.count == 2 && out.rows[0].board == 5 && out.rows[1].board == 1);
    assert(!strcmp(out.rows[0].label, "music") && !strcmp(out.rows[1].title, "board-1"));
    for (unsigned i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        assert(flat_scanlist_replace(profiles[i], member.user, order, 5));
        assert(flat_scanlist(&member, profiles[i], &out) == ARTICLE_OK);
        assert(out.custom && out.count == 2 && out.rows[0].board == 5 && out.rows[1].board == 1);
        assert(!*out.rows[0].label && !strcmp(out.rows[0].title, "board-5"));
    }
    hide_all = 1;
    assert(mmm_note_scanlist(&member, &out) == ARTICLE_OK && out.custom && !out.count);
    assert(flat_scanlist(&member, FLAT_SCAN_WWIV, &out) == ARTICLE_OK && out.custom && !out.count);
    hide_all = 0;
}

static void failure_and_revocation(void) {
    MmmScanList out;
    ArticleActor stale = member;
    stale.epoch++;
    entrances = 0;
    memset(&out, 1, sizeof(out));
    assert(mmm_note_scanlist(&stale, &out) == ARTICLE_REVOKED);
    assert_empty(&out);
    assert(flat_scanlist(NULL, FLAT_SCAN_ERIKA, &out) == ARTICLE_LOGIN_REQUIRED);
    assert_empty(&out);
    assert(!entrances);

    failed_board = 1;
    assert(mmm_note_scanlist(&member, &out) == ARTICLE_POLICY_STORAGE);
    assert_empty(&out);
    assert(entrances == 4);
    assert(flat_scanlist(&member, FLAT_SCAN_BIG_MODEL, &out) == ARTICLE_POLICY_STORAGE);
    assert_empty(&out);
    assert(entrances == 8);
    failed_board = 0;
}

static void save_validation_order(void) {
    ArticleActor stale = member;
    stale.epoch++;
    MmmScanTargets list = {.count = MMM_SCAN_MAX + 1};
    entrances = 0;
    assert(mmm_note_scanlist_save(NULL, NULL) == ARTICLE_LOGIN_REQUIRED);
    assert(flat_scanlist_save(NULL, FLAT_SCAN_ERIKA, NULL) == ARTICLE_LOGIN_REQUIRED);
    assert(mmm_note_scanlist_save(&stale, &list) == ARTICLE_REVOKED);
    assert(flat_scanlist_save(&stale, FLAT_SCAN_ERIKA, &list) == ARTICLE_REVOKED);
    assert(mmm_note_scanlist_save(&member, &list) == ARTICLE_INVALID_QUERY);
    assert(flat_scanlist_save(&member, FLAT_SCAN_ERIKA, &list) == ARTICLE_INVALID_QUERY);
    assert(!entrances);

    list.count = 3;
    list.targets[0].board = list.targets[1].board = 5;
    list.targets[2].board = failed_board = 6;
    assert(mmm_note_scanlist_save(&member, &list) == ARTICLE_POLICY_STORAGE);
    assert(entrances == 3);
    entrances = 0;
    assert(flat_scanlist_save(&member, FLAT_SCAN_ERIKA, &list) == ARTICLE_INVALID_QUERY);
    assert(entrances == 1);
    failed_board = 0;
    list.targets[1].board = 0;
    strcpy(list.targets[1].label, "MUSIC");
    assert(mmm_note_scanlist_save(&member, &list) == ARTICLE_INVALID_QUERY);
    assert(!list.targets[1].board && !strcmp(list.targets[1].label, "MUSIC"));
    puts("PASS: scan save authorization, duplicate precedence and resolved label alias");
}

static void selection_and_rules(void) {
    MmmScanList out;
    MmmScanTargets list = {.count = 2, .targets = {{.board = 1}, {.board = 2}}};
    for (uint32_t board = 2; board <= 4; board++) {
        list.targets[1].board = board;
        assert(mmm_note_scanlist_save(&member, &list) == ARTICLE_BOARD_DENIED);
        assert(flat_scanlist_save(&member, FLAT_SCAN_ERIKA, &list) == ARTICLE_BOARD_DENIED);
    }
    assert(flat_scanlist(&member, FLAT_SCAN_ERIKA, &out) == ARTICLE_OK);
    assert(out.count == 2 && out.rows[0].board == 5);
    assert(mmm_note_scanlist(&member, &out) == ARTICLE_OK && out.rows[0].board == 5);

    MmmScanTargets rules = {.count = 3,
                            .targets = {{.label = "mu*", .mode = MMM_SCAN_INDEX},
                                        {.label = "*", .mode = MMM_SCAN_FALLBACK},
                                        {.board = 1, .exclude = 1}}};
    assert(mmm_note_scanlist_save(&member, &rules) == ARTICLE_OK);
    assert(mmm_note_scanlist(&member, &out) == ARTICLE_OK && out.custom);
    assert(out.count == MMM_SCAN_MAX && out.rows[0].board == 5);
    assert(out.rows[0].mode == MMM_SCAN_INDEX && !strcmp(out.rows[0].label, "music"));
    assert(out.rows[1].board == 6 && out.rows[1].mode == MMM_SCAN_FALLBACK);
    assert(out.rows[MMM_SCAN_MAX - 1].board == MMM_SCAN_MAX + 4);
    rules.count = 2;
    assert(mmm_note_scanlist_save(&member, &rules) == ARTICLE_INVALID_QUERY);
    assert(mmm_note_scanlist(&member, &out) == ARTICLE_OK && out.count == MMM_SCAN_MAX);
    failed_board = 6;
    assert(mmm_note_scanlist(&member, &out) == ARTICLE_POLICY_STORAGE);
    assert_empty(&out);
    failed_board = 0;
}

static void overlapping_rules(void) {
    MmmScanList out;
    MmmScanTargets rules = {.count = 4,
                            .targets = {{.label = "mu*", .mode = MMM_SCAN_INDEX},
                                        {.board = 5, .mode = MMM_SCAN_FALLBACK},
                                        {.label = "m?s*", .mode = MMM_SCAN_NEW},
                                        {.label = "*eum", .exclude = 1}}};
    assert(mmm_notes_label_save(6, "museum") == 1);
    failed_board = 6;
    assert(mmm_note_scanlist_save(&member, &rules) == ARTICLE_OK);
    entrances = 0;
    assert(mmm_note_scanlist(&member, &out) == ARTICLE_OK);
    assert(entrances == 1 && out.custom && out.count == 1);
    assert(out.rows[0].board == 5 && out.rows[0].mode == MMM_SCAN_INDEX);

    assert(mmm_notes_label_save(6, "muscle") == 1);
    assert(mmm_note_scanlist(&member, &out) == ARTICLE_POLICY_STORAGE);
    assert_empty(&out);
    failed_board = 0;
    assert(mmm_notes_label_save(5, "local") == 1);
    assert(mmm_note_scanlist(&member, &out) == ARTICLE_OK);
    assert(out.count == 2 && out.rows[0].board == 6 && out.rows[0].mode == MMM_SCAN_INDEX);
    assert(out.rows[1].board == 5 && out.rows[1].mode == MMM_SCAN_FALLBACK);
    puts("PASS: exclusions precede board entry and the first matching rule sets order and mode");
}

static void labels_only_for_notes(void) {
    const uint32_t order[] = {5, 1};
    MmmScanList out;
    assert(mmm_notes_scanlist_replace(member.user, order, 2, NULL));
    assert(feature_exec("DROP TABLE mmm_board_labels"));
    assert(flat_scanlist(&member, FLAT_SCAN_WWIV, &out) == ARTICLE_OK && out.count == 2);
    assert(mmm_note_scanlist(&member, &out) == ARTICLE_SETTINGS_STORAGE);
    assert_empty(&out);

    MmmScanTargets rules = {.count = 1, .targets = {{.label = "*"}}};
    hide_all = 1;
    assert(mmm_note_scanlist_save(&member, &rules) == ARTICLE_OK);
    assert(mmm_note_scanlist(&member, &out) == ARTICLE_OK && out.custom && !out.count);
    strcpy(rules.targets[0].label, "m*");
    assert(mmm_note_scanlist_save(&member, &rules) == ARTICLE_SETTINGS_STORAGE);
    hide_all = 0;
}

int main(void) {
    assert(sqlite3_open(":memory:", &features_db) == SQLITE_OK);
    assert(feature_exec(MMM_NOTES_SCHEMA));
    saved_targets();
    failure_and_revocation();
    save_validation_order();
    selection_and_rules();
    overlapping_rules();
    labels_only_for_notes();
    assert(sqlite3_close(features_db) == SQLITE_OK);
    puts("PASS: saved scan visibility, failure cleanup, explicit denials, exclusions and capacity");
}
