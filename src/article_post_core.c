#include "article_core_internal.h"
#include "article_repository.h"
#include "members.h"
#include "catalog.h"
#include "board_policy.h"
#include "content_limits.h"
#include "store_limits.h"
#include <string.h>

static ArticleOutcome check_parent(uint32_t board, uint32_t parent) {
    if (!parent) {
        return ARTICLE_OK;
    }
    ArticleMetadata article;
    if (!article_find_on_board(board, parent, &article)) {
        return ARTICLE_NOT_FOUND;
    }
    return article_require_visible(parent);
}

static ArticleOutcome posting_access(const ArticleActor *actor, uint32_t board, uint32_t parent,
                                     ArticlePostingPolicy *rules) {
    ArticleOutcome result = article_check_board(actor, ARTICLE_ALLOW_GUEST, board);
    if (result != ARTICLE_OK) {
        return result;
    }
    uint32_t user = actor ? actor->user : 0;
    if (!article_repository_posting_policy(board, user, rules) || rules->version < 1 ||
        rules->version > 4) {
        return ARTICLE_STORAGE;
    }
    if (rules->members_required && !user && !rules->guest_allowed) {
        return ARTICLE_LOGIN_REQUIRED;
    }
    result = check_parent(board, parent);
    if (result != ARTICLE_OK) {
        return result;
    }
    if (!catalog_write(board, user)) {
        return ARTICLE_POSTING_DENIED;
    }
    if (rules->version < 4 && board != 1) {
        return ARTICLE_LEGACY_BOARDS;
    }
    return ARTICLE_OK;
}

ArticleOutcome article_prepare_post(const ArticleActor *actor, uint32_t board, uint32_t parent) {
    ArticlePostingPolicy rules;
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = posting_access(actor, board, parent, &rules);
    policy_context(NULL);
    return result;
}

/* Only the final post checks limits. Report the configured byte limit first,
 * then count quotas, then the repository's capacity or storage failure. */
static ArticleOutcome post_capacity(const ArticlePostingPolicy *rules, uint32_t board,
                                    uint32_t user, uint32_t count, size_t body_bytes) {
    if (body_bytes > rules->body_limit) {
        return ARTICLE_BODY_LIMIT;
    }
    if (count >= CONTENT_ID_MAX || (rules->total_limit && count >= rules->total_limit) ||
        (user && rules->user_limit && rules->user_posts >= rules->user_limit)) {
        return ARTICLE_FULL;
    }
    int fits = article_repository_post_capacity(board, body_bytes);
    if (fits < 0) {
        return ARTICLE_STORAGE;
    }
    return fits ? ARTICLE_OK : ARTICLE_FULL;
}

/* Only a successful final check may supply an author and expected ID.
 * The worker appends immediately, while the borrowed name and snapshot
 * still belong to this operation. This is not a reserved article ID. */
typedef struct {
    uint32_t user;
    uint32_t expected_id;
    const char *author;
} LocalAppend;

static ArticleOutcome prepare_local_append(const ArticleActor *actor, uint32_t board,
                                           uint32_t parent, const char *guest_name,
                                           const char *title, const char *body, LocalAppend *out) {
    ArticlePostingPolicy rules;
    ArticleOutcome result = posting_access(actor, board, parent, &rules);
    if (result != ARTICLE_OK) {
        return result;
    }
    if (rules.members_required && rules.version < 3) {
        return ARTICLE_LEGACY_MEMBERS;
    }
    if (rules.storage_failed) {
        return ARTICLE_POST_UNAVAILABLE;
    }
    uint32_t count = article_repository_count();
    uint32_t user = actor ? actor->user : 0;
    if (parent > count) {
        return ARTICLE_NOT_FOUND;
    }
    size_t body_bytes = article_text_length(body, CONTENT_BODY);
    result = post_capacity(&rules, board, user, count, body_bytes);
    if (result != ARTICLE_OK) {
        return result;
    }
    if (!article_plain_text(title, ARTICLE_TITLE_BYTES) || !body_bytes ||
        body_bytes > CONTENT_BODY) {
        return ARTICLE_INVALID_DRAFT;
    }
    if (body_bytes > 1024 && rules.version != 4) {
        return ARTICLE_LEGACY_BODY;
    }
    const char *author = user ? members_name(user) : guest_name;
    if (!author || !*author) {
        author = "guest";
    }
    if (!article_plain_text(author, ARTICLE_NAME_BYTES)) {
        return ARTICLE_INVALID_DRAFT;
    }
    *out = (LocalAppend){.user = user, .expected_id = count + 1, .author = author};
    return ARTICLE_OK;
}

ArticleOutcome article_post(const ArticleActor *actor, uint32_t board, uint32_t parent,
                            const char *guest_name, const char *title, const char *body,
                            uint32_t *out_id) {
    if (!out_id) {
        return ARTICLE_INVALID_DRAFT;
    }
    *out_id = 0;
    policy_context(actor ? actor->board_grants : NULL);
    LocalAppend append;
    ArticleOutcome result = prepare_local_append(actor, board, parent, guest_name, title, body,
                                                 &append);
    if (result == ARTICLE_OK) {
        uint32_t id = 0;
        if (!article_repository_append(board, parent, append.user, append.author, title, body, &id) ||
            id != append.expected_id) {
            result = ARTICLE_POST_UNCERTAIN;
        } else {
            *out_id = id;
        }
    }
    return article_finish_output(result, out_id, sizeof(*out_id));
}

typedef enum { DRAFT_STATUS, DRAFT_RESUME, DRAFT_SAVE, DRAFT_REMOVE } DraftAction;

/* The worker borrows title and body only for DRAFT_SAVE. The revision is
 * checked by the member store on both save and removal. */
typedef struct {
    DraftAction action;
    uint32_t board, parent, expected;
    const char *title, *body;
} DraftRequest;

static ArticleOutcome draft_store_result(int status) {
    if (status == 1) {
        return ARTICLE_OK;
    }
    return status == 0 ? ARTICLE_DRAFT_CONFLICT : ARTICLE_MEMBER_STORAGE;
}

static ArticleOutcome save_draft_text(uint32_t user, const DraftRequest *request,
                                      MemberDraft *draft, uint32_t *revision) {
    /* A draft may have an empty body, but still needs a title. Only the
     * local copy changes until both fields fit and the revision matches. */
    if (!bounded_text_copy(draft->title, sizeof(draft->title), request->title) || !*draft->title ||
        !bounded_text_copy(draft->body, sizeof(draft->body), request->body)) {
        return ARTICLE_INVALID_DRAFT;
    }
    int ok = members_store_draft(user, draft, request->expected, 0, revision);
    return draft_store_result(ok);
}

static ArticleOutcome resume_draft_text(const MemberDraft *draft, ArticleDraftView *out, char *text,
                                        size_t capacity) {
    size_t length = article_text_length(draft->body, CONTENT_BODY);
    if (length > CONTENT_BODY) {
        return ARTICLE_MEMBER_STORAGE;
    }
    if (!text || capacity <= length) {
        return ARTICLE_BUFFER_TOO_SMALL;
    }
    out->board = draft->board;
    out->parent = draft->parent;
    out->revision = draft->revision;
    memcpy(out->title, draft->title, sizeof(out->title));
    memcpy(text, draft->body, length + 1);
    return ARTICLE_OK;
}

static ArticleOutcome saved_draft(const ArticleActor *actor, const DraftRequest *request,
                                  ArticleDraftView *out, char *text, size_t capacity) {
    ArticleOutcome result = article_check_actor(actor, ARTICLE_MEMBER_ONLY);
    if (result != ARTICLE_OK) {
        return result;
    }
    MemberDraft draft = {0};
    int exists = members_draft(actor->user, &draft);
    /* A failed/partial body read must not look like an absent saved copy. */
    if (members_broken()) {
        return ARTICLE_MEMBER_STORAGE;
    }
    /* Status and removal remain available after losing access to the old board. */
    if (request->action == DRAFT_STATUS) {
        if (exists) {
            out->revision = draft.revision;
        }
        return ARTICLE_OK;
    }
    if (request->action == DRAFT_REMOVE) {
        int ok = members_store_draft(actor->user, &draft, request->expected, 1, &out->revision);
        return draft_store_result(ok);
    }
    /* Resume checks the stored target. Replacement checks only the new target. */
    if (request->action == DRAFT_SAVE) {
        draft.board = request->board;
        draft.parent = request->parent;
    } else if (!exists) {
        return ARTICLE_OK;
    }
    if (!catalog_read(draft.board, actor->user) || !catalog_write(draft.board, actor->user)) {
        return ARTICLE_BOARD_DENIED;
    }
    result = check_parent(draft.board, draft.parent);
    if (result != ARTICLE_OK) {
        return result;
    }
    if (request->action == DRAFT_SAVE) {
        return save_draft_text(actor->user, request, &draft, &out->revision);
    }
    return resume_draft_text(&draft, out, text, capacity);
}

static ArticleOutcome draft_call(const ArticleActor *actor, const DraftRequest *request,
                                 ArticleDraftView *out, char *text, size_t capacity) {
    if (text && capacity) {
        memset(text, 0, capacity);
    }
    if (!out) {
        return ARTICLE_INVALID_DRAFT;
    }
    memset(out, 0, sizeof(*out));
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = saved_draft(actor, request, out, text, capacity);
    return article_finish_text(result, out, sizeof(*out), text, capacity);
}

static ArticleOutcome draft_revision(const ArticleActor *actor, const DraftRequest *request,
                                     uint32_t *revision) {
    if (!revision) {
        return ARTICLE_INVALID_DRAFT;
    }
    ArticleDraftView view;
    ArticleOutcome result = draft_call(actor, request, &view, NULL, 0);
    *revision = view.revision;
    return result;
}

ArticleOutcome article_draft_status(const ArticleActor *actor, uint32_t *revision) {
    const DraftRequest request = {.action = DRAFT_STATUS};
    return draft_revision(actor, &request, revision);
}

ArticleOutcome article_draft_resume(const ArticleActor *actor, ArticleDraftView *out, char *body,
                                    size_t capacity) {
    const DraftRequest request = {.action = DRAFT_RESUME};
    return draft_call(actor, &request, out, body, capacity);
}

ArticleOutcome article_draft_save(const ArticleActor *actor, uint32_t board, uint32_t parent,
                                  const char *title, const char *body, uint32_t expected,
                                  uint32_t *revision) {
    const DraftRequest request = {.action = DRAFT_SAVE,
                                  .board = board,
                                  .parent = parent,
                                  .expected = expected,
                                  .title = title,
                                  .body = body};
    return draft_revision(actor, &request, revision);
}

ArticleOutcome article_draft_remove(const ArticleActor *actor, uint32_t expected,
                                    uint32_t *revision) {
    const DraftRequest request = {.action = DRAFT_REMOVE, .expected = expected};
    return draft_revision(actor, &request, revision);
}
