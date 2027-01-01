#ifndef VAULT_QUERY_CORE_H
#define VAULT_QUERY_CORE_H
#include "vault_types.h"

/**
 * @file
 * @brief Synchronous vault queries on the owning worker.
 *
 * Resolve Principal through the trusted IdentityProvider on every request.
 * Clients must not supply capabilities. The repository applies current
 * read, board, password and audit rules. Queries return copies without
 * changing a session or rendering a protocol response. Keep borrowed inputs
 * separate from caller-owned outputs. Failure clears the entire output.
 */

/** @brief Search and news share pagination but validate different filters. */
typedef struct {
    uint32_t cursor;        /**< Zero to start, then the previous file page's next cursor. */
    const char *scope;      /**< NULL for all accessible files, empty for root. */
    const char *pattern;    /**< Required for search, ignored for news. */
    int check_scope;        /**< Require a successful board lookup before checking filters. */
    int news;               /**< Nonzero selects creation times instead of text search. */
    int date_valid;         /**< The caller accepted the news date. */
    int has_until;          /**< Apply the upper bound to each news page. */
    uint64_t since;         /**< Inclusive lower bound on creation time. */
    uint64_t until;         /**< Inclusive upper bound when has_until is set. */
    VaultSearchField field; /**< Fields to search when news is zero. */
} VaultQuery;

/** @brief One repository page after filtering. */
typedef struct {
    size_t count;  /**< Entries retained on this page. */
    uint32_t next; /**< Repository continuation, even if no entries remain here. */
    VaultEntry rows[VAULT_PAGE_ENTRIES];    /**< Visible file metadata. */
    uint64_t downloads[VAULT_PAGE_ENTRIES]; /**< Zero until the caller adds counts. */
} VaultQueryFiles;

/** @brief A complete batch selection within the active file and byte limits. */
typedef struct {
    size_t count;                 /**< Number of selected files. */
    uint64_t bytes;               /**< Total size of selected files. */
    uint32_t ids[BATCH_CAPACITY]; /**< Persistent IDs in search order. */
} VaultQueryMatch;

/** @brief A navigation target with a separate presentation label. */
typedef struct {
    char name[VAULT_CATEGORY_BYTES + 1];         /**< Full vault path. */
    char display[VAULT_BOARD_DISPLAY_BYTES + 1]; /**< Label or final path component. */
} VaultQueryChild;

/**
 * @brief Direct children from complete backend pages.
 * Seven already collected children plus eight on the final page can
 * produce fifteen results without losing the continuation cursor.
 */
typedef struct {
    size_t count;  /**< Number of direct children collected. */
    uint32_t next; /**< Cursor after the last complete board page. */
    VaultQueryChild rows[VAULT_CHILD_PAGE_ENTRIES]; /**< Children in listing order. */
} VaultQueryChildren;

/** @brief A file description with its transfer protocol. */
typedef struct {
    VaultEntry entry;                        /**< Visible file metadata. */
    char protocol[VAULT_PROTOCOL_BYTES + 1]; /**< Protocol reported for this file. */
} VaultQueryDetail;

/** @brief Visible boards and per-reader access flags. */
typedef struct {
    size_t count;                        /**< Number of board summaries. */
    uint32_t next;                       /**< Continuation in the sorted board list. */
    VaultBoard rows[VAULT_PAGE_ENTRIES]; /**< Board summaries. */
} VaultQueryBoards;

/** @brief Categories derived from visible files. */
typedef struct {
    size_t count;                           /**< Number of categories on this page. */
    uint32_t next;                          /**< File cursor for continuing the scan. */
    VaultCategory rows[VAULT_PAGE_ENTRIES]; /**< Categories and file counts. */
} VaultQueryCategories;

/** @brief Management audit page with its own event cursor. */
typedef struct {
    size_t count;                              /**< Number of events on this page. */
    uint32_t next;                             /**< Continuation in the event log. */
    VaultEvent rows[VAULT_AUDIT_PAGE_ENTRIES]; /**< Copied audit events. */
} VaultQueryAudit;

/**
 * @brief Fetch a search or news page using the repository's continuation cursor.
 *
 * An explicit scope check precedes filter validation. The optional inclusive
 * news cutoff can leave an empty page with a nonzero next cursor.
 * @param[in] v Worker-owned vault.
 * @param[in] p Current reader identity.
 * @param[in] q Request with a borrowed scope (NULL for all, empty for root)
 *              and either a search pattern or a validated news date.
 * @param[out] out Copied page. The caller supplies download counts after filtering.
 * @return VAULT_OK on success, VAULT_DENIED for an inaccessible explicit
 *         scope, or the validation or repository error.
 */
VaultResult vault_query_files(Vault *v, const Principal *p, const VaultQuery *q,
                              VaultQueryFiles *out);

/**
 * @brief Collect all matching file IDs for a batch without enqueueing any.
 * @param[in] v Worker-owned vault.
 * @param[in] p Current reader identity.
 * @param[in] pattern Text to match across fields, or a file name wildcard pattern.
 * @param[in] scope Exact category to keep, or NULL for all accessible categories.
 * @param[out] out Matching IDs and total bytes across repository pages.
 * @return VAULT_OK on success, VAULT_LIMIT if a count or size limit is
 *         exceeded, or the lookup error. Failure discards earlier matches.
 */
VaultResult vault_query_match(Vault *v, const Principal *p, const char *pattern, const char *scope,
                              VaultQueryMatch *out);

/**
 * @brief List immediate children, finishing each repository page before stopping.
 *
 * A full last page can take the result past VAULT_PAGE_ENTRIES. Use the
 * returned count and next cursor rather than assuming a fixed page size.
 * @param[in] v Worker-owned vault.
 * @param[in] p Current reader identity.
 * @param[in] parent Board path, or an empty string to start at the virtual root.
 * @param[in] cursor Zero to start or the previous child page's next cursor.
 * @param[out] out Full paths and display labels, falling back to leaf names.
 * @return VAULT_OK on success, VAULT_DENIED if the parent lookup fails,
 *         or the validation or listing error.
 */
VaultResult vault_query_children(Vault *v, const Principal *p, const char *parent, uint32_t cursor,
                                 VaultQueryChildren *out);

/**
 * @brief Look up a file and its protocol as a single result.
 * @param[in] v Worker-owned vault.
 * @param[in] p Current reader identity.
 * @param[in] id Persistent file ID.
 * @param[out] out File metadata and protocol, both cleared on any failure.
 * @return VAULT_OK on success, the file lookup error, or VAULT_STORAGE
 *         if the subsequent protocol lookup fails.
 */
VaultResult vault_query_detail(Vault *v, const Principal *p, uint32_t id, VaultQueryDetail *out);

/**
 * @brief List visible boards in sorted order.
 * The cursor counts positions including hidden boards. Reuse it verbatim.
 * @param[in] v Worker-owned vault.
 * @param[in] p Current reader identity.
 * @param[in] cursor Zero to start or the previous board page's next cursor.
 * @param[out] out Board snapshots and continuation, zero at the end.
 * @return VAULT_OK on success or the board listing error.
 */
VaultResult vault_query_boards(Vault *v, const Principal *p, uint32_t cursor,
                               VaultQueryBoards *out);

/**
 * @brief Group visible files by category.
 * @param[in] v Worker-owned vault.
 * @param[in] p Current reader identity.
 * @param[in] cursor Zero to start or the next file ID from the previous page.
 * @param[out] out Category counts and continuation, zero at the end.
 * @return VAULT_OK on success or the category listing error.
 */
VaultResult vault_query_categories(Vault *v, const Principal *p, uint32_t cursor,
                                   VaultQueryCategories *out);

/**
 * @brief Read one page of vault events with management authority.
 * @param[in] v Worker-owned vault.
 * @param[in] p Current identity subject to the repository's management check.
 * @param[in] cursor Zero to start or the previous audit page's next cursor.
 * @param[out] out Events and continuation, zero at the end.
 * @return VAULT_OK on success or the audit access or listing error.
 */
VaultResult vault_query_audit(Vault *v, const Principal *p, uint32_t cursor, VaultQueryAudit *out);
#endif
