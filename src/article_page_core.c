#include "article_core_internal.h"
#include "article_repository.h"
#include "members.h"
#include "catalog.h"
#include "board_policy.h"
#include "content_limits.h"
#include <string.h>

/* Every ArticlePage operation that installs board grants must finish here. */
static ArticleOutcome finish_page(ArticleOutcome result, ArticlePage *out) {
    policy_context(NULL);
    if (result != ARTICLE_OK) {
        memset(out, 0, sizeof(*out));
    }
    return result;
}

static uint32_t page_start(uint32_t cursor, int descending, uint32_t first, uint32_t last) {
    if (descending && (!cursor || cursor > last)) {
        return last;
    }
    return cursor ? cursor : first;
}

static int visible_summary(uint32_t id, uint32_t board, ArticleMetadata *article) {
    if (!article_repository_find(id, article)) {
        return -1;
    }
    if (article->board != board) {
        return 0;
    }
    int hidden = article_repository_unavailable(id);
    return hidden < 0 ? -1 : !hidden;
}

static void add_summary(ArticlePage *out, uint32_t id, const ArticleMetadata *article) {
    ArticleSummary *row = &out->rows[out->count++];
    row->id = id;
    row->board = article->board;
    row->parent = article->parent;
    memcpy(row->title, article->title, sizeof(row->title));
    memcpy(row->author, article->author, sizeof(row->author));
    row->created = article->created;
}

/* A skipped candidate consumes scan budget but no output row. LIST and
 * single-hit SCAN have different limits and do not use this page policy. */
static int page_has_room(const ArticlePage *page, unsigned scanned) {
    return page->count < sizeof(page->rows) / sizeof(page->rows[0]) && scanned < ARTICLE_SCAN_LIMIT;
}

static ArticleOutcome browse_notes(const ArticleActor *actor, uint32_t board, uint32_t root,
                                   uint32_t start, int descending, int unread, const char *query,
                                   int flat, ArticlePage *out) {
    ArticleOutcome result = article_check_board(actor, ARTICLE_MEMBER_ONLY, board);
    if (result != ARTICLE_OK) {
        return result;
    }
    ArticleMetadata entry;
    if (root) {
        int visible = visible_summary(root, board, &entry);
        if (visible < 0) {
            return ARTICLE_STORAGE;
        }
        if (!visible || entry.parent) {
            return ARTICLE_NOT_FOUND;
        }
    }
    uint32_t count = article_repository_count();
    if (count > CONTENT_ID_MAX) {
        return ARTICLE_STORAGE;
    }
    uint32_t id = page_start(start, descending, 1, count);
    for (unsigned scanned = 0; id && id <= count && page_has_room(out, scanned); scanned++) {
        int visible = visible_summary(id, board, &entry);
        if (visible < 0) {
            return ARTICLE_STORAGE;
        }
        uint32_t current = id;
        id = descending ? id - 1 : id + 1;
        if (!visible ||
            (!flat && (root ? (entry.root != root || !entry.parent) : entry.parent != 0))) {
            continue;
        }
        if (query && !strstr(entry.title, query)) {
            continue;
        }
        if (unread) {
            int seen = members_seen(actor->user, current);
            if (members_broken()) {
                return ARTICLE_READ_STATE_STORAGE;
            }
            if (seen) {
                continue;
            }
        }
        add_summary(out, current, &entry);
    }
    out->next = id <= count ? id : 0;
    return ARTICLE_OK;
}

ArticleOutcome article_browse_notes(const ArticleActor *actor, uint32_t board, uint32_t root,
                                    uint32_t start, int descending, int unread, const char *query,
                                    ArticlePage *out) {
    if (!out) {
        return ARTICLE_INVALID_READ;
    }
    memset(out, 0, sizeof(*out));
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result =
        browse_notes(actor, board, root, start, descending, unread, query, 0, out);
    return finish_page(result, out);
}

ArticleOutcome article_browse_board(const ArticleActor *actor, uint32_t board, uint32_t start,
                                    int descending, ArticlePage *out) {
    if (!out) {
        return ARTICLE_INVALID_READ;
    }
    memset(out, 0, sizeof(*out));
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = browse_notes(actor, board, 0, start, descending, 0, NULL, 1, out);
    return finish_page(result, out);
}

static ArticleOutcome ordered_thread(const ArticleActor *actor, uint32_t board, uint32_t root,
                                     uint32_t cursor, int descending, uint64_t since,
                                     uint64_t until, ArticleAccess access, ArticlePage *out) {
    ArticleOutcome result = article_check_board(actor, access, board);
    if (result != ARTICLE_OK) {
        return result;
    }
    ArticleMetadata entry;
    int ok = visible_summary(root, board, &entry);
    if (ok < 0) {
        return ARTICLE_STORAGE;
    }
    if (!ok || entry.parent) {
        return ARTICLE_OK;
    }
    uint32_t count = article_repository_count();
    if (count > CONTENT_ID_MAX) {
        return ARTICLE_STORAGE;
    }
    if (!entry.child) {
        count = root;
    }
    uint32_t id = page_start(cursor, descending, root, count);
    for (unsigned scanned = 0; id && id >= root && id <= count && page_has_room(out, scanned);
         scanned++) {
        uint32_t candidate = id;
        id = descending ? id - 1 : id + 1;
        ok = visible_summary(candidate, board, &entry);
        if (ok < 0) {
            return ARTICLE_STORAGE;
        }
        if (!ok || (candidate != root && entry.root != root)) {
            continue;
        }
        if (until && (!entry.created || entry.created < since || entry.created > until)) {
            continue;
        }
        add_summary(out, candidate, &entry);
    }
    out->next = id && id >= root && id <= count ? id : 0;
    return ARTICLE_OK;
}

ArticleOutcome article_vs_thread(const ArticleActor *actor, uint32_t board, uint32_t root,
                                 uint32_t cursor, int descending, uint64_t since, uint64_t until,
                                 ArticlePage *out) {
    if (!out) {
        return ARTICLE_INVALID_READ;
    }
    memset(out, 0, sizeof(*out));
    if (!root) {
        return ARTICLE_INVALID_CURSOR;
    }
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = ordered_thread(actor, board, root, cursor, descending, since, until,
                                           ARTICLE_MEMBER_ONLY, out);
    return finish_page(result, out);
}

ArticleOutcome article_append_page(const ArticleActor *actor, uint32_t board, uint32_t root,
                                   uint32_t cursor, ArticlePage *out) {
    if (!out) {
        return ARTICLE_INVALID_READ;
    }
    memset(out, 0, sizeof(*out));
    if (!root || (cursor && cursor < root)) {
        return ARTICLE_INVALID_CURSOR;
    }
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result =
        ordered_thread(actor, board, root, cursor, 0, 0, 0, ARTICLE_ALLOW_GUEST, out);
    return finish_page(result, out);
}

/* LIST counts the entire visible board and resumes at the sixth visible ID. */
static ArticleOutcome list_visible(uint32_t board, uint32_t id, uint32_t count, ArticlePage *out) {
    enum { LIST_ROWS = 5 };
    for (uint32_t n = 1; n <= count; n++) {
        ArticleMetadata article;
        int visible = visible_summary(n, board, &article);
        if (visible < 0) {
            return ARTICLE_STORAGE;
        }
        if (visible) {
            out->total++;
        }
    }
    for (; id <= count; id++) {
        ArticleMetadata article;
        int visible = visible_summary(id, board, &article);
        if (visible < 0) {
            return ARTICLE_STORAGE;
        }
        if (!visible) {
            continue;
        }
        if (out->count == LIST_ROWS) {
            break;
        }
        add_summary(out, id, &article);
    }
    out->next = id <= count ? id : 0;
    return ARTICLE_OK;
}

/* Move to the first indexed candidate at or after the requested ID.
 * Zero means exhaustion. A backwards or out-of-range result is a storage
 * failure. Each search still authorizes candidates before looking at bodies. */
static int seek_page_candidate(uint32_t *id, uint32_t count, const char *query) {
    uint32_t candidate = article_repository_search_next(*id, query);
    if (candidate && (candidate < *id || candidate > count)) {
        return 0;
    }
    *id = candidate;
    return 1;
}

/* SEARCH resumes at the first unscanned ID, even when this page is empty. */
static ArticleOutcome search_visible(uint32_t board, uint32_t id, uint32_t count, const char *query,
                                     ArticlePage *out) {
    if (id > count + 1) {
        return ARTICLE_INVALID_CURSOR;
    }
    for (unsigned scanned = 0; id <= count && page_has_room(out, scanned); id++, scanned++) {
        if (!seek_page_candidate(&id, count, query)) {
            return ARTICLE_STORAGE;
        }
        if (!id) {
            break;
        }
        ArticleMetadata article;
        int visible = visible_summary(id, board, &article);
        if (visible < 0) {
            return ARTICLE_STORAGE;
        }
        if (!visible) {
            continue;
        }
        if (!strstr(article.title, query)) {
            int matched = article_repository_body_contains(id, query);
            if (matched < 0) {
                return ARTICLE_STORAGE;
            }
            if (!matched) {
                continue;
            }
        }
        add_summary(out, id, &article);
    }
    out->next = id <= count ? id : 0;
    return ARTICLE_OK;
}

ArticleOutcome article_list(const ArticleActor *actor, uint32_t board, uint32_t start,
                            ArticlePage *out) {
    if (!out) {
        return ARTICLE_INVALID_READ;
    }
    memset(out, 0, sizeof(*out));
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = article_check_board(actor, ARTICLE_ALLOW_GUEST, board);
    if (result == ARTICLE_OK) {
        uint32_t count = article_repository_count();
        uint32_t id = start ? start : 1;
        result = count > CONTENT_ID_MAX ? ARTICLE_STORAGE : list_visible(board, id, count, out);
    }
    return finish_page(result, out);
}

ArticleOutcome article_search(const ArticleActor *actor, uint32_t board, uint32_t start,
                              const char *query, ArticlePage *out) {
    if (!out) {
        return ARTICLE_INVALID_READ;
    }
    memset(out, 0, sizeof(*out));
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = article_check_board(actor, ARTICLE_ALLOW_GUEST, board);
    if (result == ARTICLE_OK && !article_plain_text(query, ARTICLE_TITLE_BYTES)) {
        result = ARTICLE_INVALID_QUERY;
    }
    if (result == ARTICLE_OK) {
        uint32_t count = article_repository_count();
        uint32_t id = start ? start : 1;
        result =
            count > CONTENT_ID_MAX ? ARTICLE_STORAGE : search_visible(board, id, count, query, out);
    }
    return finish_page(result, out);
}

/* Multi-board candidates need a read check on their own board before visibility lookup.
 * Return -1 on storage failure, 0 for an excluded row, 1 for a visible row. */
static int scoped_summary(const ArticleActor *actor, uint32_t board, ArticleScope scope,
                          uint32_t id, ArticleMetadata *article) {
    if (!article_repository_find(id, article)) {
        return -1;
    }
    if ((scope == ARTICLE_HERE && article->board != board) ||
        (scope == ARTICLE_SUBTREE && !catalog_under(article->board, board)) ||
        !catalog_read(article->board, actor ? actor->user : 0)) {
        return 0;
    }
    int hidden = article_repository_unavailable(id);
    return hidden < 0 ? -1 : !hidden;
}

static ArticleOutcome news_articles(const ArticleActor *actor, uint32_t board, ArticleScope scope,
                                    uint32_t start, uint64_t since, uint64_t until, int unread,
                                    ArticlePage *out) {
    ArticleOutcome result = article_check_actor(actor, ARTICLE_ALLOW_GUEST);
    if (result != ARTICLE_OK) {
        return result;
    }
    if (scope != ARTICLE_HERE && scope != ARTICLE_ALL && scope != ARTICLE_SUBTREE) {
        return ARTICLE_INVALID_QUERY;
    }
    if (start > CONTENT_ID_MAX + 1) {
        return ARTICLE_INVALID_CURSOR;
    }
    uint32_t user = actor ? actor->user : 0;
    if (scope == ARTICLE_HERE && !catalog_read(board, user)) {
        return ARTICLE_BOARD_DENIED;
    }
    uint32_t count = article_repository_count();
    uint32_t id = start ? start : 1;
    if (count > CONTENT_ID_MAX) {
        return ARTICLE_STORAGE;
    }
    for (unsigned scanned = 0; id <= count && page_has_room(out, scanned); id++, scanned++) {
        ArticleMetadata article;
        int visible = scoped_summary(actor, board, scope, id, &article);
        if (visible < 0) {
            return ARTICLE_STORAGE;
        }
        if (!visible || !article.created || article.created < since ||
            (until && article.created > until)) {
            continue;
        }
        if (unread) {
            int seen = members_seen(user, id);
            if (members_broken()) {
                return ARTICLE_READ_STATE_STORAGE;
            }
            if (seen) {
                continue;
            }
        }
        add_summary(out, id, &article);
    }
    out->next = id <= count ? id : 0;
    return ARTICLE_OK;
}

ArticleOutcome article_news_filtered(const ArticleActor *actor, uint32_t board, ArticleScope scope,
                                     uint32_t start, uint64_t since, uint64_t until, int unread,
                                     ArticlePage *out) {
    if (!out) {
        return ARTICLE_INVALID_READ;
    }
    memset(out, 0, sizeof(*out));
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = news_articles(actor, board, scope, start, since, until, unread, out);
    return finish_page(result, out);
}

ArticleOutcome article_news(const ArticleActor *actor, uint32_t board, ArticleScope scope,
                            uint32_t start, uint64_t since, uint64_t until, ArticlePage *out) {
    return article_news_filtered(actor, board, scope, start, since, until, 0, out);
}

static ArticleOutcome validate_filter(const ArticleActor *actor, const ArticleFilter *filter) {
    ArticleOutcome result = article_check_actor(actor, ARTICLE_ALLOW_GUEST);
    if (result != ARTICLE_OK) {
        return result;
    }
    if (!filter) {
        return ARTICLE_INVALID_QUERY;
    }
    if (filter->scope == ARTICLE_HERE && !catalog_read(filter->board, actor ? actor->user : 0)) {
        return ARTICLE_BOARD_DENIED;
    }
    if ((filter->scope != ARTICLE_HERE && filter->scope != ARTICLE_ALL &&
         filter->scope != ARTICLE_SUBTREE) ||
        !article_plain_text(filter->query, ARTICLE_TITLE_BYTES) ||
        !article_plain_text(filter->author, ARTICLE_NAME_BYTES)) {
        return ARTICLE_INVALID_QUERY;
    }
    int known = !strcmp(filter->author, "*") || members_find(filter->author) != 0;
    if (members_broken()) {
        return ARTICLE_MEMBER_STORAGE;
    }
    return known ? ARTICLE_OK : ARTICLE_INVALID_QUERY;
}

/* -1 storage failure, 0 excluded, 1 visible exact match. */
static int filter_match(const ArticleActor *actor, const ArticleFilter *filter, uint32_t id,
                        ArticleMetadata *article) {
    int visible = scoped_summary(actor, filter->board, filter->scope, id, article);
    if (visible <= 0) {
        return visible;
    }
    if (strcmp(filter->author, "*") && strcmp(filter->author, article->author)) {
        return 0;
    }
    if (!strcmp(filter->query, "*") || strstr(article->title, filter->query)) {
        return 1;
    }
    return article_repository_body_contains(id, filter->query);
}

typedef struct {
    uint32_t first;
    uint32_t count;
} FilterRange;

static ArticleOutcome prepare_filter_range(const ArticleActor *actor, const ArticleFilter *filter,
                                           uint32_t start, int descending, FilterRange *range) {
    ArticleOutcome result = validate_filter(actor, filter);
    if (result != ARTICLE_OK) {
        return result;
    }
    uint32_t count = article_repository_count();
    uint32_t id = start ? start : 1;
    if (count > CONTENT_ID_MAX) {
        return ARTICLE_STORAGE;
    }
    if (descending && id > count) {
        id = count;
    }
    if (id > CONTENT_ID_MAX + 1) {
        return ARTICLE_INVALID_CURSOR;
    }
    range->first = id;
    range->count = count;
    return ARTICLE_OK;
}

static ArticleOutcome find_articles(const ArticleActor *actor, const ArticleFilter *filter,
                                    uint32_t start, ArticlePage *out) {
    FilterRange range;
    ArticleOutcome result = prepare_filter_range(actor, filter, start, 0, &range);
    if (result != ARTICLE_OK) {
        return result;
    }
    uint32_t id = range.first;
    const uint32_t count = range.count;
    for (unsigned scanned = 0; id <= count && page_has_room(out, scanned); id++, scanned++) {
        if (!seek_page_candidate(&id, count, filter->query)) {
            return ARTICLE_STORAGE;
        }
        if (!id) {
            break;
        }
        ArticleMetadata article;
        int match = filter_match(actor, filter, id, &article);
        if (match < 0) {
            return ARTICLE_STORAGE;
        }
        if (match) {
            add_summary(out, id, &article);
        }
    }
    out->next = id <= count ? id : 0;
    return ARTICLE_OK;
}

ArticleOutcome article_find(const ArticleActor *actor, const ArticleFilter *filter, uint32_t start,
                            ArticlePage *out) {
    if (!out) {
        return ARTICLE_INVALID_READ;
    }
    memset(out, 0, sizeof(*out));
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = find_articles(actor, filter, start, out);
    return finish_page(result, out);
}

ArticleOutcome article_board_titles(const ArticleActor *actor, uint32_t board, uint32_t start,
                                    const char *query, ArticlePage *out) {
    ArticleFilter filter = {board, ARTICLE_HERE, "*", query};
    ArticleOutcome status = query && *query ? article_find(actor, &filter, start, out)
                                            : article_browse_board(actor, board, start, 0, out);
    if (status != ARTICLE_OK) {
        return status;
    }
    for (unsigned i = 0; i < out->count; i++) {
        int seen = actor && actor->user && members_seen(actor->user, out->rows[i].id);
        if (members_broken()) {
            memset(out, 0, sizeof(*out));
            return ARTICLE_READ_STATE_STORAGE;
        }
        if (!seen) {
            out->unread_mask |= 1u << i;
        }
    }
    return ARTICLE_OK;
}

static ArticleOutcome scan_articles(const ArticleActor *actor, const ArticleFilter *filter,
                                    uint32_t start, int descending, ArticleScan *out) {
    FilterRange range;
    ArticleOutcome result = prepare_filter_range(actor, filter, start, descending, &range);
    if (result != ARTICLE_OK) {
        return result;
    }
    uint32_t id = range.first;
    const uint32_t count = range.count;
    for (; id && id <= count; id = descending ? id - 1 : id + 1) {
        uint32_t candidate = article_repository_search_ordered(id, filter->query, descending != 0);
        if (!candidate) {
            break;
        }
        if (candidate > count || (descending ? candidate > id : candidate < id)) {
            return ARTICLE_STORAGE;
        }
        id = candidate;
        ArticleMetadata article;
        int match = filter_match(actor, filter, id, &article);
        if (match < 0) {
            return ARTICLE_STORAGE;
        }
        if (!match) {
            continue;
        }
        out->article.id = id;
        out->article.board = article.board;
        out->article.parent = article.parent;
        memcpy(out->article.title, article.title, sizeof(out->article.title));
        if (descending) {
            out->next = id - 1;
        } else {
            out->next = id < count ? id + 1 : 0;
        }
        break;
    }
    return ARTICLE_OK;
}

ArticleOutcome article_scan(const ArticleActor *actor, const ArticleFilter *filter, uint32_t start,
                            int descending, ArticleScan *out) {
    if (!out) {
        return ARTICLE_INVALID_READ;
    }
    memset(out, 0, sizeof(*out));
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = scan_articles(actor, filter, start, descending, out);
    policy_context(NULL);
    if (result != ARTICLE_OK) {
        memset(out, 0, sizeof(*out));
    }
    return result;
}

ArticleOutcome article_flat_neighbour(const ArticleActor *actor, uint32_t board, uint32_t current,
                                      int backwards, ArticleSummary *out) {
    if (!out) {
        return ARTICLE_INVALID_READ;
    }
    memset(out, 0, sizeof(*out));
    if (!current || current > CONTENT_ID_MAX) {
        return ARTICLE_NOT_FOUND;
    }
    ArticleFilter filter = {.board = board, .scope = ARTICLE_HERE, .author = "*", .query = "*"};
    ArticleScan scan;
    if (backwards && current == 1) {
        policy_context(actor ? actor->board_grants : NULL);
        ArticleOutcome result = validate_filter(actor, &filter);
        policy_context(NULL);
        return result;
    }
    ArticleOutcome result =
        article_scan(actor, &filter, backwards ? current - 1 : current + 1, backwards, &scan);
    if (result == ARTICLE_OK) {
        *out = scan.article;
    }
    return result;
}

static ArticleOutcome unread_articles(const ArticleActor *actor, uint32_t board, uint32_t thread,
                                      uint32_t start, ArticleUnreadPage *out) {
    ArticleOutcome result = article_check_board(actor, ARTICLE_MEMBER_ONLY, board);
    if (result != ARTICLE_OK) {
        return result;
    }
    uint32_t count = article_repository_count();
    uint32_t root = 0;
    if (count > CONTENT_ID_MAX) {
        return ARTICLE_STORAGE;
    }
    if (thread) {
        ArticleMetadata article;
        if (!article_repository_find(thread, &article) || article.board != board) {
            return ARTICLE_NOT_FOUND;
        }
        root = article.root;
        if (!root || root > count) {
            return ARTICLE_STORAGE;
        }
    }
    for (uint32_t id = 1; id <= count; id++) {
        ArticleMetadata article;
        int visible = visible_summary(id, board, &article);
        if (visible < 0) {
            return ARTICLE_STORAGE;
        }
        if (!visible || (root && article.root != root)) {
            continue;
        }
        int seen = members_seen(actor->user, id);
        if (members_broken()) {
            return ARTICLE_READ_STATE_STORAGE;
        }
        if (seen) {
            continue;
        }
        out->total++;
        if (!out->first) {
            out->first = id;
        }
        if (id < start) {
            continue;
        }
        if (out->count == sizeof(out->rows) / sizeof(out->rows[0])) {
            if (!out->next) {
                out->next = id;
            }
            continue;
        }
        ArticleUnreadRow *row = &out->rows[out->count++];
        row->summary.id = id;
        row->summary.board = board;
        row->summary.parent = article.parent;
        memcpy(row->summary.title, article.title, sizeof(row->summary.title));
        row->root = article.root;
    }
    return ARTICLE_OK;
}

ArticleOutcome article_unread(const ArticleActor *actor, uint32_t board, uint32_t thread,
                              uint32_t start, ArticleUnreadPage *out) {
    if (!out) {
        return ARTICLE_INVALID_READ;
    }
    memset(out, 0, sizeof(*out));
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = unread_articles(actor, board, thread, start, out);
    policy_context(NULL);
    if (result != ARTICLE_OK) {
        memset(out, 0, sizeof(*out));
    }
    return result;
}
