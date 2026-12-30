#include "article_core_internal.h"
#include "article_repository.h"
#include "members.h"
#include "catalog.h"
#include "board_policy.h"
#include "content_limits.h"
#include <string.h>

/* Every ArticlePage operation that installs board grants must finish here. */
static ArticleOutcome finish_page(ArticleOutcome result, ArticlePage *out) {
    return article_finish_output(result, out, sizeof(*out));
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

/* A direct page selector must be a visible base article. The caller
 * decides whether a missing base means an empty page or a lookup error. */
static ArticleOutcome visible_root(uint32_t id, uint32_t board, ArticleMetadata *entry) {
    int visible = visible_summary(id, board, entry);
    if (visible < 0) {
        return ARTICLE_STORAGE;
    }
    return visible && !entry->parent ? ARTICLE_OK : ARTICLE_NOT_FOUND;
}

static void add_summary(ArticlePage *out, uint32_t id, const ArticleMetadata *article) {
    ArticleSummary *row = &out->rows[out->count++];
    article_copy_summary(row, id, article);
    memcpy(row->author, article->author, sizeof(row->author));
    row->created = article->created;
}

/* Called only after visibility and query checks. A skipped row still
 * consumes scan budget. An unrestricted page never reads member state. */
static ArticleOutcome add_by_read_state(ArticlePage *out, uint32_t id,
                                        const ArticleMetadata *article, uint32_t user,
                                        int unread_only) {
    if (unread_only) {
        int seen;
        ArticleOutcome result = article_lookup_seen(user, id, &seen);
        if (result != ARTICLE_OK) {
            return result;
        }
        if (seen) {
            return ARTICLE_OK;
        }
    }
    add_summary(out, id, article);
    return ARTICLE_OK;
}

/* A skipped candidate consumes scan budget but no output row. LIST and
 * single-hit SCAN have different limits and do not use this page policy. */
static int page_has_room(const ArticlePage *page, unsigned scanned) {
    return page->count < sizeof(page->rows) / sizeof(page->rows[0]) && scanned < ARTICLE_SCAN_LIMIT;
}

/* Only for contiguous ID ranges. SEARCH and FIND advance through an index. */
typedef struct {
    uint32_t next;
    uint32_t end;
    int descending;
    unsigned scanned;
} PageScan;

static PageScan page_scan(uint32_t cursor, int descending, uint32_t first, uint32_t last) {
    if (descending && (!cursor || cursor > last)) {
        cursor = last;
    } else if (!cursor) {
        cursor = first;
    }
    return (PageScan){.next = cursor >= first && cursor <= last ? cursor : 0,
                      .end = descending ? first : last,
                      .descending = descending};
}

/* Leave the first unexamined ID in next, even if no rows matched. */
static uint32_t page_candidate(PageScan *scan, const ArticlePage *page) {
    uint32_t id = scan->next;
    if (!id || !page_has_room(page, scan->scanned)) {
        return 0;
    }
    scan->scanned++;
    scan->next = id == scan->end ? 0 : (scan->descending ? id - 1 : id + 1);
    return id;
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
        result = visible_root(root, board, &entry);
        if (result != ARTICLE_OK) {
            return result;
        }
    }
    uint32_t count;
    if (!article_scan_count(&count)) {
        return ARTICLE_STORAGE;
    }
    PageScan scan = page_scan(start, descending, 1, count);
    uint32_t current;
    while ((current = page_candidate(&scan, out)) != 0) {
        int visible = visible_summary(current, board, &entry);
        if (visible < 0) {
            return ARTICLE_STORAGE;
        }
        if (!visible ||
            (!flat && (root ? (entry.root != root || !entry.parent) : entry.parent != 0))) {
            continue;
        }
        if (query && !strstr(entry.title, query)) {
            continue;
        }
        result = add_by_read_state(out, current, &entry, actor->user, unread);
        if (result != ARTICLE_OK) {
            return result;
        }
    }
    out->next = scan.next;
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
    result = visible_root(root, board, &entry);
    if (result != ARTICLE_OK) {
        return result == ARTICLE_NOT_FOUND ? ARTICLE_OK : result;
    }
    uint32_t count;
    if (!article_scan_count(&count)) {
        return ARTICLE_STORAGE;
    }
    if (!entry.child) {
        count = root;
    }
    PageScan scan = page_scan(cursor, descending, root, count);
    uint32_t candidate;
    while ((candidate = page_candidate(&scan, out)) != 0) {
        int ok = visible_summary(candidate, board, &entry);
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
    out->next = scan.next;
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

/* Only for visible candidates. A title hit avoids a body lookup, including its errors. */
static int literal_match(uint32_t id, const ArticleMetadata *article, const char *query) {
    if (strstr(article->title, query)) {
        return 1;
    }
    return article_repository_body_contains(id, query);
}

/* SEARCH treats '*' literally and checks board access once before the scan.
 * FIND permits wildcards and checks read access on each candidate board. */
typedef enum { BOARD_LITERAL, SCOPED_FILTER } MatchPolicy;

static int filter_match(const ArticleActor *actor, const ArticleFilter *filter, uint32_t id,
                        ArticleMetadata *article);

static int board_literal_match(const ArticleFilter *filter, uint32_t id, ArticleMetadata *article) {
    int visible = visible_summary(id, filter->board, article);
    return visible <= 0 ? visible : literal_match(id, article, filter->query);
}

/* First unscanned ID is the continuation even for a page with no matches.
 * Initial cursor validation is specific to each caller. */
static ArticleOutcome indexed_page(const ArticleActor *actor, const ArticleFilter *filter,
                                   MatchPolicy policy, uint32_t id, uint32_t count,
                                   ArticlePage *out) {
    for (unsigned scanned = 0; id <= count && page_has_room(out, scanned); id++, scanned++) {
        if (!seek_page_candidate(&id, count, filter->query)) {
            return ARTICLE_STORAGE;
        }
        if (!id) {
            break;
        }
        ArticleMetadata article;
        int match = policy == BOARD_LITERAL ? board_literal_match(filter, id, &article)
                                            : filter_match(actor, filter, id, &article);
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

typedef enum { LIST_BOARD, SEARCH_BOARD } BoardPageKind;

/* A missing SEARCH query must fail validation, never select LIST. */
static ArticleOutcome board_page(const ArticleActor *actor, uint32_t board, uint32_t start,
                                 BoardPageKind kind, const char *query, ArticlePage *out) {
    if (!out) {
        return ARTICLE_INVALID_READ;
    }
    memset(out, 0, sizeof(*out));
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = article_check_board(actor, ARTICLE_ALLOW_GUEST, board);
    if (result != ARTICLE_OK) {
        return finish_page(result, out);
    }
    if (kind == SEARCH_BOARD && !article_plain_text(query, ARTICLE_TITLE_BYTES)) {
        return finish_page(ARTICLE_INVALID_QUERY, out);
    }
    uint32_t count;
    if (!article_scan_count(&count)) {
        return finish_page(ARTICLE_STORAGE, out);
    }
    uint32_t id = start ? start : 1;
    if (kind == SEARCH_BOARD) {
        if (id > count + 1) {
            return finish_page(ARTICLE_INVALID_CURSOR, out);
        }
        ArticleFilter filter = {.board = board, .scope = ARTICLE_HERE, .query = query};
        result = indexed_page(actor, &filter, BOARD_LITERAL, id, count, out);
    } else {
        result = list_visible(board, id, count, out);
    }
    return finish_page(result, out);
}

ArticleOutcome article_list(const ArticleActor *actor, uint32_t board, uint32_t start,
                            ArticlePage *out) {
    return board_page(actor, board, start, LIST_BOARD, NULL, out);
}

ArticleOutcome article_search(const ArticleActor *actor, uint32_t board, uint32_t start,
                              const char *query, ArticlePage *out) {
    return board_page(actor, board, start, SEARCH_BOARD, query, out);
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

static int valid_scope(ArticleScope scope) {
    return scope == ARTICLE_HERE || scope == ARTICLE_ALL || scope == ARTICLE_SUBTREE;
}

/* NEWS validates the cursor before checking a single-board grant.
 * Multi-board scans still authorize each candidate in scoped_summary. */
static ArticleOutcome prepare_news_scan(const ArticleActor *actor, uint32_t board,
                                        ArticleScope scope, uint32_t start, PageScan *scan) {
    ArticleOutcome result = article_check_actor(actor, ARTICLE_ALLOW_GUEST);
    if (result != ARTICLE_OK) {
        return result;
    }
    if (!valid_scope(scope)) {
        return ARTICLE_INVALID_QUERY;
    }
    if (start > CONTENT_ID_MAX + 1) {
        return ARTICLE_INVALID_CURSOR;
    }
    uint32_t user = actor ? actor->user : 0;
    if (scope == ARTICLE_HERE && !catalog_read(board, user)) {
        return ARTICLE_BOARD_DENIED;
    }
    uint32_t count;
    if (!article_scan_count(&count)) {
        return ARTICLE_STORAGE;
    }
    *scan = page_scan(start, 0, 1, count);
    return ARTICLE_OK;
}

static ArticleOutcome news_articles(const ArticleActor *actor, uint32_t board, ArticleScope scope,
                                    uint32_t start, uint64_t since, uint64_t until, int unread,
                                    ArticlePage *out) {
    PageScan scan;
    ArticleOutcome result = prepare_news_scan(actor, board, scope, start, &scan);
    if (result != ARTICLE_OK) {
        return result;
    }
    uint32_t user = actor ? actor->user : 0;
    uint32_t id;
    while ((id = page_candidate(&scan, out)) != 0) {
        ArticleMetadata article;
        int visible = scoped_summary(actor, board, scope, id, &article);
        if (visible < 0) {
            return ARTICLE_STORAGE;
        }
        if (!visible || !article.created || article.created < since ||
            (until && article.created > until)) {
            continue;
        }
        result = add_by_read_state(out, id, &article, user, unread);
        if (result != ARTICLE_OK) {
            return result;
        }
    }
    out->next = scan.next;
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
    if (!valid_scope(filter->scope) || !article_plain_text(filter->query, ARTICLE_TITLE_BYTES) ||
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
    if (!strcmp(filter->query, "*")) {
        return 1;
    }
    return literal_match(id, article, filter->query);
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
    uint32_t count;
    uint32_t id = start ? start : 1;
    if (!article_scan_count(&count)) {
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
    return indexed_page(actor, filter, SCOPED_FILTER, range.first, range.count, out);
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
        /* Guest title searches skip the lookup but still check store health. */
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
        article_copy_summary(&out->article, id, &article);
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
    return article_finish_output(result, out, sizeof(*out));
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

/* The total and first unread ID cover the entire selection, including
 * matches before the requested start and after the page fills. */
static void add_unread_match(ArticleUnreadPage *out, uint32_t start, uint32_t id,
                             const ArticleMetadata *article) {
    out->total++;
    if (!out->first) {
        out->first = id;
    }
    if (id < start) {
        return;
    }
    if (out->count == sizeof(out->rows) / sizeof(out->rows[0])) {
        if (!out->next) {
            out->next = id;
        }
        return;
    }
    ArticleUnreadRow *row = &out->rows[out->count++];
    article_copy_summary(&row->summary, id, article);
    row->root = article->root;
}

static ArticleOutcome unread_articles(const ArticleActor *actor, uint32_t board, uint32_t thread,
                                      uint32_t start, ArticleUnreadPage *out) {
    ArticleOutcome result = article_check_board(actor, ARTICLE_MEMBER_ONLY, board);
    if (result != ARTICLE_OK) {
        return result;
    }
    uint32_t count;
    uint32_t root = 0;
    if (!article_scan_count(&count)) {
        return ARTICLE_STORAGE;
    }
    if (thread) {
        result = article_thread_root(board, thread, count, &root);
        if (result != ARTICLE_OK) {
            return result;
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
        int seen;
        ArticleOutcome state = article_lookup_seen(actor->user, id, &seen);
        if (state != ARTICLE_OK) {
            return state;
        }
        if (seen) {
            continue;
        }
        add_unread_match(out, start, id, &article);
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
    return article_finish_output(result, out, sizeof(*out));
}
