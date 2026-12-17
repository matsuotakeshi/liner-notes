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
    if (!article_repository_find(parent, &article) || article.board != board) {
        return ARTICLE_NOT_FOUND;
    }
    int hidden = article_repository_unavailable(parent);
    if (hidden < 0) {
        return ARTICLE_STORAGE;
    }
    return hidden ? ARTICLE_HIDDEN : ARTICLE_OK;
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

static ArticleOutcome post_local(const ArticleActor *actor, uint32_t board, uint32_t parent,
                                 const char *guest_name, const char *title, const char *body,
                                 uint32_t *out_id) {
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
    if (body_bytes > rules.body_limit) {
        return ARTICLE_BODY_LIMIT;
    }
    if (count >= CONTENT_ID_MAX || (rules.total_limit && count >= rules.total_limit) ||
        (user && rules.user_limit && rules.user_posts >= rules.user_limit)) {
        return ARTICLE_FULL;
    }
    int fits = article_repository_post_capacity(board, body_bytes);
    if (fits < 0) {
        return ARTICLE_STORAGE;
    }
    if (!fits) {
        return ARTICLE_FULL;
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
    uint32_t id = 0;
    if (!article_repository_append(board, parent, user, author, title, body, &id) ||
        id != count + 1) {
        return ARTICLE_POST_UNCERTAIN;
    }
    *out_id = id;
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
    ArticleOutcome result = post_local(actor, board, parent, guest_name, title, body, out_id);
    policy_context(NULL);
    if (result != ARTICLE_OK) {
        *out_id = 0;
    }
    return result;
}

typedef enum { DRAFT_STATUS, DRAFT_RESUME, DRAFT_SAVE, DRAFT_REMOVE } DraftAction;

static ArticleOutcome draft_store_result(int status) {
    if (status == 1) {
        return ARTICLE_OK;
    }
    return status == 0 ? ARTICLE_DRAFT_CONFLICT : ARTICLE_MEMBER_STORAGE;
}

static ArticleOutcome saved_draft(const ArticleActor *actor, DraftAction action, uint32_t board,
                                  uint32_t parent, const char *title, const char *body,
                                  uint32_t expected, ArticleDraftView *out, char *text,
                                  size_t capacity) {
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
    if (action == DRAFT_STATUS) {
        if (exists) {
            out->revision = draft.revision;
        }
        return ARTICLE_OK;
    }
    if (action == DRAFT_REMOVE) {
        int ok = members_store_draft(actor->user, &draft, expected, 1, &out->revision);
        return draft_store_result(ok);
    }
    if (action == DRAFT_SAVE) {
        draft.board = board;
        draft.parent = parent;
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
    if (action == DRAFT_SAVE) {
        size_t title_bytes = article_text_length(title, ARTICLE_TITLE_BYTES);
        size_t body_bytes = article_text_length(body, CONTENT_BODY);
        if (!title_bytes || title_bytes > ARTICLE_TITLE_BYTES || !body ||
            body_bytes > CONTENT_BODY) {
            return ARTICLE_INVALID_DRAFT;
        }
        memcpy(draft.title, title, title_bytes + 1);
        memcpy(draft.body, body, body_bytes + 1);
        int ok = members_store_draft(actor->user, &draft, expected, 0, &out->revision);
        return draft_store_result(ok);
    }
    size_t length = article_text_length(draft.body, CONTENT_BODY);
    if (length > CONTENT_BODY) {
        return ARTICLE_MEMBER_STORAGE;
    }
    if (!text || capacity <= length) {
        return ARTICLE_BUFFER_TOO_SMALL;
    }
    out->board = draft.board;
    out->parent = draft.parent;
    out->revision = draft.revision;
    memcpy(out->title, draft.title, sizeof(out->title));
    memcpy(text, draft.body, length + 1);
    return ARTICLE_OK;
}

static ArticleOutcome draft_call(const ArticleActor *actor, DraftAction action, uint32_t board,
                                 uint32_t parent, const char *title, const char *body,
                                 uint32_t expected, ArticleDraftView *out, char *text,
                                 size_t capacity) {
    if (text && capacity) {
        memset(text, 0, capacity);
    }
    if (!out) {
        return ARTICLE_INVALID_DRAFT;
    }
    memset(out, 0, sizeof(*out));
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result =
        saved_draft(actor, action, board, parent, title, body, expected, out, text, capacity);
    policy_context(NULL);
    if (result != ARTICLE_OK) {
        memset(out, 0, sizeof(*out));
        if (text && capacity) {
            memset(text, 0, capacity);
        }
    }
    return result;
}

ArticleOutcome article_draft_status(const ArticleActor *actor, uint32_t *revision) {
    if (!revision) {
        return ARTICLE_INVALID_DRAFT;
    }
    ArticleDraftView view;
    ArticleOutcome result = draft_call(actor, DRAFT_STATUS, 0, 0, NULL, NULL, 0, &view, NULL, 0);
    *revision = view.revision;
    return result;
}

ArticleOutcome article_draft_resume(const ArticleActor *actor, ArticleDraftView *out, char *body,
                                    size_t capacity) {
    return draft_call(actor, DRAFT_RESUME, 0, 0, NULL, NULL, 0, out, body, capacity);
}

ArticleOutcome article_draft_save(const ArticleActor *actor, uint32_t board, uint32_t parent,
                                  const char *title, const char *body, uint32_t expected,
                                  uint32_t *revision) {
    if (!revision) {
        return ARTICLE_INVALID_DRAFT;
    }
    ArticleDraftView view;
    ArticleOutcome result =
        draft_call(actor, DRAFT_SAVE, board, parent, title, body, expected, &view, NULL, 0);
    *revision = view.revision;
    return result;
}

ArticleOutcome article_draft_remove(const ArticleActor *actor, uint32_t expected,
                                    uint32_t *revision) {
    if (!revision) {
        return ARTICLE_INVALID_DRAFT;
    }
    ArticleDraftView view;
    ArticleOutcome result =
        draft_call(actor, DRAFT_REMOVE, 0, 0, NULL, NULL, expected, &view, NULL, 0);
    *revision = view.revision;
    return result;
}
