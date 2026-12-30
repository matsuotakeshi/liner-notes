#include "article_core_internal.h"
#include "article_repository.h"
#include "members.h"
#include "catalog.h"
#include "moderation.h"
#include "board_policy.h"
#include "extras.h"
#include "profile_store.h"
#include "content_limits.h"
#include <string.h>

ArticleOutcome article_finish_output(ArticleOutcome result, void *out, size_t size) {
    policy_context(NULL);
    if (result != ARTICLE_OK) {
        memset(out, 0, size);
    }
    return result;
}

ArticleOutcome article_finish_text(ArticleOutcome result, void *out, size_t size, char *text,
                                   size_t capacity) {
    article_finish_output(result, out, size);
    if (result != ARTICLE_OK && text && capacity) {
        memset(text, 0, capacity);
    }
    return result;
}

int article_scan_count(uint32_t *count) {
    *count = article_repository_count();
    return *count <= CONTENT_ID_MAX;
}

ArticleOutcome article_lookup_seen(uint32_t user, uint32_t id, int *seen) {
    int value = members_seen(user, id);
    if (members_broken()) {
        return ARTICLE_READ_STATE_STORAGE;
    }
    *seen = value;
    return ARTICLE_OK;
}

ArticleOutcome article_identity_status(const ArticleActor *actor) {
    if (members_broken()) {
        return ARTICLE_MEMBER_STORAGE;
    }
    if (moderation_broken()) {
        return ARTICLE_MODERATION_STORAGE;
    }
    if (policy_broken()) {
        return ARTICLE_POLICY_STORAGE;
    }
    if (extras_broken()) {
        return ARTICLE_EXTRAS_STORAGE;
    }
    if (!actor || !actor->user) {
        return ARTICLE_OK;
    }
    if (!members_name(actor->user) || moderation_session_revoked(actor->user, actor->epoch)) {
        return ARTICLE_REVOKED;
    }
    return ARTICLE_OK;
}

/* Lookup by global number conceals unreadable boards before returning any
 * metadata. The borrowed grants apply only to the catalog check. */
static int target_board_readable(const ArticleActor *actor, uint32_t board) {
    policy_context(actor ? actor->board_grants : NULL);
    int readable = catalog_read(board, actor ? actor->user : 0);
    policy_context(NULL);
    return readable;
}

ArticleOutcome article_check_selection(const ArticleActor *actor, uint32_t board, uint32_t id,
                                       ArticleSelection selection) {
    if (!target_board_readable(actor, board)) {
        return ARTICLE_BOARD_DENIED;
    }
    if (selection < ARTICLE_SELECT_BOARD || selection > ARTICLE_SELECT_MARK) {
        return ARTICLE_INVALID_READ;
    }
    if (selection == ARTICLE_SELECT_REQUIRED || (selection != ARTICLE_SELECT_BOARD && id)) {
        ArticleMetadata item;
        if (!article_find_on_board(board, id, &item)) {
            return ARTICLE_NOT_FOUND;
        }
        /* Explicit marks historically reject hidden targets before the login
         * check. A failed store still overrides the reply at job completion. */
        if (selection == ARTICLE_SELECT_MARK && article_repository_unavailable(id)) {
            return ARTICLE_HIDDEN;
        }
    }
    return article_check_actor(actor, ARTICLE_ALLOW_GUEST);
}

ArticleOutcome article_direct_board(const ArticleActor *actor, uint32_t id,
                                    ArticleDirectScope scope, uint32_t board, uint32_t root,
                                    uint32_t *destination) {
    if (!destination) {
        return ARTICLE_INVALID_READ;
    }
    *destination = 0;
    if (scope != ARTICLE_DIRECT_ANY && scope != ARTICLE_DIRECT_BOARD &&
        scope != ARTICLE_DIRECT_THREAD) {
        return ARTICLE_INVALID_READ;
    }
    ArticleMetadata item;
    if (!article_repository_find(id, &item) ||
        (scope != ARTICLE_DIRECT_ANY && item.board != board) ||
        (scope == ARTICLE_DIRECT_THREAD && item.root != root) ||
        !target_board_readable(actor, item.board)) {
        return ARTICLE_NOT_FOUND;
    }
    ArticleOutcome result = article_check_actor(actor, ARTICLE_ALLOW_GUEST);
    if (result == ARTICLE_OK) {
        *destination = item.board;
    }
    return result;
}

ArticleOutcome article_profile_author(const ArticleActor *actor, uint32_t id,
                                      ArticleProfileAuthor *out) {
    if (!out) {
        return ARTICLE_INVALID_READ;
    }
    memset(out, 0, sizeof(*out));
    if (!actor || !actor->user) {
        return ARTICLE_LOGIN_REQUIRED;
    }

    /* Z17 masks unavailable targets before profile lookup, even for moderators. */
    ArticleMetadata article;
    if (!id || id > article_repository_count() || article_repository_unavailable(id) ||
        !article_repository_find(id, &article) || !target_board_readable(actor, article.board)) {
        return ARTICLE_NOT_FOUND;
    }
    ArticleOutcome status = article_check_actor(actor, ARTICLE_MEMBER_ONLY);
    if (status != ARTICLE_OK) {
        return status;
    }
    size_t length = article_text_length(article.author, ARTICLE_NAME_BYTES);
    if (length > ARTICLE_NAME_BYTES) {
        return ARTICLE_NOT_FOUND;
    }
    memcpy(out->login, article.author, length);
    return ARTICLE_OK;
}

/* Called only for a visible or explicitly inspected article. Header requests
 * validate the stored size but never fetch a body. */
static ArticleOutcome read_visible_article(const ArticleMetadata *article, int hidden,
                                           int header_only, ArticleView *out, char *body,
                                           size_t capacity) {
    if (article->body_size > CONTENT_BODY) {
        return ARTICLE_STORAGE;
    }
    if (!header_only) {
        if (!body || capacity <= article->body_size) {
            return ARTICLE_BUFFER_TOO_SMALL;
        }
        if (!article_repository_body(out->id, body, capacity)) {
            return ARTICLE_STORAGE;
        }
    }
    out->state = ARTICLE_VISIBLE;
    out->inspected_hidden = hidden;
    out->root = article->root;
    out->created = article->created;
    out->body_size = article->body_size;
    memcpy(out->author, article->author, sizeof(out->author));
    memcpy(out->title, article->title, sizeof(out->title));
    return ARTICLE_OK;
}

static ArticleOutcome read_article(const ArticleActor *actor, uint32_t id, int inspect,
                                   uint32_t header_board, ArticleView *out, char *body,
                                   size_t capacity) {
    ArticleOutcome result = article_check_actor(actor, ARTICLE_ALLOW_GUEST);
    if (result != ARTICLE_OK) {
        return result;
    }
    uint32_t user = actor ? actor->user : 0;
    ArticleMetadata article;
    if (!article_repository_find(id, &article) || (header_board && article.board != header_board) ||
        !catalog_read(article.board, user)) {
        return ARTICLE_NOT_FOUND;
    }
    if (inspect && (!user || !catalog_manage(article.board, user))) {
        return ARTICLE_ADMIN_REQUIRED;
    }
    int hidden = article_repository_unavailable(id);
    if (hidden < 0) {
        return ARTICLE_STORAGE;
    }
    out->id = id;
    out->board = article.board;
    out->parent = article.parent;
    if (extras_removed(id)) {
        out->state = ARTICLE_WITHDRAWN;
        return ARTICLE_OK;
    }
    if (hidden && !inspect) {
        out->state = ARTICLE_CONCEALED;
        return ARTICLE_OK;
    }
    return read_visible_article(&article, hidden, header_board != 0, out, body, capacity);
}

ArticleOutcome article_header(const ArticleActor *actor, uint32_t board, uint32_t id,
                              ArticleView *out) {
    if (!out) {
        return ARTICLE_INVALID_READ;
    }
    memset(out, 0, sizeof(*out));
    if (!board) {
        return ARTICLE_INVALID_READ;
    }
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = read_article(actor, id, 0, board, out, NULL, 0);
    policy_context(NULL);
    if (result != ARTICLE_OK || out->state != ARTICLE_VISIBLE) {
        memset(out, 0, sizeof(*out));
    }
    return result;
}

ArticleOutcome article_read(const ArticleActor *actor, uint32_t id, int inspect, ArticleView *out,
                            char *body, size_t capacity) {
    if (body && capacity) {
        memset(body, 0, capacity);
    }
    if (!out) {
        return ARTICLE_INVALID_READ;
    }
    memset(out, 0, sizeof(*out));
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = read_article(actor, id, inspect, 0, out, body, capacity);
    return article_finish_text(result, out, sizeof(*out), body, capacity);
}

static uint32_t related_id(const ArticleMetadata *article, ArticleDirection direction) {
    switch (direction) {
    case ARTICLE_PARENT:
        return article->parent;
    case ARTICLE_CHILD:
        return article->child;
    case ARTICLE_NEXT:
        return article->next;
    case ARTICLE_PREVIOUS:
        return article->prev;
    }
    return 0;
}

void article_copy_summary(ArticleSummary *out, uint32_t id, const ArticleMetadata *article) {
    out->id = id;
    out->board = article->board;
    out->parent = article->parent;
    memcpy(out->title, article->title, sizeof(out->title));
}

/* One visit budget per request, shared by every root of the notes index.
 * Following a hidden link still consumes a visit. */
typedef struct {
    uint32_t board;
    uint32_t count;
    uint32_t visited;
} ThreadWalk;

static int begin_walk(ThreadWalk *walk, uint32_t board) {
    *walk = (ThreadWalk){.board = board};
    return article_scan_count(&walk->count);
}

/* Check the link budget and board here. Parent, root and visibility rules
 * depend on the type of navigation and are checked by the caller. */
static int follow_link(ThreadWalk *walk, uint32_t id, ArticleMetadata *article) {
    if (walk->visited >= walk->count || id > walk->count) {
        return 0;
    }
    walk->visited++;
    return article_find_on_board(walk->board, id, article);
}

static ArticleOutcome navigate_article(const ArticleActor *actor, uint32_t board, uint32_t current,
                                       ArticleDirection direction, ArticleSummary *out) {
    ArticleOutcome result = article_check_board(actor, ARTICLE_ALLOW_GUEST, board);
    if (result != ARTICLE_OK) {
        return result;
    }
    if (direction != ARTICLE_PARENT && direction != ARTICLE_CHILD && direction != ARTICLE_NEXT &&
        direction != ARTICLE_PREVIOUS) {
        return ARTICLE_INVALID_QUERY;
    }
    ThreadWalk walk;
    if (!begin_walk(&walk, board)) {
        return ARTICLE_STORAGE;
    }
    ArticleMetadata source;
    if (!current || current > walk.count || !article_find_on_board(board, current, &source)) {
        return ARTICLE_NOT_FOUND;
    }
    uint32_t target = related_id(&source, direction);
    uint32_t parent = direction == ARTICLE_CHILD ? current : source.parent;
    while (target) {
        ArticleMetadata article;
        if (target == current || !follow_link(&walk, target, &article) ||
            (direction != ARTICLE_PARENT && article.parent != parent)) {
            return ARTICLE_STORAGE;
        }
        result = article_require_visible(target);
        if (result == ARTICLE_OK) {
            article_copy_summary(out, target, &article);
            return ARTICLE_OK;
        }
        if (result != ARTICLE_HIDDEN) {
            return result;
        }
        /* For CHILD, skip hidden children along the sibling chain. */
        target = related_id(&article, direction == ARTICLE_CHILD ? ARTICLE_NEXT : direction);
    }
    return ARTICLE_OK;
}

ArticleOutcome article_navigate(const ArticleActor *actor, uint32_t board, uint32_t current,
                                ArticleDirection direction, ArticleSummary *out) {
    if (!out) {
        return ARTICLE_INVALID_READ;
    }
    memset(out, 0, sizeof(*out));
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = navigate_article(actor, board, current, direction, out);
    return article_finish_output(result, out, sizeof(*out));
}

typedef enum { THREAD_TREE, THREAD_INDEX } ThreadView;

static ArticleOutcome thread_entry(ThreadWalk *walk, ThreadView view, uint32_t root, uint32_t id,
                                   ArticleMetadata *article) {
    if (!follow_link(walk, id, article) || article->root != root) {
        return ARTICLE_STORAGE;
    }
    /* A tree page can resume at a descendant. Only the index validates
     * root/reply roles, even for entries which turn out to be hidden. */
    if (view == THREAD_INDEX && (id == root ? article->parent != 0 : article->parent == 0)) {
        return ARTICLE_STORAGE;
    }
    return article_require_visible(id);
}

static ArticleOutcome tree_articles(const ArticleActor *actor, uint32_t board, uint32_t target,
                                    uint32_t start, ArticleTreePage *out) {
    ArticleOutcome result = article_check_board(actor, ARTICLE_ALLOW_GUEST, board);
    if (result != ARTICLE_OK) {
        return result;
    }
    ThreadWalk walk;
    if (!begin_walk(&walk, board)) {
        return ARTICLE_STORAGE;
    }
    uint32_t root;
    result = article_thread_root(board, target, walk.count, &root);
    if (result != ARTICLE_OK) {
        return result;
    }
    uint32_t id = start ? start : root;
    ArticleMetadata article;
    if (id > walk.count || !article_find_on_board(board, id, &article) || article.root != root) {
        return ARTICLE_INVALID_CURSOR;
    }
    out->root = root;
    for (; id; id = article_repository_tree_next(id)) {
        result = thread_entry(&walk, THREAD_TREE, root, id, &article);
        if (result == ARTICLE_HIDDEN) {
            continue;
        }
        if (result != ARTICLE_OK) {
            return result;
        }
        for (unsigned i = 0; i < out->count; i++) {
            if (out->rows[i].summary.id == id) {
                return ARTICLE_STORAGE;
            }
        }
        if (out->count == sizeof(out->rows) / sizeof(out->rows[0])) {
            out->next = id;
            break;
        }
        ArticleTreeRow *row = &out->rows[out->count++];
        article_copy_summary(&row->summary, id, &article);
        row->depth = article.depth;
    }
    return ARTICLE_OK;
}

ArticleOutcome article_tree(const ArticleActor *actor, uint32_t board, uint32_t target,
                            uint32_t start, ArticleTreePage *out) {
    if (!out) {
        return ARTICLE_INVALID_READ;
    }
    memset(out, 0, sizeof(*out));
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = tree_articles(actor, board, target, start, out);
    return article_finish_output(result, out, sizeof(*out));
}

static ArticleOutcome mark_seen(const ArticleActor *actor, uint32_t board, uint32_t id, int seen) {
    ArticleOutcome result = article_check_board(actor, ARTICLE_MEMBER_ONLY, board);
    if (result != ARTICLE_OK) {
        return result;
    }
    ArticleMetadata article;
    if (!article_find_on_board(board, id, &article)) {
        return ARTICLE_NOT_FOUND;
    }
    result = article_require_visible(id);
    if (result != ARTICLE_OK) {
        return result;
    }
    return members_mark(actor->user, id, !!seen) ? ARTICLE_OK : ARTICLE_READ_STATE_STORAGE;
}

ArticleOutcome article_mark_seen(const ArticleActor *actor, uint32_t board, uint32_t id, int seen) {
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = mark_seen(actor, board, id, seen);
    policy_context(NULL);
    return result;
}

static ArticleOutcome note_summary(ThreadWalk *walk, uint32_t user, uint32_t root, uint64_t since,
                                   uint64_t until, ArticleNoteRow *row) {
    for (uint32_t id = root; id; id = article_repository_tree_next(id)) {
        ArticleMetadata article;
        ArticleOutcome result = thread_entry(walk, THREAD_INDEX, root, id, &article);
        if (result == ARTICLE_HIDDEN) {
            continue;
        }
        if (result != ARTICLE_OK) {
            return result;
        }
        if (id == root) {
            article_copy_summary(&row->summary, id, &article);
            row->created = article.created;
            memcpy(row->author, article.author, sizeof(row->author));
        } else {
            row->replies++;
        }
        if (id > row->latest) {
            row->latest = id;
            row->updated = article.created;
        }
        if (user && article.created >= since && (!until || article.created <= until)) {
            int seen;
            ArticleOutcome state = article_lookup_seen(user, id, &seen);
            if (state != ARTICLE_OK) {
                return state;
            }
            if (!seen) {
                row->unread++;
            }
        }
    }
    return ARTICLE_OK;
}

/* Total covers the entire filtered index. Count and next cover this
 * page only. Continue scanning after the first omitted root for totals
 * and late read failures, without replacing the continuation cursor. */
static void collect_note(ArticleNotesPage *out, uint32_t start, uint32_t id,
                         const ArticleNoteRow *row) {
    out->total++;
    if (id < start) {
        return;
    }
    if (out->count < sizeof(out->rows) / sizeof(out->rows[0])) {
        out->rows[out->count++] = *row;
    } else if (!out->next) {
        out->next = id;
    }
}

static ArticleOutcome notes_articles(const ArticleActor *actor, uint32_t board, uint32_t start,
                                     int unread_only, uint64_t since, uint64_t until,
                                     ArticleNotesPage *out) {
    ArticleAccess access = unread_only ? ARTICLE_MEMBER_ONLY : ARTICLE_ALLOW_GUEST;
    ArticleOutcome result = article_check_board(actor, access, board);
    if (result != ARTICLE_OK) {
        return result;
    }
    uint32_t user = actor ? actor->user : 0;
    ThreadWalk walk;
    if (!begin_walk(&walk, board)) {
        return ARTICLE_STORAGE;
    }
    out->unread_known = !!user;
    for (uint32_t id = 1; id <= walk.count; id++) {
        ArticleMetadata article;
        if (!article_repository_find(id, &article)) {
            return ARTICLE_STORAGE;
        }
        if (article.board != board || article.parent) {
            continue;
        }
        result = article_require_visible(id);
        if (result == ARTICLE_HIDDEN) {
            continue;
        }
        if (result != ARTICLE_OK) {
            return result;
        }
        ArticleNoteRow row = {0};
        result = note_summary(&walk, user, id, since, until, &row);
        if (result != ARTICLE_OK) {
            return result;
        }
        if (unread_only && !row.unread) {
            continue;
        }
        collect_note(out, start, id, &row);
    }
    return ARTICLE_OK;
}

static ArticleOutcome notes_page(const ArticleActor *actor, uint32_t board, uint32_t start,
                                 int unread_only, uint64_t since, uint64_t until,
                                 ArticleNotesPage *out) {
    if (!out) {
        return ARTICLE_INVALID_READ;
    }
    memset(out, 0, sizeof(*out));
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = notes_articles(actor, board, start, unread_only, since, until, out);
    return article_finish_output(result, out, sizeof(*out));
}

ArticleOutcome article_notes(const ArticleActor *actor, uint32_t board, uint32_t start,
                             int unread_only, ArticleNotesPage *out) {
    return notes_page(actor, board, start, unread_only, 0, 0, out);
}

ArticleOutcome article_notes_window(const ArticleActor *actor, uint32_t board, uint32_t start,
                                    uint64_t since, uint64_t until, ArticleNotesPage *out) {
    return notes_page(actor, board, start, 1, since, until, out);
}

static ArticleOutcome import_buffer(const ArticleActor *actor, uint32_t board, uint32_t id,
                                    char *scratch, size_t capacity) {
    ArticleOutcome result = article_check_actor(actor, ARTICLE_MEMBER_ONLY);
    if (result != ARTICLE_OK) {
        return result;
    }
    if (!scratch || !capacity) {
        return ARTICLE_BUFFER_TOO_SMALL;
    }
    if (profile_store_broken()) {
        return ARTICLE_STORAGE;
    }
    ArticleMetadata metadata;
    if (!article_find_on_board(board, id, &metadata)) {
        return ARTICLE_NOT_FOUND;
    }
    ArticleView view;
    memset(&view, 0, sizeof(view));
    result = read_article(actor, id, 0, 0, &view, scratch, capacity);
    if (result != ARTICLE_OK) {
        return result;
    }
    if (view.state != ARTICLE_VISIBLE) {
        return ARTICLE_NOT_FOUND;
    }
    size_t n = bounded_text_length(scratch, capacity);
    if (n == capacity || n != view.body_size) {
        return ARTICLE_STORAGE;
    }
    if (profile_set(actor->user, PROFILE_BUFFER, scratch) != 1 || profile_store_broken()) {
        return ARTICLE_STORAGE;
    }
    return ARTICLE_OK;
}

ArticleOutcome article_import_buffer(const ArticleActor *actor, uint32_t board, uint32_t id,
                                     char *scratch, size_t capacity) {
    if (scratch && capacity) {
        memset(scratch, 0, capacity);
    }
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = import_buffer(actor, board, id, scratch, capacity);
    policy_context(NULL);
    if (scratch && capacity) {
        memset(scratch, 0, capacity);
    }
    return result;
}
