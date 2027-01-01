#ifndef CATALOG_POLICY_CORE_H
#define CATALOG_POLICY_CORE_H
#include "catalog_core.h"
#include "board_policy.h"
#include "board_policy_repository.h"

/**
 * @file
 * @brief Single-worker management operations for board policy and access records.
 *
 * Inputs are borrowed for the call. Output storage must not overlap inputs.
 * Calls leave prompts, editor state, session grants and refresh decisions to
 * their owners. Writes check management access and prepare storage first.
 */

/**
 * @brief Read public policy settings without copying credential material.
 * @param[in] actor Session identity.
 * @param[in] board Target board ID.
 * @param[out] out Caller-owned snapshot, cleared on failure.
 * @return CATALOG_CORE_OK on success or the failure reason.
 */
CatalogOutcome catalog_policy_get(const CatalogActor *actor, uint32_t board,
                                  BoardPolicySettings *out);

/**
 * @brief Apply board options and then prune retained data.
 * @param[in] actor Session identity.
 * @param[in] board Target board ID.
 * @param[in] specification NUL-terminated option text for the policy parser.
 * @return CATALOG_CORE_NOT_EMPTY for a MENU change on a board with articles.
 *         A policy storage error may occur during pruning after a successful
 *         option write. Only CATALOG_CORE_OK confirms both steps.
 */
CatalogOutcome catalog_policy_set(const CatalogActor *actor, uint32_t board,
                                  const char *specification);

/**
 * @brief Check management access and policy availability before prompting.
 * @param[in] actor Session identity.
 * @param[in] board Target board ID.
 * @return CATALOG_CORE_OK if ready to prompt. This writes nothing and does
 *         not reserve permission for the subsequent password change.
 */
CatalogOutcome catalog_password_prepare(const CatalogActor *actor, uint32_t board);

/**
 * @brief Recheck authority and journal a password change.
 * @param[in] actor Session identity.
 * @param[in] board Target board ID.
 * @param[in] password Borrowed secret, never returned. An empty string clears the password.
 * @return CATALOG_CORE_OK on success, otherwise a preparation or policy storage error.
 */
CatalogOutcome catalog_password_set(const CatalogActor *actor, uint32_t board,
                                    const char *password);

/**
 * @brief Read the complete board guide without truncation.
 * @param[in] actor Session identity.
 * @param[in] board Target board ID.
 * @param[out] body Writable buffer, cleared on failure when provided.
 * @param[in] capacity Available bytes including the terminating NUL.
 * @return CATALOG_CORE_BUFFER if output storage is absent or insufficient.
 *         For a nonempty buffer, stored length is checked before copying.
 *         CATALOG_CORE_OK indicates a complete copy.
 */
CatalogOutcome catalog_information_get(const CatalogActor *actor, uint32_t board, char *body,
                                       size_t capacity);

/**
 * @brief Submit guide text and distinguish preparation errors from edit failures.
 * @param[in] actor Session identity.
 * @param[in] board Target board ID.
 * @param[in] body NUL-terminated guide text, at most BOARD_INFO_MAX bytes before the NUL.
 * @param[out] attempted Required flag. Set to one after authorization and format
 *             preparation, before validating text. It does not confirm a write.
 * @return CATALOG_CORE_OK after a successful write, CATALOG_CORE_INFO_LIMIT for
 *         rejected text, or the storage, identity or authorization failure.
 */
CatalogOutcome catalog_information_set(const CatalogActor *actor, uint32_t board, const char *body,
                                       int *attempted);

/**
 * @brief Read one board's retained access metadata in descending order.
 * The retention window is determined across the journal before applying the
 * page scan bound. Zero retention gives an empty window. Records may refer to
 * concealed articles. No article body or title is read.
 * @param[in] actor Session identity.
 * @param[in] board Target board ID.
 * @param[in] cursor Zero for newest, otherwise the prior page's next value.
 * @param[out] out Up to eight matching records from 256 display candidates.
 *             Cleared on failure. Follow a nonzero next even for an empty page.
 * @return CATALOG_CORE_OK on success, CATALOG_CORE_CURSOR for a position beyond
 *         the journal, or the authentication, authorization or storage failure.
 */
CatalogOutcome catalog_access_page(const CatalogActor *actor, uint32_t board, uint32_t cursor,
                                   BoardAccessPage *out);
#endif
