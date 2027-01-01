#ifndef ARTICLE_REPOSITORY_H
#define ARTICLE_REPOSITORY_H
#include <stdint.h>
#include <stddef.h>

/** @file
 * @brief Article storage operations for the single board worker.
 *
 * The worker serializes checks, journal updates and index publication.
 * UI and transport code must use the Core, which checks authorization and
 * visibility. Supply valid IDs unless a function documents range checks.
 * Strings are borrowed and NUL-terminated. Outputs belong to the caller.
 */

/** @brief Index metadata copied out of the SQLite-backed cache. */
typedef struct {
    uint32_t board;     /**< Current board ID. */
    uint32_t parent;    /**< Parent article ID, or zero for a root. */
    uint32_t body_size; /**< Body bytes excluding the terminating NUL. */
    uint32_t root;      /**< Thread root ID. */
    uint32_t depth;     /**< Nesting depth. */
    uint32_t child;     /**< First reply ID, or zero. */
    uint32_t next;      /**< Next sibling ID, or zero. */
    uint32_t prev;      /**< Previous sibling ID, or zero. */
    uint64_t created;   /**< Stored creation time, possibly zero. */
    char author[33];    /**< Displayed author, not proof of local origin. */
    char title[81];     /**< Current article title. */
} ArticleMetadata;

/** @brief Look up metadata without granting permission to read it.
 * @param id One-based article ID.
 * @param[out] out Independent copy on success.
 * @return One on success, zero for ID zero or an ID above the current count.
 */
int article_repository_find(uint32_t id, ArticleMetadata *out);

/** @brief Check effective concealment, including ancestor state.
 * @param id Article ID to check.
 * @return One if concealed, zero if visible, or -1 on a visibility or storage
 * failure. Discard the response if the worker reports a read failure.
 */
int article_repository_unavailable(uint32_t id);

/** @brief Look up link provenance, including unfinished import intents.
 * @param id Local article ID.
 * @return One for imported, zero for local, or -1 if origin cannot be established.
 */
int article_repository_imported(uint32_t id);

/** @brief Update the cached author and post counts after the durable A record.
 * @param id Article being reassigned.
 * @param user Validated member ID of the new author.
 * @param name Validated name fitting the author field.
 */
void article_repository_author_changed(uint32_t id, uint32_t user, const char *name);

/** @brief Persist the guest posting switch before the Core updates the catalog.
 * @param board Managed board ID.
 * @param enabled One to allow guest posts, zero to disallow them.
 * @return One if stored, zero on failure.
 */
int article_repository_guest_save(uint32_t board, unsigned enabled);

/** @brief Update the title and search index after the durable T record.
 * @param id Article being retitled.
 * @param title Validated title fitting the title field.
 */
void article_repository_title_changed(uint32_t id, const char *title);

/** @brief Copy the complete body after the Core checks access.
 * @param id One-based article ID.
 * @param[out] body Destination for the NUL-terminated text.
 * @param capacity Available bytes including the terminator.
 * @return One on success, zero for invalid ID, missing or short buffer, or read failure.
 */
int article_repository_body(uint32_t id, char *body, size_t capacity);

/** @brief Get the upper bound for article IDs in the worker.
 * @return Indexed count, including articles hidden from the caller.
 */
uint32_t article_repository_count(void);

/** @brief Select a forward search candidate without authorizing it.
 * @param start Inclusive lower bound.
 * @param query Validated search text up to 80 bytes. Below three characters use start itself.
 * @return Candidate at or above start, or zero at the end. Index errors fail closed.
 */
uint32_t article_repository_search_next(uint32_t start, const char *query);

/** @brief Select a SCAN candidate. The Core rechecks range, progress and visibility.
 * @param start Inclusive starting ID.
 * @param query Validated text with the bounds and fallback of article_repository_search_next().
 * @param descending Nonzero for an upper bound, zero for a lower bound.
 * @return Candidate in the requested direction, or zero at the end.
 */
uint32_t article_repository_search_ordered(uint32_t start, const char *query, int descending);

/** @brief Test for a literal substring after the Core checks ACLs and visibility.
 * @param id One-based article ID.
 * @param query Literal text to find.
 * @return One for a match, zero for no match, or -1 for invalid ID or read failure.
 */
int article_repository_body_contains(uint32_t id, const char *query);

/** @brief Advance depth first, including invisible nodes.
 * @param id Valid current article ID.
 * @return Next ID or zero at the end. Recheck board, root and visibility before display.
 */
uint32_t article_repository_tree_next(uint32_t id);

/** @brief Worker snapshot used in the same serialized job as a local append. */
typedef struct {
    unsigned version;     /**< Article journal version. */
    int members_required; /**< Whether membership is enabled. */
    int guest_allowed;    /**< Board exception queried only for a guest with membership enabled. */
    int storage_failed;   /**< Journal failure independent of the settings read. */
    uint32_t total_limit; /**< Global article cap, zero for unlimited. */
    uint32_t user_limit;  /**< Per-member post cap, zero for unlimited. */
    uint32_t user_posts;  /**< Current member count, zero for a guest. */
    size_t body_limit;    /**< Effective body limit in bytes. */
} ArticlePostingPolicy;

/** @brief Snapshot posting configuration and counters from storage.
 * @param board Target board ID.
 * @param user Current member ID, or zero for a guest.
 * @param[out] out Use only on success. Check version and storage_failed separately.
 * @return One if the settings store is healthy, zero on settings failure.
 */
int article_repository_posting_policy(uint32_t board, uint32_t user, ArticlePostingPolicy *out);

/** @brief Check capacity for one post without reserving space.
 * @param board Destination board ID.
 * @param size Body bytes excluding the terminator.
 * @return One if it fits, zero for insufficient capacity, or -1 for policy or extras failure.
 */
int article_repository_post_capacity(uint32_t board, size_t size);

/** @brief Append a local record after the Core validates lengths, ACLs and quotas.
 *
 * Journal sync precedes index publication, counter changes and acknowledgement.
 * This path accepts no remote identity or timestamp. Check storage before retrying
 * an uncertain write.
 * @param board Authorized destination board ID.
 * @param parent Parent ID, or zero for a new thread.
 * @param user Local member ID, or zero for a guest.
 * @param author Validated local display name.
 * @param title Validated title.
 * @param body Validated body.
 * @param[out] id Published ID on success, zero if unacknowledged.
 * @return One on publication, zero on journal failure.
 */
int article_repository_append(uint32_t board, uint32_t parent, uint32_t user, const char *author,
                              const char *title, const char *body, uint32_t *id);
#endif
