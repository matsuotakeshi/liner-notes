#include "board_thread.h"
#include "extras.h"
#include "moderation.h"
#include "store_limits.h"
#include <stdlib.h>
#include <string.h>

static void attach_article(BoardThreadIndex *index, uint32_t id, Article *article) {
    article->root = id;
    article->latest = id;
    if (!article->parent) {
        return;
    }
    Article *parent = index->lookup(article->parent);
    article->root = parent->root;
    article->depth = parent->depth + 1;
    article->prev = parent->last_child;
    if (parent->last_child) {
        index->lookup(parent->last_child)->next = id;
    } else {
        parent->child = id;
    }
    parent->last_child = id;
    Article *root = article->root == article->parent ? parent : index->lookup(article->root);
    root->replies++;
    root->latest = id;
}

void board_thread_append(BoardThreadIndex *index, uint32_t id) {
    attach_article(index, id, index->lookup(id));
}

void board_thread_rebuild(BoardThreadIndex *index, uint32_t through) {
    /* Only earlier IDs can be parents or previous siblings.
     * Attaching a row never touches later rows, so reset only this row's links. */
    for (uint32_t id = 1; id <= through; id++) {
        Article *article = index->lookup(id);
        article->depth = 0;
        article->child = 0;
        article->last_child = 0;
        article->next = 0;
        article->prev = 0;
        article->replies = 0;
        attach_article(index, id, article);
    }
}

int board_thread_contains(const BoardThreadIndex *index, uint32_t id, uint32_t root) {
    while (id > root) {
        id = index->lookup(id)->parent;
    }
    return id == root;
}

uint32_t board_thread_next(const BoardThreadIndex *index, uint32_t id) {
    const Article *article = index->lookup(id);
    if (article->child) {
        return article->child;
    }
    while (!article->next && article->parent) {
        article = index->lookup(article->parent);
    }
    return article->next;
}

enum { THREAD_UNKNOWN, THREAD_VISIBLE, THREAD_HIDDEN, THREAD_VISITING };

static int prepare_visibility(BoardThreadIndex *index, BoardThreadGeneration current) {
    size_t needed = (size_t)current.articles + 1;
    if (!store_reserve_flags(&index->visibility, &index->capacity, needed)) {
        return 0;
    }
    const BoardThreadGeneration *cached = &index->cached;
    if (cached->articles != current.articles || cached->moderation != current.moderation ||
        cached->extras != current.extras || cached->moves != current.moves) {
        memset(index->visibility, THREAD_UNKNOWN, needed);
        index->cached = current;
    }
    return 1;
}

/* Walk upward without recursion. A repeated THREAD_VISITING entry means a cycle,
 * never a visible ancestor. No content or signed provenance is changed. */
static unsigned char ancestor_state(const BoardThreadIndex *index, uint32_t id) {
    unsigned char *states = index->visibility;
    while (id) {
        if (id > index->cached.articles) {
            return THREAD_HIDDEN;
        }
        if (states[id] != THREAD_UNKNOWN) {
            return states[id] == THREAD_VISIBLE ? THREAD_VISIBLE : THREAD_HIDDEN;
        }
        states[id] = THREAD_VISITING;
        if (moderation_hidden(id) || extras_removed(id)) {
            return THREAD_HIDDEN;
        }
        id = index->lookup(id)->parent;
    }
    return THREAD_VISIBLE;
}

int board_thread_unavailable(BoardThreadIndex *index, uint32_t id, uint32_t count, size_t moves) {
    BoardThreadGeneration current = {.articles = count, .moves = moves};
    current.moderation = moderation_count();
    current.extras = extras_audit_count();
    if (!id || id > count) {
        return 1;
    }
    if (!prepare_visibility(index, current)) {
        return -1;
    }
    unsigned char state = ancestor_state(index, id);
    unsigned char *states = index->visibility;
    /* Cache only the path just visited. A previously resolved ancestor stops both walks. */
    while (id && id <= count && states[id] == THREAD_VISITING) {
        states[id] = state;
        id = index->lookup(id)->parent;
    }
    return state != THREAD_VISIBLE;
}

void board_thread_clear(BoardThreadIndex *index) {
    free(index->visibility);
    *index = (BoardThreadIndex){.lookup = index->lookup};
}
