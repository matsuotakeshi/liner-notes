#include "article_core_internal.h"
#include "article_repository.h"
#include "catalog.h"
#include "moderation.h"
#include "board_policy.h"
#include "store_limits.h"
#include <string.h>

static int visible_child(uint32_t board, uint32_t user) {
    for (uint32_t id = 1; id <= CATALOG_MAX; id++) {
        if (catalog_exists(id) && catalog_parent(id) == board && catalog_visible(id, user)) {
            return 1;
        }
    }
    return 0;
}

static ArticleOutcome enter_board(const ArticleActor *actor, uint32_t board,
                                  ArticleBoardEntry *out) {
    ArticleOutcome result = article_check_actor(actor, ARTICLE_ALLOW_GUEST);
    if (result != ARTICLE_OK) {
        return result;
    }
    uint32_t user = actor ? actor->user : 0;
    if (!board || board > CATALOG_MAX || !catalog_visible(board, user)) {
        return ARTICLE_BOARD_DENIED;
    }
    int password_board = policy_locked(board, user);
    if (password_board < 0 || password_board > CATALOG_MAX) {
        return ARTICLE_POLICY_STORAGE;
    }
    if (password_board) {
        out->id = board;
        out->password_board = (uint32_t)password_board;
        return ARTICLE_OK;
    }
    const char *title = catalog_title(board);
    if (!title || article_text_length(title, ARTICLE_TITLE_BYTES) > ARTICLE_TITLE_BYTES) {
        return ARTICLE_STORAGE;
    }
    out->id = board;
    out->menu = policy_menu(board) != 0;
    strcpy(out->title, title);
    out->has_children = visible_child(board, user);
    return ARTICLE_OK;
}

ArticleOutcome article_enter_board(const ArticleActor *actor, uint32_t board,
                                   ArticleBoardEntry *out) {
    if (!out) {
        return ARTICLE_INVALID_READ;
    }
    memset(out, 0, sizeof(*out));
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = enter_board(actor, board, out);
    return article_finish_output(result, out, sizeof(*out));
}

static ArticleOutcome board_info(const ArticleActor *actor, uint32_t board, ArticleBoardInfo *out,
                                 char *information, size_t capacity) {
    ArticleOutcome result = article_check_actor(actor, ARTICLE_ALLOW_GUEST);
    if (result != ARTICLE_OK) {
        return result;
    }
    if (!board || board > CATALOG_MAX || !catalog_read(board, actor ? actor->user : 0)) {
        return ARTICLE_BOARD_DENIED;
    }
    const char *title = catalog_title(board), *description = catalog_description(board),
               *info = policy_info(board);
    if (!title || !description || !info ||
        article_text_length(title, ARTICLE_TITLE_BYTES) > ARTICLE_TITLE_BYTES ||
        article_text_length(description, 320) > 320) {
        return ARTICLE_STORAGE;
    }
    size_t length = article_text_length(info, BOARD_INFO_MAX);
    if (length > BOARD_INFO_MAX) {
        return ARTICLE_POLICY_STORAGE;
    }
    if (!information || capacity <= length) {
        return ARTICLE_BUFFER_TOO_SMALL;
    }
    out->id = board;
    out->information_size = length;
    strcpy(out->title, title);
    strcpy(out->description, description);
    memcpy(information, info, length + 1);
    return ARTICLE_OK;
}

ArticleOutcome article_board_info(const ArticleActor *actor, uint32_t board, ArticleBoardInfo *out,
                                  char *information, size_t capacity) {
    if (information && capacity) {
        memset(information, 0, capacity);
    }
    if (!out) {
        return ARTICLE_INVALID_READ;
    }
    memset(out, 0, sizeof(*out));
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = board_info(actor, board, out, information, capacity);
    return article_finish_text(result, out, sizeof(*out), information, capacity);
}

/* Validate every catalog link, including boards skipped by the caller's filters. */
static int visit_board(uint32_t id, unsigned char *visited) {
    if (!id || id > CATALOG_MAX || !catalog_exists(id) || visited[id]) {
        return 0;
    }
    visited[id] = 1;
    return 1;
}

/* Catalog-sized scratch only: no per-article array or body materialization. */
typedef struct {
    int readable[CATALOG_MAX + 1];
    uint32_t unread[CATALOG_MAX + 1];
} BoardUnreadCounts;

static ArticleOutcome board_unread_counts(const ArticleActor *actor, BoardUnreadCounts *counts) {
    memset(counts, 0, sizeof(*counts));
    uint32_t user = actor ? actor->user : 0;
    for (uint32_t board = 1; board <= CATALOG_MAX; board++) {
        counts->readable[board] = catalog_read(board, user);
    }
    if (!user) {
        return ARTICLE_OK;
    }
    uint32_t count;
    if (!article_scan_count(&count)) {
        return ARTICLE_STORAGE;
    }
    for (uint32_t id = 1; id <= count; id++) {
        ArticleMetadata article;
        if (!article_repository_find(id, &article) || !article.board ||
            article.board > CATALOG_MAX) {
            return ARTICLE_STORAGE;
        }
        if (!counts->readable[article.board]) {
            continue;
        }
        ArticleOutcome state = article_require_visible(id);
        if (state == ARTICLE_HIDDEN) {
            continue;
        }
        if (state != ARTICLE_OK) {
            return state;
        }
        int seen;
        state = article_lookup_seen(user, id, &seen);
        if (state != ARTICLE_OK) {
            return state;
        }
        if (!seen) {
            counts->unread[article.board]++;
        }
    }
    return ARTICLE_OK;
}

static ArticleOutcome board_summary(const ArticleActor *actor, uint32_t id,
                                    const BoardUnreadCounts *counts, ArticleBoardRow *out) {
    const char *title = catalog_title(id);
    uint32_t parent = catalog_parent(id);
    unsigned depth = catalog_depth(id);
    if (!title || article_text_length(title, ARTICLE_TITLE_BYTES) > ARTICLE_TITLE_BYTES ||
        parent > CATALOG_MAX || parent == id || depth >= CATALOG_MAX) {
        return ARTICLE_STORAGE;
    }
    out->id = id;
    out->parent = parent;
    out->depth = depth;
    out->writable = !!catalog_write(id, actor ? actor->user : 0);
    out->unread_known = actor && actor->user && counts && counts->readable[id];
    out->unread = out->unread_known ? counts->unread[id] : 0;
    memcpy(out->title, title, strlen(title) + 1);
    return ARTICLE_OK;
}

/* Only a matching row may become the continuation of a full page. */
static int board_page_full(ArticleBoardsPage *page, uint32_t id) {
    if (page->count < sizeof(page->rows) / sizeof(page->rows[0])) {
        return 0;
    }
    page->next = id;
    return 1;
}

static ArticleOutcome list_boards(const ArticleActor *actor, uint32_t start, int children_only,
                                  ArticleBoardsPage *out) {
    ArticleOutcome result = article_check_actor(actor, ARTICLE_ALLOW_GUEST);
    if (result != ARTICLE_OK) {
        return result;
    }
    uint32_t first = start ? start : 1;
    uint32_t user = actor ? actor->user : 0;
    if (first > CATALOG_MAX || !catalog_exists(first)) {
        return ARTICLE_BOARD_DENIED;
    }
    BoardUnreadCounts counts;
    unsigned char visited[CATALOG_MAX + 1] = {0};
    result = board_unread_counts(actor, &counts);
    if (result != ARTICLE_OK) {
        return result;
    }
    for (uint32_t id = first; id; id = catalog_next(id)) {
        if (!visit_board(id, visited)) {
            return ARTICLE_STORAGE;
        }
        if (!catalog_visible(id, user) || (children_only && catalog_parent(id) != first)) {
            continue;
        }
        if (board_page_full(out, id)) {
            return ARTICLE_OK;
        }
        result = board_summary(actor, id, &counts, &out->rows[out->count]);
        if (result != ARTICLE_OK) {
            return result;
        }
        out->count++;
    }
    return ARTICLE_OK;
}

ArticleOutcome article_boards(const ArticleActor *actor, uint32_t start, int children_only,
                              ArticleBoardsPage *out) {
    if (!out) {
        return ARTICLE_INVALID_READ;
    }
    memset(out, 0, sizeof(*out));
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = list_boards(actor, start, children_only, out);
    return article_finish_output(result, out, sizeof(*out));
}

typedef struct {
    unsigned char visible[CATALOG_MAX + 1];
    unsigned char children[CATALOG_MAX + 1];
} BoardVisibility;

/* A visible board below a hidden parent appears at the root. */
static ArticleOutcome visible_parent(const BoardVisibility *view, uint32_t id, uint32_t *parent) {
    uint32_t actual = catalog_parent(id);
    if (actual > CATALOG_MAX) {
        return ARTICLE_STORAGE;
    }
    *parent = view->visible[actual] ? actual : 0;
    return ARTICLE_OK;
}

static ArticleOutcome board_visibility(uint32_t user, ArticleBoardList mode,
                                       BoardVisibility *view) {
    memset(view, 0, sizeof(*view));
    for (uint32_t id = 1; id <= CATALOG_MAX; id++) {
        view->visible[id] = !!catalog_visible(id, user);
    }
    if (mode != ARTICLE_BOARD_TREE) {
        return ARTICLE_OK;
    }
    /* Child markers include boards beyond the current page. */
    for (uint32_t id = 1; id <= CATALOG_MAX; id++) {
        if (!view->visible[id]) {
            continue;
        }
        uint32_t parent;
        ArticleOutcome result = visible_parent(view, id, &parent);
        if (result != ARTICLE_OK) {
            return result;
        }
        if (parent) {
            view->children[parent] = 1;
        }
    }
    return ARTICLE_OK;
}

/* A parent requires read access. The starting ID is only a cursor:
 * it has to exist but the traversal may skip it for visibility. */
static ArticleOutcome prepare_board_catalog(const ArticleActor *actor, ArticleBoardList mode,
                                            uint32_t parent, uint32_t start,
                                            BoardVisibility *view) {
    ArticleOutcome result = article_check_actor(actor, ARTICLE_MEMBER_ONLY);
    if (result != ARTICLE_OK) {
        return result;
    }
    if (parent && (mode != ARTICLE_BOARD_TREE || !catalog_read(parent, actor->user))) {
        return ARTICLE_BOARD_DENIED;
    }
    if (start && (start > CATALOG_MAX || !catalog_exists(start))) {
        return ARTICLE_BOARD_DENIED;
    }
    return board_visibility(actor->user, mode, view);
}

static ArticleOutcome board_catalog(const ArticleActor *actor, ArticleBoardList mode,
                                    uint32_t parent, uint32_t start, ArticleBoardsPage *out) {
    BoardVisibility view;
    ArticleOutcome result = prepare_board_catalog(actor, mode, parent, start, &view);
    if (result != ARTICLE_OK) {
        return result;
    }
    unsigned char visited[CATALOG_MAX + 1] = {0};
    for (uint32_t id = start ? start : 1; id; id = catalog_next(id)) {
        if (!visit_board(id, visited)) {
            return ARTICLE_STORAGE;
        }
        if (!view.visible[id]) {
            continue;
        }
        uint32_t effective_parent;
        result = visible_parent(&view, id, &effective_parent);
        if (result != ARTICLE_OK) {
            return result;
        }
        if (mode == ARTICLE_BOARD_TREE && effective_parent != parent) {
            continue;
        }
        if (board_page_full(out, id)) {
            break;
        }
        ArticleBoardRow *row = &out->rows[out->count];
        result = board_summary(actor, id, NULL, row);
        if (result != ARTICLE_OK) {
            return result;
        }
        row->has_children = view.children[id];
        row->parent = mode == ARTICLE_BOARD_TREE ? parent : 0;
        row->depth = row->parent != 0;
        out->count++;
    }
    return ARTICLE_OK;
}

ArticleOutcome article_board_catalog(const ArticleActor *actor, ArticleBoardList mode,
                                     uint32_t parent, uint32_t start, ArticleBoardsPage *out) {
    if (!out) {
        return ARTICLE_INVALID_READ;
    }
    memset(out, 0, sizeof(*out));
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = board_catalog(actor, mode, parent, start, out);
    return article_finish_output(result, out, sizeof(*out));
}

static unsigned char board_fold(unsigned char c) {
    return c >= 'a' && c <= 'z' ? (unsigned char)(c - 'a' + 'A') : c;
}

static int board_title_equal(const char *a, const char *b, int folded) {
    if (!folded) {
        return !strcmp(a, b);
    }
    while (*a && board_fold((unsigned char)*a) == board_fold((unsigned char)*b)) {
        a++;
        b++;
    }
    return !*a && !*b;
}

static ArticleOutcome board_named(const ArticleActor *actor, const char *title, uint32_t *id,
                                  int folded) {
    if (!id || !title || !*title) {
        return ARTICLE_INVALID_QUERY;
    }
    *id = 0;
    ArticleOutcome result = article_check_actor(actor, ARTICLE_MEMBER_ONLY);
    if (result != ARTICLE_OK) {
        return result;
    }
    policy_context(actor->board_grants);
    uint32_t match = 0;
    for (uint32_t n = 1; n <= CATALOG_MAX; n++) {
        const char *name = catalog_title(n);
        if (!catalog_visible(n, actor->user) || !name || !board_title_equal(name, title, folded)) {
            continue;
        }
        if (match) {
            result = ARTICLE_INVALID_QUERY;
            break;
        }
        match = n;
    }
    policy_context(NULL);
    if (result != ARTICLE_OK) {
        return result;
    }
    if (!match) {
        return ARTICLE_BOARD_DENIED;
    }
    *id = match;
    return ARTICLE_OK;
}

ArticleOutcome article_board_named(const ArticleActor *actor, const char *title, uint32_t *id) {
    return board_named(actor, title, id, 0);
}

ArticleOutcome article_board_named_folded(const ArticleActor *actor, const char *title,
                                          uint32_t *id) {
    return board_named(actor, title, id, 1);
}

static ArticleOutcome next_unread_board(const ArticleActor *actor, uint32_t current,
                                        ArticleBoardRow *out) {
    ArticleOutcome result = article_check_actor(actor, ARTICLE_MEMBER_ONLY);
    if (result != ARTICLE_OK) {
        return result;
    }
    if (!current || current > CATALOG_MAX || !catalog_exists(current)) {
        return ARTICLE_BOARD_DENIED;
    }
    BoardUnreadCounts counts;
    unsigned char visited[CATALOG_MAX + 1] = {0};
    result = board_unread_counts(actor, &counts);
    if (result != ARTICLE_OK) {
        return result;
    }
    uint32_t next = current;
    for (unsigned n = 0; n < CATALOG_MAX; n++) {
        next = catalog_next(next);
        if (!next) {
            next = 1;
        }
        if (next == current) {
            return ARTICLE_OK;
        }
        if (!visit_board(next, visited)) {
            return ARTICLE_STORAGE;
        }
        if (counts.readable[next] && counts.unread[next]) {
            return board_summary(actor, next, &counts, out);
        }
    }
    return ARTICLE_STORAGE;
}

ArticleOutcome article_next_board(const ArticleActor *actor, uint32_t current,
                                  ArticleBoardRow *out) {
    if (!out) {
        return ARTICLE_INVALID_READ;
    }
    memset(out, 0, sizeof(*out));
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = next_unread_board(actor, current, out);
    return article_finish_output(result, out, sizeof(*out));
}
