#ifndef LINK_REPOSITORY_H
#define LINK_REPOSITORY_H
#include "link_core.h"

/**
 * @file
 * @brief Internal mapping and journal operations on the owning board worker.
 * The caller handles admission, policy and visibility. All input strings are
 * borrowed for the duration of each call.
 */

/**
 * @brief Check common storage before inspecting the link actor.
 * @return LINK_OK or the failing storage category.
 */
LinkOutcome link_repository_health(void);

/**
 * @brief Match the board's configured link account.
 * @param[in] board Local board number.
 * @param[in] user Local account number.
 * @return Nonzero for a matching nonzero account on a configured board.
 */
int link_repository_enabled(uint32_t board, uint32_t user);

/**
 * @brief Inspect the current article journal.
 * @return Journal version used by the worker.
 */
int link_repository_version(void);

/** @brief Mark feature storage broken on the worker. */
void link_repository_fail(void);

/**
 * @brief Find the next local article and any completed mapping.
 * @param[in] board Local board number.
 * @param[in] start First local article ID to consider.
 * @param[out] out Required raw metadata. Only consume on a row result.
 *                 Core must suppress non-live titles before presentation.
 * @return One for a row, zero at end, minus one on storage failure.
 */
int link_repository_next(uint32_t board, uint32_t start, LinkItem *out);

/**
 * @brief Copy a body after Core selects a live article.
 * @param[in] id Local article ID.
 * @param[out] out Separate caller buffer.
 * @param[in] capacity Available bytes including space for NUL.
 * @param[out] size Payload length excluding NUL. May be set even when too large.
 * @return One on complete copy, zero for bad arguments, short buffer or read failure.
 */
int link_repository_body(uint32_t id, char *out, size_t capacity, size_t *size);

/**
 * @brief Read one mapping. No matching row leaves both initial values intact.
 * @param[in] board Destination board.
 * @param[in] origin Remote origin identifier.
 * @param[in] key Remote article identifier.
 * @param[in,out] out Reference initialized to zero by the caller.
 * @param[in,out] done Initialize to one. A pending row sets it to zero.
 * @return One for a successful query including no row, zero on storage failure.
 */
int link_repository_lookup(uint32_t board, const char *origin, const char *key, LinkReference *out,
                           int *done);

/**
 * @brief Check local membership without applying access policy.
 * @param[in] id Local article ID.
 * @param[in] board Expected board.
 * @return Nonzero for a matching nonzero board.
 */
int link_repository_on_board(uint32_t id, uint32_t board);

/**
 * @brief Consult local withdrawal state.
 * @param[in] id Local article ID.
 * @return Nonzero for a removed article.
 */
int link_repository_removed(uint32_t id);

/**
 * @brief Compare immutable checkpoint fields, excluding the mutable title.
 * @param[in] id Local article ID.
 * @param[in] event Supplies the expected parent and creation time.
 * @param[in] alias Expected local author.
 * @param[in] hash Expected hexadecimal body digest.
 * @return One on match, minus one on body read failure, zero otherwise.
 */
int link_repository_matches(uint32_t id, const LinkEvent *event, const char *alias,
                            const char *hash);

/**
 * @brief Check a proposed import or append it to the local journal.
 * @param[in] actor Authenticated local account.
 * @param[in] event Validated event with local parent.
 * @param[in] alias Local author to store.
 * @param[in] validate_only Nonzero to predict the next ID without appending.
 * @param[out] id Required predicted or appended ID. Only use on LINK_OK.
 * @return LINK_OK on success or a posting outcome. Validation does not
 *         reserve an ID or guarantee that the subsequent append will succeed.
 */
LinkOutcome link_repository_post(const LinkActor *actor, const LinkEvent *event, const char *alias,
                                 int validate_only, uint32_t *id);

/**
 * @brief Record pending work before appending or updating a local article.
 * @param[in] actor Local account performing the import.
 * @param[in] event Successor to record.
 * @param[in] id Existing or predicted local article ID.
 * @param[in] alias Local author for a new mapping.
 * @param[in] hash Body digest for a new mapping.
 * @return One when the pending mapping was written, zero on failure.
 */
int link_repository_intent(const LinkActor *actor, const LinkEvent *event, uint32_t id,
                           const char *alias, const char *hash);

/**
 * @brief Validate configured boards and accounts, create the mapping table and recover.
 * @return One on success. Zero means the worker must not start.
 */
int link_repository_open(void);

/**
 * @brief Reconcile pending mappings in local article order.
 * A pending creation for the next ID can be discarded if the append never
 * happened. Previously completed entries remain committed on later failure.
 * @return One after exhausting pending entries, zero on the first failure.
 */
int link_repository_recover(void);

/**
 * @brief Compute the content check used by import and recovery, separate from peer authentication.
 * @param[in] body NUL-terminated article text.
 * @param[out] out Space for 64 lowercase hexadecimal digits and a terminator.
 * @return One on success, zero on digest failure.
 */
int link_content_hash(const char *body, char out[65]);
#endif
