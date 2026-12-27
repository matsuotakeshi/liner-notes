/* Use the worker's SQLite implementation with a changing Article Core view. */
#include "board_subscriptions.h"
#include "wani_core.h"
#include "board_feature_fixture.inc"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static BoardResult result;
static uint32_t denied;
static uint32_t unavailable;
static unsigned visits;
static const uint32_t grants[] = {0};

ArticleOutcome article_enter_board(const ArticleActor *actor, uint32_t board,
                                   ArticleBoardEntry *out) {
    assert(actor->epoch == 7 && actor->board_grants == grants);
    visits++;
    if (board == denied) {
        return ARTICLE_BOARD_DENIED;
    }
    if (board == unavailable) {
        return ARTICLE_STORAGE;
    }
    *out =
        (ArticleBoardEntry){.id = board, .password_board = board == 4 ? 4 : 0, .menu = board == 5};
    snprintf(out->title, sizeof(out->title), "Board %u", board);
    return ARTICLE_OK;
}

static void reset_result(void) {
    memset(&result, 0, sizeof(result));
    result.structured = 1;
    visits = 0;
}

static void verify_profile(BoardSubscriptionProfile profile) {
    const ArticleActor actor = {1, 7, grants};
    const ArticleActor other = {2, 7, grants};
    const MmmScanList *list = &result.page.data.mmm_scanlist;
    reset_result();
    assert(board_subscription_list(profile, &actor, &result) && !visits);
    assert(result.page.kind == OPERATION_PAGE_MMM_SCANLIST && list->custom && !list->count);
    for (uint32_t b = 64; b; b--) {
        assert(board_subscription_save(profile, 1, b, 1));
    }
    assert(board_subscription_save(profile, 1, 1, 1));
    assert(!board_subscription_save(profile, 1, 65, 1));
    assert(board_subscription_save(profile, 2, 65, 1));
    reset_result();
    assert(board_subscription_list(profile, &other, &result) && visits == 1);
    assert(list->count == 1 && list->rows[0].board == 65);
    denied = 2;
    reset_result();
    assert(board_subscription_list(profile, &actor, &result) && visits == 64);
    assert(list->count == 61 && list->rows[0].board == 1 && list->rows[1].board == 3);
    assert(!strcmp(list->rows[2].title, "Board 6") && list->rows[60].board == 64);
    unavailable = 7;
    reset_result();
    assert(!board_subscription_list(profile, &actor, &result) && visits == 7);
    assert(!result.page.kind && !list->count);
    denied = 0;
    unavailable = 0;
    assert(feature_exec("PRAGMA query_only=ON"));
    assert(!board_subscription_save(profile, 1, 1, 0));
    assert(feature_exec("PRAGMA query_only=OFF"));
    assert(board_subscription_save(profile, 1, 1, 0));
    assert(board_subscription_save(profile, 1, 1, 0));
    assert(board_subscription_save(profile, 1, 65, 1));
    reset_result();
    assert(board_subscription_list(profile, &actor, &result) && visits == 64);
    assert(list->count == 62 && list->rows[0].board == 2 && list->rows[61].board == 65);
    reset_result();
    result.structured = 0;
    assert(board_subscription_list(profile, &actor, &result) && visits == 64 && !result.page.kind);
    assert(!sqlite3_next_stmt(features_db, NULL));
}

static void verify_subscription_keys(void) {
    const ArticleActor actor = {UINT32_MAX, 7, grants};
    const ArticleBoardEntry entry = {.id = 1024, .title = "Upper limit"};
    const MmmScanList *list = &result.page.data.mmm_scanlist;
    reset_result();
    assert(board_subscription_save(SUBSCRIPTIONS_WANI, actor.user, 1024, 1));
    assert(board_subscription_status(actor.user, 1024, &entry, &result) && !result.service_next);
    assert(board_subscription_save(SUBSCRIPTIONS_NET_COCK, actor.user, 1024, 1));
    assert(board_subscription_save(SUBSCRIPTIONS_NET_COCK, actor.user, 1024, 1));
    assert(!board_subscription_save(SUBSCRIPTIONS_NET_COCK, 0, 1024, 1));
    assert(!board_subscription_save(SUBSCRIPTIONS_WANI, actor.user, 1025, 1));
    assert(board_subscription_status(actor.user, 1024, &entry, &result) && result.service_next);
    assert(board_subscription_save(SUBSCRIPTIONS_WANI, actor.user, 1024, 0));
    assert(board_subscription_list(SUBSCRIPTIONS_WANI, &actor, &result) && !list->count);
    assert(board_subscription_list(SUBSCRIPTIONS_NET_COCK, &actor, &result));
    assert(list->count == 1 && list->rows[0].board == 1024);
    assert(!sqlite3_next_stmt(features_db, NULL));
}

static void verify_modes(void) {
    uint32_t mode = 0;
    assert(board_wani_view_get(1, &mode) && mode == WANI_VIEW_MNOTES);
    assert(board_wani_view_save(0, WANI_VIEW_FLAT));
    assert(board_wani_view_save(1, WANI_VIEW_MNOTES));
    assert(board_wani_view_save(1024, WANI_VIEW_MNOTES));
    assert(!board_wani_view_save(1025, WANI_VIEW_MNOTES));
    assert(board_wani_view_get(1024, &mode) && mode == WANI_VIEW_MNOTES);
    assert(board_wani_view_save(1024, WANI_VIEW_DEFAULT));
    assert(board_wani_view_get(1024, &mode) && mode == WANI_VIEW_FLAT);
    assert(!board_wani_view_save(1, -1));
    assert(!board_wani_view_save(1, WANI_VIEW_MNOTES + 1));
    assert(board_wani_view_get(1, &mode) && mode == WANI_VIEW_MNOTES);
    assert(board_wani_view_get(2, &mode) && mode == WANI_VIEW_FLAT);
    assert(board_wani_view_save(1, WANI_VIEW_DEFAULT));
    assert(board_wani_view_get(1, &mode) && mode == WANI_VIEW_FLAT);

    mode = 0;
    assert(board_net_mode_save(1, 1, &mode) && mode == 1);
    assert(board_net_mode_save(UINT32_MAX, 0, &mode) && mode == 0);
    mode = 1;
    assert(!board_net_mode_save(0, 0, &mode) && mode == 1);
    assert(board_net_mode_get(2, &mode) && mode == 1);
    assert(board_net_mode_get(UINT32_MAX, &mode) && mode == 0);
    mode = 0;
    assert(board_net_mode_get(2, &mode) && mode == 0);
    assert(!board_net_mode_save(1, 2, &mode) && mode == 0);
    assert(feature_exec("PRAGMA query_only=ON"));
    assert(!board_net_mode_save(1, 0, &mode));
    assert(!board_wani_view_save(0, WANI_VIEW_DEFAULT));
    assert(feature_exec("PRAGMA query_only=OFF"));
    assert(board_net_mode_get(1, &mode) && mode == 1);
    assert(board_wani_view_get(1, &mode) && mode == WANI_VIEW_FLAT);
    assert(board_wani_view_save(0, WANI_VIEW_DEFAULT));
    assert(board_wani_view_get(1, &mode) && mode == WANI_VIEW_MNOTES);

    assert(feature_exec("DROP TABLE net_cock_mode; DROP TABLE wani_board_views"));
    assert(!board_net_mode_get(1, &mode));
    assert(!board_wani_view_get(1, &mode));
    assert(!sqlite3_next_stmt(features_db, NULL));
}

int main(void) {
    assert(sqlite3_open(":memory:", &features_db) == SQLITE_OK);
    assert(feature_exec(WANI_SETTINGS_SCHEMA NET_COCK_SCHEMA));
    verify_profile(SUBSCRIPTIONS_WANI);
    verify_profile(SUBSCRIPTIONS_NET_COCK);
    puts(
        "PASS: separate WANI and NET-COCK limits, duplicate saves, live visibility and no partial pages");
    verify_subscription_keys();
    puts("PASS: full-width subscription keys and independent WANI and NET-COCK changes");
    ArticleBoardEntry entry = {.id = 65, .title = "Last"};
    reset_result();
    assert(board_subscription_status(1, 65, &entry, &result) && result.service_next);
    assert(result.service_number == 65 && !strcmp(result.service_text, "Last"));
    assert(board_subscription_save(SUBSCRIPTIONS_NET_COCK, 1, 65, 0));
    assert(board_subscription_status(1, 65, &entry, &result) && !result.service_next);
    assert(feature_exec("DROP TABLE net_cock_subscriptions"));
    reset_result();
    assert(!board_subscription_status(1, 65, &entry, &result) && !result.service_number);
    assert(!board_subscription_save(SUBSCRIPTIONS_NET_COCK, 1, 1, 1));
    assert(!sqlite3_next_stmt(features_db, NULL));
    verify_modes();
    puts("PASS: WANI layout inheritance, per-user NET-COCK mode and failed settings reads/writes");
    assert(sqlite3_close(features_db) == SQLITE_OK);
    puts("PASS: NET-COCK subscription status and missing table failures");
    return 0;
}
