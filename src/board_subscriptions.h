#ifndef LINER_BOARD_SUBSCRIPTIONS_H
#define LINER_BOARD_SUBSCRIPTIONS_H

/** @file
 * @brief Worker-only WANI and NET-COCK subscription and mode tables on the settings connection.
 */
#include "operation.h"

#define WANI_SETTINGS_SCHEMA                                                                                 \
    "CREATE TABLE IF NOT EXISTS wani_board_views(board INTEGER PRIMARY KEY CHECK(board BETWEEN 0 AND 1024)," \
    "mode INTEGER NOT NULL CHECK(mode IN (1,2)));"                                                           \
    "CREATE TABLE IF NOT EXISTS wani_subscriptions(user INTEGER NOT NULL CHECK(user>0),"                     \
    "board INTEGER NOT NULL CHECK(board BETWEEN 1 AND 1024),PRIMARY KEY(user,board));"

#define NET_COCK_SCHEMA                                                                            \
    "CREATE TABLE IF NOT EXISTS net_cock_mode(user INTEGER PRIMARY KEY CHECK(user>0),"             \
    "mode INTEGER NOT NULL CHECK(mode IN (0,1)));"                                                 \
    "CREATE TABLE IF NOT EXISTS net_cock_subscriptions(user INTEGER NOT NULL CHECK(user>0),"       \
    "board INTEGER NOT NULL CHECK(board BETWEEN 1 AND 1024),PRIMARY KEY(user,board));"

typedef enum { SUBSCRIPTIONS_WANI, SUBSCRIPTIONS_NET_COCK } BoardSubscriptionProfile;

/** Resolve a readable board's WANI layout, falling back to the site then MultiNotes.
 * The output is usable only on success. */
int board_wani_view_get(uint32_t board, uint32_t *mode);

/** Store an authorized WANI layout. Board zero is the site; default removes an override. */
int board_wani_view_save(uint32_t board, int mode);

/** Load an authenticated user's NET-COCK mode. A missing row preserves the caller's default. */
int board_net_mode_get(uint32_t user, uint32_t *mode);

/** Save an authenticated user's input mode. Ignore the returned value on failure. */
int board_net_mode_save(uint32_t user, uint32_t mode, uint32_t *saved);

/** Apply one already authorized change. Duplicate subscriptions succeed even at capacity.
 * A zero result means a full list or a storage failure. */
int board_subscription_save(BoardSubscriptionProfile profile, uint32_t user, uint32_t board,
                            int subscribe);

/** Recheck each board using the borrowed actor. Publish only a complete visible list.
 * On failure the caller must fail the operation, including any finalization error. */
int board_subscription_list(BoardSubscriptionProfile profile, const ArticleActor *actor,
                            BoardResult *result);

/** Return the current NET-COCK subscription flag for an already authorized entry.
 * The entry and result are borrowed from one worker operation. */
int board_subscription_status(uint32_t user, uint32_t board, const ArticleBoardEntry *entry,
                              BoardResult *result);

#endif
