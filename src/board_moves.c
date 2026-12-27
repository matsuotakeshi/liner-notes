#define _POSIX_C_SOURCE 200809L
#include "board_moves.h"
#include "board_access.h"
#include "board_index.h"
#include "board_policy_repository.h"
#include "board_topology_repository.h"
#include "article_repository.h"
#include "catalog.h"
#include "durable.h"
#include "journal_number.h"
#include "extras.h"
#include "members.h"
#include "store_limits.h"
#include <stdio.h>
#include <string.h>

static Durable move_journal = {-1, 0, 0};

static int move_load(void *unused, const DurableRow *row) {
    (void)unused;
    BoardMove move = {.root = row->target, .kind = row->kind};
    const char *cursor = row->text;
    if ((row->kind != 'M' && row->kind != 'S') || !members_name(row->actor) || !move.root ||
        !journal_id32(&cursor, CATALOG_MAX, ' ', &move.from) ||
        !journal_id32(&cursor, CATALOG_MAX, ' ', &move.to) ||
        !journal_id32(&cursor, CONTENT_ID_MAX, '\0', &move.through) || !catalog_known(move.from) ||
        !catalog_known(move.to) || move.from == move.to || move.root > move.through) {
        return 0;
    }
    return board_index_queue_move(&move);
}

int board_moves_open(const char *path) {
    char side[4096];
    int size = snprintf(side, sizeof(side), "%s.boardmoves", path);
    return size > 0 && (size_t)size < sizeof(side) &&
           dj_open(&move_journal, side, "LNBMOV01", move_load, NULL);
}

int board_moves_descriptor(void) {
    return move_journal.broken ? -1 : move_journal.fd;
}

void board_moves_close(void) {
    dj_close(&move_journal);
}

int board_policy_repository_broken(void) {
    return board_access_broken() || move_journal.broken;
}

int board_policy_repository_has_articles(uint32_t board) {
    uint32_t count = article_repository_count();
    for (uint32_t i = 1; i <= count; i++) {
        if (board_index_board_of(i) == board) {
            return 1;
        }
    }
    return 0;
}

uint32_t board_topology_repository_count(void) {
    return article_repository_count();
}

int board_topology_repository_article(uint32_t id, BoardTopologyArticle *out) {
    memset(out, 0, sizeof(*out));
    if (!id || id > article_repository_count() || board_policy_repository_broken() ||
        extras_broken()) {
        return 0;
    }
    const Article *a = board_index_article(id);
    *out = (BoardTopologyArticle){a->board, a->parent, a->root, a->body_size, extras_removed(id)};
    return 1;
}

/* Replay queues moves before opening the article index. A live move must
 * also update the open index before reporting success to the worker. */
static int apply_new_move(void *context, const DurableRow *row) {
    return move_load(context, row) && board_index_apply_moves();
}

int board_topology_repository_move(uint32_t actor, uint32_t from, uint32_t to, uint32_t root,
                                   uint32_t through, int branch) {
    /* The Core checked capacity and ancestry against exactly this prefix.
     * Never replay a move against a different set of articles. */
    if (through != article_repository_count()) {
        return 0;
    }
    DurableRow row = {.kind = branch ? 'S' : 'M', .actor = actor, .target = root};
    snprintf(row.text, sizeof(row.text), "%u %u %u", from, to, through);
    return dj_append_apply(&move_journal, &row, apply_new_move, NULL);
}
