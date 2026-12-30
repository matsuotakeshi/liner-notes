#ifndef LINER_ARTICLE_CORE_INTERNAL_H
#define LINER_ARTICLE_CORE_INTERNAL_H
#include "article_core.h"
#include "bounded_text.h"
#include "article_repository.h"
#include "catalog.h"

/** Guest eligibility only. Board and content permissions still apply per operation. */
typedef enum { ARTICLE_MEMBER_ONLY, ARTICLE_ALLOW_GUEST } ArticleAccess;

enum { ARTICLE_SCAN_LIMIT = 256, ARTICLE_TITLE_BYTES = 80, ARTICLE_NAME_BYTES = 32 };

/**
 * @brief Release the current board grants and discard a partial result on error.
 * @param[in] result Outcome after the operation has finished using the grants.
 * @param[in,out] out Non-NULL result structure. The caller handles any separate text buffer.
 * @param[in] size Full result size in bytes, including unused rows.
 * @return The original outcome. Successful results are left intact.
 * @note Use only after installing a policy context, including a guest context.
 */
ArticleOutcome article_finish_output(ArticleOutcome result, void *out, size_t size);

/** Finish the result as in article_finish_output, then on failure clear the
 * separate caller-owned text buffer if present. Capacity is in bytes. */
ArticleOutcome article_finish_text(ArticleOutcome result, void *out, size_t size, char *text,
                                   size_t capacity);

/**
 * @brief Read the upper bound for a scan, leaving room for a one-past cursor.
 * @param[out] count Last article ID, or zero for an empty repository. Use only on success.
 * @return Nonzero for a representable bound. Posting limits are checked separately.
 */
int article_scan_count(uint32_t *count);

/**
 * @brief Check read state after scope and visibility checks, without marking the article.
 * @param[in] user User ID as selected by the caller's browsing policy.
 * @param[in] id Visible article ID.
 * @param[out] seen Set only on success. A storage failure must not count as unread.
 * @return ARTICLE_OK or ARTICLE_READ_STATE_STORAGE.
 */
ArticleOutcome article_lookup_seen(uint32_t user, uint32_t id, int *seen);

/**
 * @brief Copy the common fields of a visible article without adding list-only details.
 * @param[out] out Caller-owned, zero-initialized row. Author and date remain untouched.
 * @param[in] id Validated article ID.
 * @param[in] article Borrowed metadata after the caller's scope and visibility checks.
 */
void article_copy_summary(ArticleSummary *out, uint32_t id, const ArticleMetadata *article);

/**
 * @brief Check stores in the legacy error order, then revalidate session identity.
 * @param[in] actor Borrowed for this call. NULL or zero user denotes a guest.
 * @return First storage failure, revocation, or ARTICLE_OK. Guests have no epoch.
 * @note Use article_check_actor or article_check_board to enforce guest eligibility.
 */
ArticleOutcome article_identity_status(const ArticleActor *actor);

/**
 * @param[in] actor Borrowed identity, possibly NULL.
 * @param[in] access Whether a guest can attempt this operation.
 * @return First storage failure, login requirement, revocation, or ARTICLE_OK.
 */
static inline ArticleOutcome article_check_actor(const ArticleActor *actor, ArticleAccess access) {
    ArticleOutcome result = article_identity_status(actor);
    if (result != ARTICLE_OK) {
        return result;
    }
    if (access == ARTICLE_MEMBER_ONLY && (!actor || !actor->user)) {
        return ARTICLE_LOGIN_REQUIRED;
    }
    return ARTICLE_OK;
}

/**
 * @brief Check identity and then board read access within the active policy context.
 * @param[in] actor Borrowed session identity, possibly NULL for a guest.
 * @param[in] access Guest eligibility for the current operation.
 * @param[in] board Requested board ID.
 * @return Actor check result, ARTICLE_BOARD_DENIED, or ARTICLE_OK.
 * @note Operations that conceal an inaccessible ID as NOT_FOUND must check it separately.
 */
static inline ArticleOutcome article_check_board(const ArticleActor *actor, ArticleAccess access,
                                                 uint32_t board) {
    ArticleOutcome result = article_check_actor(actor, access);
    if (result != ARTICLE_OK) {
        return result;
    }
    return catalog_read(board, actor ? actor->user : 0) ? ARTICLE_OK : ARTICLE_BOARD_DENIED;
}

/**
 * @brief Find an article on the specified board without checking access or visibility.
 * @param[in] board Required board ID.
 * @param[in] id Article ID to look up.
 * @param[out] article Caller-owned metadata. Use only on success.
 * @return Nonzero on a match. Callers distinguish missing targets from broken links.
 */
static inline int article_find_on_board(uint32_t board, uint32_t id, ArticleMetadata *article) {
    return article_repository_find(id, article) && article->board == board;
}

/**
 * @brief Resolve a board-local thread reference after board admission.
 * @param board Required board ID.
 * @param target Root or reply selected by the caller.
 * @param count Validated article count for this scan.
 * @param root Output root ID, written only on success.
 * @return ARTICLE_NOT_FOUND for a missing target, ARTICLE_STORAGE for a broken root.
 * @note The reference selects a thread. Each reader checks visibility of the
 *       individual articles before returning them.
 */
static inline ArticleOutcome article_thread_root(uint32_t board, uint32_t target, uint32_t count,
                                                 uint32_t *root) {
    ArticleMetadata article;
    if (!article_find_on_board(board, target, &article)) {
        return ARTICLE_NOT_FOUND;
    }
    if (!article.root || article.root > count) {
        return ARTICLE_STORAGE;
    }
    *root = article.root;
    return ARTICLE_OK;
}

/**
 * @brief Distinguish hidden articles from storage failures after checking scope.
 * @param[in] id Existing article in the selected board.
 * @return ARTICLE_STORAGE on lookup failure, ARTICLE_HIDDEN if unavailable, else ARTICLE_OK.
 * @note The legacy mark selector intentionally coalesces these errors before login.
 */
static inline ArticleOutcome article_require_visible(uint32_t id) {
    int hidden = article_repository_unavailable(id);
    if (hidden < 0) {
        return ARTICLE_STORAGE;
    }
    return hidden ? ARTICLE_HIDDEN : ARTICLE_OK;
}

/** Return zero for NULL and limit + 1 for overlong text. Limits are bounded byte counts. */
static inline size_t article_text_length(const char *text, size_t limit) {
    return text ? bounded_text_length(text, limit + 1) : 0;
}

/** Nonempty title, name or search term with a byte limit and no ASCII controls. */
static inline int article_plain_text(const char *text, size_t max) {
    return text && *text && bounded_text_line(text, max);
}

#endif
