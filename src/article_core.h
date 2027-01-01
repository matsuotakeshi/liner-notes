#ifndef ARTICLE_CORE_H
#define ARTICLE_CORE_H
#include <stdint.h>
#include <stddef.h>

/** @file
 * @brief Worker-only article requests, board access and moderation.
 *
 * These types are internal to the server. The trusted session
 * supplies its authenticated member/epoch and board-password grants. The Core
 * rechecks identity, current ACLs and provenance for each operation. No caller
 * supplied owner/admin/visible flag is accepted. Pointers are borrowed for the
 * duration of a call. No body, credential or result pointer is retained.
 * Supply NUL-terminated strings and separate caller-owned outputs. Each
 * page rechecks authorization. Cursors never confer access. Listing,
 * browsing and reading do not mark articles as read or change selection.
 */

/** @brief Borrowed identity and password grants for this request. */
typedef struct {
    uint32_t user;                /**< Member ID or zero for a guest. */
    uint32_t epoch;               /**< Authentication generation. */
    const uint32_t *board_grants; /**< Session grants, or NULL without grants. */
} ArticleActor;

/** Operation status. Only ARTICLE_OK publishes a completed result. */
typedef enum {
    ARTICLE_OK,
    ARTICLE_CONFIRM,
    ARTICLE_LOGIN_REQUIRED,
    ARTICLE_REVOKED,
    ARTICLE_MEMBER_STORAGE,
    ARTICLE_MODERATION_STORAGE,
    ARTICLE_POLICY_STORAGE,
    ARTICLE_EXTRAS_STORAGE,
    ARTICLE_NOT_FOUND,
    ARTICLE_OWNER_REQUIRED,
    ARTICLE_IMPORTED,
    ARTICLE_LINK_STORAGE,
    ARTICLE_HIDDEN,
    ARTICLE_POSTING_DENIED,
    ARTICLE_INVALID_TITLE,
    ARTICLE_ADMIN_REQUIRED,
    ARTICLE_STORAGE,
    ARTICLE_BUFFER_TOO_SMALL,
    ARTICLE_INVALID_READ,
    ARTICLE_WITHDRAWN_TARGET,
    ARTICLE_MODERATION_WRITE,
    ARTICLE_BOARD_DENIED,
    ARTICLE_INVALID_QUERY,
    ARTICLE_INVALID_CURSOR,
    ARTICLE_READ_STATE_STORAGE,
    ARTICLE_LEGACY_BOARDS,
    ARTICLE_LEGACY_MEMBERS,
    ARTICLE_BODY_LIMIT,
    ARTICLE_FULL,
    ARTICLE_INVALID_DRAFT,
    ARTICLE_LEGACY_BODY,
    ARTICLE_POST_UNAVAILABLE,
    ARTICLE_POST_UNCERTAIN, /**< Append not acknowledged. Check storage before retrying. */
    ARTICLE_DRAFT_CONFLICT,
    ARTICLE_MANAGEMENT_INVALID,
    ARTICLE_CATALOG_STORAGE,
    ARTICLE_SETTINGS_STORAGE
} ArticleOutcome;

/**
 * @brief Check local posting access before opening an editor.
 *
 * Preparation reserves no ID or quota. The final post checks identity, board access, guest
 * policy and parent visibility again.
 *
 * @param actor Session identity and grants, NULL for a guest.
 * @param board Destination board.
 * @param parent Visible reply target on this board, zero for a new thread.
 * @return ARTICLE_OK to proceed or the admission error.
 */
ArticleOutcome article_prepare_post(const ArticleActor *actor, uint32_t board, uint32_t parent);

/**
 * @brief Validate current posting limits and append a local article.
 *
 * The caller cannot override origin or time. Posting leaves selection, read state and saved
 * drafts unchanged.
 *
 * @param actor Session identity and grants, NULL for a guest.
 * @param board Destination board.
 * @param parent Visible reply target on this board, zero for a new thread.
 * @param guest_name Optional guest attribution, ignored for a signed-in author.
 * @param title Nonempty plain title of up to 80 bytes.
 * @param body Nonempty text subject to the station and storage format limits.
 * @param out_id Acknowledged article ID or zero on failure.
 * @return ARTICLE_OK on publication or an admission, content or storage error. Check storage
 *     before retrying ARTICLE_POST_UNCERTAIN.
 */
ArticleOutcome article_post(const ArticleActor *actor, uint32_t board, uint32_t parent,
                            const char *guest_name, const char *title, const char *body,
                            uint32_t *out_id);

/**
 * @brief Snapshot separate from the live editor and the published article.
 *
 * Resume checks read and write access and parent visibility. Replacement
 * checks the new destination. The store compares revisions before replacing
 * or deleting a draft. Losing board access does not prevent checking the
 * revision or deleting the copy. Only the final post checks posting quotas
 * and format limits. Errors clear the caller's output.
 */
typedef struct {
    uint32_t board;    /**< Destination board. */
    uint32_t parent;   /**< Reply target or zero for a new thread. */
    uint32_t revision; /**< Saved revision or zero when absent. */
    char title[81];    /**< Copied draft title. */
} ArticleDraftView;

/**
 * @brief Read only the revision without checking the saved destination.
 * @param actor Signed-in member and current grants.
 * @param revision Current revision, zero if no saved draft exists.
 * @return ARTICLE_OK even if absent. A failed read returns a storage error.
 */
ArticleOutcome article_draft_status(const ArticleActor *actor, uint32_t *revision);

/**
 * @brief Recheck access to the stored destination before copying a draft.
 * @param actor Signed-in member and current grants.
 * @param out Metadata with revision zero if absent.
 * @param body Separate writable body buffer.
 * @param capacity Available bytes including the trailing NUL.
 * @return ARTICLE_OK even for an absent draft, otherwise an access, capacity or store error.
 */
ArticleOutcome article_draft_resume(const ArticleActor *actor, ArticleDraftView *out, char *body,
                                    size_t capacity);

/**
 * @brief Save a draft after checking the proposed destination.
 * @param actor Signed-in member and current grants.
 * @param board Destination board.
 * @param parent Visible reply target on this board, zero for a new thread.
 * @param title Nonempty draft title.
 * @param body Text which may be empty.
 * @param expected Revision to replace, zero to create when absent.
 * @param revision Committed revision or zero on error.
 * @return ARTICLE_OK after saving, ARTICLE_DRAFT_CONFLICT on revision mismatch or a request or
 *     storage error.
 */
ArticleOutcome article_draft_save(const ArticleActor *actor, uint32_t board, uint32_t parent,
                                  const char *title, const char *body, uint32_t expected,
                                  uint32_t *revision);

/**
 * @brief Remove the owned draft even after loss of board access.
 * @param actor Signed-in member and current grants.
 * @param expected Revision of the existing draft.
 * @param revision Committed removal revision or zero on error.
 * @return ARTICLE_OK after saving, ARTICLE_DRAFT_CONFLICT on revision mismatch or a request or
 *     storage error.
 */
ArticleOutcome article_draft_remove(const ArticleActor *actor, uint32_t expected,
                                    uint32_t *revision);

/** Board entry resolves current visibility and inherited password requirements.
 * password_board is the board requiring a password, NOT a password revision;
 * on a challenge only id/password_board are returned. Otherwise title/menu
 * describe the authorized destination. Core never changes session selection,
 * grants or retry throttles; a later request must reauthorize independently. */
typedef struct {
    uint32_t id;             /**< Requested visible board. */
    uint32_t password_board; /**< Board to unlock, or zero on admission. */
    int menu;                /**< Nonzero for a menu destination. */
    int has_children;        /**< Nonzero for at least one visible direct child. */
    char title[81];          /**< Copied title after admission. */
} ArticleBoardEntry;

/**
 * @brief Resolve a destination or password challenge without changing selection.
 * @param actor Session identity and grants, NULL for a guest.
 * @param board Destination board.
 * @param out Check password_board before using the menu or title.
 * @return ARTICLE_OK for both admission and a challenge, otherwise an access or store error.
 */
ArticleOutcome article_enter_board(const ArticleActor *actor, uint32_t board,
                                   ArticleBoardEntry *out);

/** INFO requires current read access, including all password grants. Caller owns
 * metadata and long-information storage (capacity includes NUL). Errors clear
 * both outputs. No article scan, read mark, selection or editor side effects. */
typedef struct {
    uint32_t id;             /**< Readable board. */
    size_t information_size; /**< Information length in bytes excluding the NUL. */
    char title[81];          /**< Copied board title. */
    char description[321];   /**< Short description. */
} ArticleBoardInfo;

/**
 * @brief Copy the description and long information after checking read access.
 * @param actor Session identity and grants, NULL for a guest.
 * @param board Board to inspect.
 * @param out Owned metadata including the length of the long text.
 * @param information Separate writable text buffer.
 * @param capacity Available bytes including the trailing NUL.
 * @return ARTICLE_OK on success, ARTICLE_BUFFER_TOO_SMALL for insufficient space or an access,
 *     argument or store error.
 */
ArticleOutcome article_board_info(const ArticleActor *actor, uint32_t board, ArticleBoardInfo *out,
                                  char *information, size_t capacity);

/** Combined article/moderation audit history, newest first, 8 rows/256 entries.
 * Requires manager rights on the current board. Per-row SIGOP/read ACL checks
 * remain authoritative; hidden article events are intentionally auditable.
 * start=0 selects latest; next is the next inclusive cursor, not a capability.
 * Optional actor_id OR exact actor_name filters the operator, not the author.
 * Owned metadata only: no event text/body, read marks or session mutations.
 * Failed pages are entirely cleared. Worker-thread-only; inputs are borrowed. */
typedef enum {
    ARTICLE_AUDIT_HIDE,
    ARTICLE_AUDIT_RESTORE,
    ARTICLE_AUDIT_WITHDRAW,
    ARTICLE_AUDIT_RETITLE,
    ARTICLE_AUDIT_AUTHOR,
    ARTICLE_AUDIT_CHAT_KICK,
    ARTICLE_AUDIT_SUSPEND,
    ARTICLE_AUDIT_RESUME
} ArticleAuditAction;

/** @brief Permitted event without message content. */
typedef struct {
    uint32_t sequence;         /**< Combined journal position. */
    uint32_t actor;            /**< Operator ID. */
    uint32_t target;           /**< Affected article or account ID. */
    uint32_t board;            /**< Board associated with the event. */
    uint64_t time;             /**< Recorded timestamp. */
    ArticleAuditAction action; /**< Operation performed. */
    char actor_name[33];       /**< Copied operator login. */
} ArticleAuditRow;

/** @brief Authorized slice of the combined audit history. */
typedef struct {
    uint32_t start;          /**< Resolved first sequence to examine. */
    uint32_t next;           /**< First unexamined sequence or zero at end. */
    uint32_t article;        /**< Article filter or zero. */
    uint32_t actor;          /**< Resolved operator filter or zero. */
    unsigned count;          /**< Number of returned events. */
    ArticleAuditRow rows[8]; /**< Visible events in reverse sequence order. */
} ArticleAuditPage;

/**
 * @brief Return recent events allowed by current management and read rights.
 * @param actor Current board manager.
 * @param current_board Management context, individual events are checked separately.
 * @param start Inclusive combined sequence, zero selects the latest.
 * @param article Restrict to this article, zero disables the filter.
 * @param actor_id Optional operator ID, zero for no ID filter.
 * @param actor_name Exact operator login when actor_id is zero, NULL or empty to omit.
 * @param out Caller-owned page, cleared on failure.
 * @return ARTICLE_OK or the authority, filter, cursor or store error.
 */
ArticleOutcome article_audit(const ArticleActor *actor, uint32_t current_board, uint32_t start,
                             uint32_t article, uint32_t actor_id, const char *actor_name,
                             ArticleAuditPage *out);

/**
 * @brief Credential generations to publish after a committed SIGOP change.
 *
 * Management operations check the actual target independently of the
 * displayed board. A direct SIGOP cannot replace itself on that authority
 * alone. An unchanged assignment and a failed request both clear the result.
 */
typedef struct {
    uint32_t previous;       /**< Former SIGOP to notify, if any. */
    uint32_t previous_epoch; /**< Updated generation of the former SIGOP. */
    uint32_t current;        /**< New SIGOP to notify, if any. */
    uint32_t current_epoch;  /**< Updated generation of the new SIGOP. */
    int changed;             /**< Nonzero when the assignment changed. */
} ArticleRoleChange;

/**
 * @brief Record the author change before updating the article on its own board.
 * @param actor Manager of the actual target board.
 * @param id Visible local or imported article. Only the existing A record is emitted.
 * @param target Approved, unsuspended new author ID.
 * @return ARTICLE_OK on success or the authority, target or store error.
 */
ArticleOutcome article_author_set(const ArticleActor *actor, uint32_t id, uint32_t target);

/**
 * @brief Persist the guest posting policy before publishing it.
 * @param actor Current board manager.
 * @param board Board to configure.
 * @param enabled One to allow guest posts, zero to disable.
 * @return ARTICLE_OK on success or the authority, target or store error.
 */
ArticleOutcome article_guest_set(const ArticleActor *actor, uint32_t board, unsigned enabled);

/**
 * @brief Check delegation authority and change the board manager.
 * @param actor Administrator or SIGOP with authority inherited from an ancestor.
 * @param board Board to manage.
 * @param target New SIGOP account ID or zero to remove the assignment.
 * @param out Owned generation changes, empty on failure or no change.
 * @return ARTICLE_OK including an unchanged assignment, otherwise an authority, target or
 *     catalog error.
 */
ArticleOutcome article_sigop_set(const ArticleActor *actor, uint32_t board, uint32_t target,
                                 ArticleRoleChange *out);

/**
 * @brief Require management authority for withdrawal when the article has replies.
 * @param actor Article owner or board manager.
 * @param board Board containing the article.
 * @param id Target article ID.
 * @param confirmed Nonzero to commit after confirmation.
 * @return ARTICLE_CONFIRM if confirmation is needed, ARTICLE_OK on withdrawal or a rejection or
 *     storage error.
 */
ArticleOutcome article_net_withdraw(const ArticleActor *actor, uint32_t board, uint32_t id,
                                    int confirmed);

/**
 * @brief Restrict non-managers to the latest article on the board.
 *
 * Even a manager needs a visible target. Retitling also checks write access. Withdrawal rejects
 * imported articles.
 *
 * @param actor Article owner or board manager.
 * @param board Board containing the article.
 * @param id Visible target article ID.
 * @param confirmed Confirmation for withdrawal only.
 * @param title Replacement title, NULL requests withdrawal.
 * @return ARTICLE_OK on change, ARTICLE_CONFIRM for unconfirmed withdrawal or the rejection or
 *     store error.
 */
ArticleOutcome article_wani_change(const ArticleActor *actor, uint32_t board, uint32_t id,
                                   int confirmed, const char *title);

/**
 * @brief Check ownership or management before journaling a local withdrawal.
 * @param actor Article owner or board manager.
 * @param board Board containing the article.
 * @param id Local article ID, imported articles are excluded.
 * @param confirmed Nonzero to commit after confirmation.
 * @return ARTICLE_CONFIRM if confirmation is needed, ARTICLE_OK on withdrawal or a rejection or
 *     storage error.
 */
ArticleOutcome article_withdraw(const ArticleActor *actor, uint32_t board, uint32_t id,
                                int confirmed);

/**
 * @brief Check ownership or management and posting rights before journaling a title.
 * @param actor Article owner or board manager.
 * @param board Board containing the article.
 * @param id Visible target article ID.
 * @param title Nonempty plain title of up to 80 bytes.
 * @return ARTICLE_OK on success or the authority, target or store error.
 */
ArticleOutcome article_retitle(const ArticleActor *actor, uint32_t board, uint32_t id,
                               const char *title);

/**
 * @brief Hide a local or imported article on this station.
 *
 * Both hide and restore require current management and read access. Neither operation writes an
 * extras or link event.
 *
 * @param actor Current board manager.
 * @param board Readable board containing the article.
 * @param id Article ID excluding withdrawn targets.
 * @return ARTICLE_OK on success or the authority, target or store error.
 */
ArticleOutcome article_hide(const ArticleActor *actor, uint32_t board, uint32_t id);

/**
 * @brief Clear only the local hide flag on this article.
 *
 * Ancestor restrictions and withdrawals at the origin still apply.
 *
 * @param actor Current board manager.
 * @param board Readable board containing the article.
 * @param id Article ID excluding withdrawn targets.
 * @return ARTICLE_OK on success or the authority, target or store error.
 */
ArticleOutcome article_restore(const ArticleActor *actor, uint32_t board, uint32_t id);

/** Target semantics for requests on the selected board. */
typedef enum {
    ARTICLE_SELECT_BOARD,    /**< The number is not an article selector. */
    ARTICLE_SELECT_OPTIONAL, /**< Check board membership for nonzero IDs. */
    ARTICLE_SELECT_REQUIRED, /**< Reject a missing ID as well. */
    ARTICLE_SELECT_MARK      /**< Reject a hidden nonzero ID before marking. */
} ArticleSelection;

/**
 * @brief Check the board and any selected article before dispatch.
 * @param actor Borrowed session identity and grants, NULL for a guest.
 * @param board Selected board, checked before article lookup.
 * @param id Article number, interpreted according to selection.
 * @param selection Target requirement of the operation.
 * @return ARTICLE_OK, ARTICLE_BOARD_DENIED, ARTICLE_NOT_FOUND, ARTICLE_HIDDEN,
 * or a request/identity failure. No data, authorization or mutation is returned.
 * @note Only a preliminary check. The operation rechecks its own permissions,
 * including login for marks and management authority for inspection.
 */
ArticleOutcome article_check_selection(const ArticleActor *actor, uint32_t board, uint32_t id,
                                       ArticleSelection selection);

/** Direct reads may be restricted to a board or to one thread on that board. */
typedef enum { ARTICLE_DIRECT_ANY, ARTICLE_DIRECT_BOARD, ARTICLE_DIRECT_THREAD } ArticleDirectScope;

/**
 * @brief Locate a direct read without fetching the body or updating read state.
 * @param actor Borrowed session identity and board grants, NULL for a guest.
 * @param id Global article number.
 * @param scope Restriction to apply before returning the actual board.
 * @param board Required board for board and thread restrictions.
 * @param root Required root article for thread restrictions only.
 * @param destination Separate caller-owned board number, zero on failure.
 * @return ARTICLE_OK for a readable destination, ARTICLE_NOT_FOUND on scope
 * mismatch, missing or inaccessible article, or a request/identity error.
 * @note No permission to read the body is granted. article_read rechecks access
 * and is responsible for withdrawn and concealed placeholders.
 */
ArticleOutcome article_direct_board(const ArticleActor *actor, uint32_t id,
                                    ArticleDirectScope scope, uint32_t board, uint32_t root,
                                    uint32_t *destination);

/** Owned author login for profile lookup, never a grant to view profile fields. */
typedef struct {
    char login[33]; /**< Copied name from the visible article. */
} ArticleProfileAuthor;

/**
 * @brief Resolve the visible article's stored author for a signed-in member.
 * @param actor Borrowed session identity and grants for the article's own board.
 * @param id Global article number, independent of the selected board.
 * @param out Separate caller-owned copy, cleared on failure.
 * @return ARTICLE_OK on success, ARTICLE_NOT_FOUND for an unavailable or
 * unreadable target, or a request/identity error. No body, seen or access effects.
 */
ArticleOutcome article_profile_author(const ArticleActor *actor, uint32_t id,
                                      ArticleProfileAuthor *out);

/** A structured read result owns its metadata; body storage belongs to the
 * caller. Concealed and withdrawn placeholders contain only IDs and state, never title,
 * author or body. On any error the result and supplied body buffer are cleared.
 * NULL actor means guest. Inspection always rechecks the actual board's ACL.
 * The caller handles access logging and any changes to selection and read state. */
typedef enum {
    ARTICLE_EMPTY,
    ARTICLE_VISIBLE,
    ARTICLE_CONCEALED,
    ARTICLE_WITHDRAWN
} ArticleViewState;

/** @brief Metadata for a body read or a header lookup. */
typedef struct {
    uint32_t id;            /**< Article number. */
    uint32_t board;         /**< Containing board. */
    uint32_t parent;        /**< Parent ID, zero at the root. */
    uint32_t root;          /**< Thread ID for a visible result. */
    uint64_t created;       /**< Creation timestamp for a visible result. */
    ArticleViewState state; /**< Check before using article content. */
    int inspected_hidden;   /**< Nonzero for a hidden article returned on inspection. */
    size_t body_size;       /**< Body bytes excluding the terminator. */
    char author[33];        /**< Visible author name. */
    char title[81];         /**< Visible title. */
} ArticleView;

/**
 * @brief Look up metadata on one board without reading the body.
 * @param actor Session identity and grants, NULL for a guest.
 * @param board Required nonzero board ID.
 * @param id Target article ID.
 * @param out Visible header or an empty result for concealed and withdrawn articles.
 * @return ARTICLE_OK even for a cleared placeholder, or a request, access or storage error.
 */
ArticleOutcome article_header(const ArticleActor *actor, uint32_t board, uint32_t id,
                              ArticleView *out);

/**
 * @brief Read a global article into separate metadata and text buffers.
 *
 * Inspection can reveal a hidden article but cannot restore withdrawn text.
 *
 * @param actor Session identity and grants, NULL for a guest.
 * @param id Target article ID.
 * @param inspect Nonzero for manager inspection, still subject to board read access.
 * @param out Check state before using metadata or text.
 * @param body Writable buffer, cleared on failure or a placeholder.
 * @param capacity Available bytes including the trailing NUL.
 * @return ARTICLE_OK for content or a placeholder, otherwise the access, lookup, capacity or
 *     storage error.
 */
ArticleOutcome article_read(const ArticleActor *actor, uint32_t id, int inspect, ArticleView *out,
                            char *body, size_t capacity);

/**
 * @brief Visible article metadata without a body.
 *
 * Navigation, scans and tree rows carry IDs and a title. ArticlePage
 * queries also populate author and creation time. Notes provide their
 * root author and timestamps in ArticleNoteRow.
 */
typedef struct {
    uint32_t id;      /**< Visible article ID. */
    uint32_t board;   /**< Containing board. */
    uint32_t parent;  /**< Parent article ID. */
    char title[81];   /**< Copied title. */
    char author[33];  /**< Author populated by ArticlePage queries. */
    uint64_t created; /**< Creation timestamp populated by ArticlePage queries. */
} ArticleSummary;

/** Select a related visible article; no body/read mark/audit/selection mutation.
 * Hidden parent chains move upward; hidden children/next siblings move forward,
 * previous siblings backward. A hidden current article may still navigate out.
 * id=0 means no visible neighbour. Invalid references/cycles fail closed and
 * all errors clear the caller-owned result. Recheck identity/board ACL per call. */
typedef enum { ARTICLE_PARENT, ARTICLE_CHILD, ARTICLE_NEXT, ARTICLE_PREVIOUS } ArticleDirection;

/**
 * @brief Follow a relationship to the next visible article.
 * @param actor Session identity and grants, NULL for a guest.
 * @param board Board containing the article.
 * @param current Starting article, which may be hidden.
 * @param direction Parent, first child, next sibling or previous sibling.
 * @param out ID and title information, zero ID when no visible neighbour exists.
 * @return ARTICLE_OK even at the end of a chain. Broken links or cycles yield ARTICLE_STORAGE.
 */
ArticleOutcome article_navigate(const ArticleActor *actor, uint32_t board, uint32_t current,
                                ArticleDirection direction, ArticleSummary *out);

/** @brief Caller-owned summaries, cleared on any error. */
typedef struct {
    uint32_t total;         /**< Visible board total for article_list, zero otherwise. */
    uint32_t next;          /**< Inclusive continuation or zero at end. */
    unsigned count;         /**< Populated row count. */
    unsigned unread_mask;   /**< Bit i marks row i as unread in article_board_titles. */
    ArticleSummary rows[8]; /**< Results in traversal order. */
} ArticlePage;

/**
 * @brief Count all visible articles and return at most five from the requested position.
 * @param actor Session identity and grants, NULL for a guest.
 * @param board Readable board.
 * @param start Inclusive starting article ID, zero starts at one.
 * @param out Page with total and the next visible ID or zero.
 * @return ARTICLE_OK including a start beyond the last article, or a request or storage
 *     failure.
 */
ArticleOutcome article_list(const ArticleActor *actor, uint32_t board, uint32_t start,
                            ArticlePage *out);

/**
 * @brief Check visibility before matching literal text in titles or bodies.
 *
 * The scan stops after 256 index candidates even if no rows matched. Check next before treating
 * an empty page as the end.
 *
 * @param actor Session identity and grants, NULL for a guest.
 * @param board Readable board.
 * @param start Inclusive starting article ID, zero starts at one.
 * @param query Nonempty plain term of at most 80 bytes.
 * @param out Up to eight hits with no total and the first unscanned ID or zero.
 * @return ARTICLE_OK on success. A start beyond one past the last ID yields
 *     ARTICLE_INVALID_CURSOR.
 */
ArticleOutcome article_search(const ArticleActor *actor, uint32_t board, uint32_t start,
                              const char *query, ArticlePage *out);

/**
 * @brief Scan visible articles of one thread in either direction.
 *
 * With a time window, undated articles are excluded. Pagination uses article IDs even when a
 * time filter is active.
 *
 * @param actor Signed-in member and current grants.
 * @param board Readable board.
 * @param root Nonzero base article ID.
 * @param cursor Inclusive article ID, zero starts at the first ID in the chosen direction.
 * @param descending Nonzero to scan from newer to older IDs.
 * @param since Inclusive lower timestamp when until is nonzero.
 * @param until Inclusive upper timestamp, zero disables both bounds.
 * @param out Caller-owned page, cleared on failure.
 * @return ARTICLE_OK on success. A zero root yields ARTICLE_INVALID_CURSOR. A concealed base
 *     produces an empty page.
 */
ArticleOutcome article_vs_thread(const ArticleActor *actor, uint32_t board, uint32_t root,
                                 uint32_t cursor, int descending, uint64_t since, uint64_t until,
                                 ArticlePage *out);

/**
 * @brief List the visible base and its visible descendants in ascending ID order.
 * @param actor Session identity and grants, NULL for a guest.
 * @param board Readable board.
 * @param root Nonzero base article ID.
 * @param cursor Zero to begin at the base, otherwise an inclusive ID at or above it.
 * @param out Check next even if no rows matched the scan.
 * @return ARTICLE_OK on success. A zero root or a nonzero cursor below it yields
 *     ARTICLE_INVALID_CURSOR.
 */
ArticleOutcome article_append_page(const ArticleActor *actor, uint32_t board, uint32_t root,
                                   uint32_t cursor, ArticlePage *out);

/**
 * @brief Return flat titles with an individual unread bit for each row.
 *
 * A search uses article_find and may match body text. Unfiltered browsing uses
 * article_browse_board. Neither acknowledges a read.
 *
 * @param actor Member for unfiltered browsing, a guest may search a readable board.
 * @param board Readable board.
 * @param start Inclusive starting article ID, zero starts at one.
 * @param query Nonempty ArticleFilter term, NULL or empty for unfiltered browsing.
 * @param out Page with unread_mask set for unseen rows or all guest matches.
 * @return ARTICLE_OK on success. A failed read-state lookup discards the page and returns
 *     ARTICLE_READ_STATE_STORAGE.
 */
ArticleOutcome article_board_titles(const ArticleActor *actor, uint32_t board, uint32_t start,
                                    const char *query, ArticlePage *out);

/**
 * @brief Browse visible titles and replies on the same board in ID order.
 * @param actor Signed-in member and current grants.
 * @param board Readable board.
 * @param start Inclusive article ID, zero starts at the first ID in the chosen direction.
 * @param descending Nonzero to scan from newer to older IDs.
 * @param out Caller-owned page, cleared on failure.
 * @return ARTICLE_OK on success, ARTICLE_LOGIN_REQUIRED for a guest or a request or store
 *     error.
 */
ArticleOutcome article_browse_board(const ArticleActor *actor, uint32_t board, uint32_t start,
                                    int descending, ArticlePage *out);

/** @brief Current board, entire catalog or subtree, subject to per-board access. */
typedef enum { ARTICLE_HERE, ARTICLE_ALL, ARTICLE_SUBTREE } ArticleScope;

/**
 * @brief List dated articles in an inclusive time range.
 *
 * Each result must be readable even when the scope root is inaccessible. Skip undated articles
 * and examine up to 256 IDs. Empty pages may have a continuation. The query neither reads
 * bodies nor advances check times.
 *
 * @param actor Session identity and grants, NULL for a guest.
 * @param board Scope anchor, checked up front only for a single board.
 * @param scope Current board, all boards or subtree.
 * @param start Inclusive starting article ID, zero starts at one.
 * @param since Inclusive lower timestamp.
 * @param until Inclusive upper timestamp, zero for no upper bound.
 * @param unread Nonzero to omit articles already read.
 * @param out Up to eight rows, total zero, next is the first unexamined ID or zero.
 * @return ARTICLE_OK on success. An invalid scope yields ARTICLE_INVALID_QUERY.
 */
ArticleOutcome article_news_filtered(const ArticleActor *actor, uint32_t board, ArticleScope scope,
                                     uint32_t start, uint64_t since, uint64_t until, int unread,
                                     ArticlePage *out);

/**
 * @brief Apply article_news_filtered without reading seen state.
 * @param actor Session identity and grants, NULL for a guest.
 * @param board Scope anchor.
 * @param scope Current board, all boards or subtree.
 * @param start Inclusive starting article ID, zero starts at one.
 * @param since Inclusive lower timestamp.
 * @param until Inclusive upper timestamp, zero for no upper bound.
 * @param out Caller-owned page, cleared on failure.
 * @return Status from article_news_filtered.
 */
ArticleOutcome article_news(const ArticleActor *actor, uint32_t board, ArticleScope scope,
                            uint32_t start, uint64_t since, uint64_t until, ArticlePage *out);

/** Borrowed exact-author/literal-query filter. "*" means any author/no term.
 * Named authors must exist; query is 1..80 bytes without controls. Core checks
 * each result's read ACL and effective visibility before body matching.
 * FIND: up to 8 rows/256 index candidates, total=0, next=unscanned cursor.
 * SCAN: first match in the chosen direction, or article.id=0 for end. No 256
 * candidate cutoff for sequential reading. start=0 means 1; descending starts
 * above the repository end are clamped (UINT32_MAX selects newest).
 * Result next is an inclusive cursor, not a capability; reauthorize each call.
 * No body, read mark, audit or session selection is returned/mutated. */
typedef struct {
    uint32_t board;     /**< Scope anchor. */
    ArticleScope scope; /**< Which boards to search. */
    const char *author; /**< Borrowed exact login or wildcard. */
    const char *query;  /**< Borrowed literal text or wildcard. */
} ArticleFilter;

/** @brief One hit from a sequential scan. */
typedef struct {
    ArticleSummary article; /**< Match with ID zero at end. */
    uint32_t next;          /**< Inclusive next start or zero when exhausted. */
} ArticleScan;

/**
 * @brief Return a bounded page of authorized text matches.
 * @param actor Session identity and grants, NULL for a guest.
 * @param filter Borrowed ArticleFilter with author and term.
 * @param start Inclusive starting article ID, zero starts at one.
 * @param out Page with the first unscanned ID or zero.
 * @return ARTICLE_OK on success. An unknown named author yields ARTICLE_INVALID_QUERY.
 */
ArticleOutcome article_find(const ArticleActor *actor, const ArticleFilter *filter, uint32_t start,
                            ArticlePage *out);

/**
 * @brief Find the nearest visible ID strictly before or after the given number.
 * @param actor Session identity and grants, NULL for a guest.
 * @param board Readable board.
 * @param current Exclusive article ID bound.
 * @param backwards Nonzero to look for an earlier article.
 * @param out Summary with ID zero when no neighbour exists.
 * @return ARTICLE_OK even at either boundary. A zero current ID yields ARTICLE_NOT_FOUND.
 */
ArticleOutcome article_flat_neighbour(const ArticleActor *actor, uint32_t board, uint32_t current,
                                      int backwards, ArticleSummary *out);

/**
 * @brief Find one visible match in the selected direction without marking it read.
 * @param actor Session identity and grants, NULL for a guest.
 * @param filter Borrowed ArticleFilter with author and term.
 * @param start Inclusive ID, zero starts at one even when descending.
 * @param descending Nonzero to scan from newer to older IDs.
 * @param out First match and continuation, zero article ID at end.
 * @return ARTICLE_OK even when no article matches. An out-of-order index yields
 *     ARTICLE_STORAGE.
 */
ArticleOutcome article_scan(const ArticleActor *actor, const ArticleFilter *filter, uint32_t start,
                            int descending, ArticleScan *out);

/** Whole thread containing article, in existing depth-first order. start=0
 * begins at its root; other cursors must belong to this thread and board.
 * Up to 8 visible rows, next=next visible node or 0. Hidden nodes contribute
 * no rows. root remains the thread identifier even for an empty hidden tree.
 * Depth is structural; indentation belongs to UI. Errors clear all output. */
typedef struct {
    ArticleSummary summary; /**< Visible thread node. */
    uint32_t depth;         /**< Original structural depth. */
} ArticleTreeRow;

/** @brief One depth-first page of a single thread. */
typedef struct {
    uint32_t root;          /**< Thread ID even for an empty page. */
    uint32_t next;          /**< Next visible node, zero at end. */
    unsigned count;         /**< Populated row count. */
    ArticleTreeRow rows[8]; /**< Nodes in tree order. */
} ArticleTreePage;

/**
 * @brief Walk a thread in depth-first order without read marks.
 * @param actor Session identity and grants, NULL for a guest.
 * @param board Board containing the article.
 * @param target Root or reply identifying the thread.
 * @param start Inclusive node in this thread, zero starts at the root.
 * @param out Page with structural depths and next visible node or zero.
 * @return ARTICLE_OK on success. A start outside the selected thread yields
 *     ARTICLE_INVALID_CURSOR.
 */
ArticleOutcome article_tree(const ArticleActor *actor, uint32_t board, uint32_t target,
                            uint32_t start, ArticleTreePage *out);

/**
 * @brief Change read state for the current member.
 * @param actor Signed-in member and current grants.
 * @param board Board containing the article.
 * @param id Effectively visible article ID.
 * @param seen Nonzero to mark read, zero to mark unread.
 * @return ARTICLE_OK on update or an access, visibility, lookup or storage failure.
 */
ArticleOutcome article_mark_seen(const ArticleActor *actor, uint32_t board, uint32_t id, int seen);

/** thread=0 means whole board; otherwise use that article's containing thread.
 * total/first cover the whole scope; rows start at start (0=1), at most 8.
 * next is the next eligible ID or 0. Neither listing nor selecting first
 * acknowledges delivery. Every call rechecks identity/ACL; errors clear output. */
typedef struct {
    ArticleSummary summary; /**< Unread article. */
    uint32_t root;          /**< Containing thread ID. */
} ArticleUnreadRow;

/** @brief Unread totals and a page of matching articles. */
typedef struct {
    uint32_t total;           /**< Unread count across the scope. */
    uint32_t first;           /**< Lowest unread ID in scope or zero. */
    uint32_t next;            /**< Next unread ID or zero. */
    unsigned count;           /**< Populated row count. */
    ArticleUnreadRow rows[8]; /**< Unread entries from the requested position. */
} ArticleUnreadPage;

/**
 * @brief List unread articles without acknowledging them.
 * @param actor Signed-in member and current grants.
 * @param board Readable board.
 * @param thread Article in the desired thread, zero for the whole board.
 * @param start Inclusive starting article ID, zero starts at one.
 * @param out Page with the first unread ID and total over the entire selection.
 * @return ARTICLE_OK on success. A read-state error discards the entire page.
 */
ArticleOutcome article_unread(const ArticleActor *actor, uint32_t board, uint32_t thread,
                              uint32_t start, ArticleUnreadPage *out);

/** Root threads, ascending IDs, inclusive start (0=1), up to 5 rows.
 * Replies/latest/unread include only effectively visible nodes. Latest means
 * greatest visible ID, not greatest timestamp; updated is that node's created.
 * Guests may list all threads; unread_only requires membership. No marking.
 * Total covers all qualifying roots; next is the next root or 0.
 * Output is owned, with no formatted dates/body/index pointers. Errors clear it. */
typedef struct {
    ArticleSummary summary; /**< Root article. */
    uint32_t replies;       /**< Visible reply count. */
    uint32_t latest;        /**< Highest visible article ID. */
    uint32_t unread;        /**< Unread count within the requested window, if known. */
    uint64_t updated;       /**< Timestamp of the highest visible ID. */
    uint64_t created;       /**< Root creation timestamp. */
    char author[33];        /**< Root author. */
} ArticleNoteRow;

/** @brief Page of root summaries with visibility-filtered statistics. */
typedef struct {
    uint32_t total;         /**< Total qualifying roots across all pages. */
    uint32_t next;          /**< Next matching root ID or zero. */
    unsigned count;         /**< Populated row count. */
    int unread_known;       /**< Nonzero for a member with read state. */
    ArticleNoteRow rows[5]; /**< Root entries in ascending ID order. */
} ArticleNotesPage;

/**
 * @brief List threads with unread articles in the specified time window.
 * @param actor Signed-in member and current grants.
 * @param board Readable board.
 * @param start Inclusive starting root ID, zero starts at one.
 * @param since Inclusive lower timestamp.
 * @param until Inclusive upper timestamp, zero for no upper bound.
 * @param out Page with windowed unread counts and full visible reply statistics.
 * @return ARTICLE_OK on success, ARTICLE_LOGIN_REQUIRED for guests or a request or storage
 *     error.
 */
ArticleOutcome article_notes_window(const ArticleActor *actor, uint32_t board, uint32_t start,
                                    uint64_t since, uint64_t until, ArticleNotesPage *out);

/**
 * @brief Return root summaries with visible reply counts.
 * @param actor Member, or guest when unread_only is zero.
 * @param board Readable board.
 * @param start Inclusive starting root ID, zero starts at one.
 * @param unread_only Nonzero to require at least one unread article in each thread.
 * @param out Page in root ID order, unread_known is zero for guests.
 * @return ARTICLE_OK on success. Guests requesting unread-only results receive
 *     ARTICLE_LOGIN_REQUIRED.
 */
ArticleOutcome article_notes(const ArticleActor *actor, uint32_t board, uint32_t start,
                             int unread_only, ArticleNotesPage *out);

/**
 * @brief Browse root titles or replies in either direction.
 * @param actor Signed-in member and current grants.
 * @param board Readable board.
 * @param root Zero lists roots, a visible base selects its replies only.
 * @param start Inclusive article ID, zero starts at the first ID in the chosen direction.
 * @param descending Nonzero to scan from newer to older IDs.
 * @param unread Nonzero to omit articles already read.
 * @param query Optional literal substring of the title, NULL matches all titles.
 * @param out Bounded page with inclusive continuation ID.
 * @return ARTICLE_OK on success. A concealed base yields ARTICLE_NOT_FOUND.
 */
ArticleOutcome article_browse_notes(const ArticleActor *actor, uint32_t board, uint32_t root,
                                    uint32_t start, int descending, int unread, const char *query,
                                    ArticlePage *out);

/**
 * @brief One visible catalog entry.
 *
 * A locked board may expose its title and write capability. Only a
 * signed-in member with read access can receive unread counts. Terminal
 * discovery reports the visible hierarchy without querying read state.
 */
typedef struct {
    uint32_t id;      /**< Catalog ID. */
    uint32_t parent;  /**< Catalog parent or effective parent for terminal discovery. */
    uint32_t depth;   /**< Catalog depth, reduced to 0 or 1 in terminal discovery. */
    uint32_t unread;  /**< Unread count if known. */
    int writable;     /**< Current write capability. */
    int unread_known; /**< Nonzero if the count is available. */
    int has_children; /**< Visible child indicator in terminal tree mode. */
    char title[81];   /**< Copied title. */
} ArticleBoardRow;

/** @brief Catalog results for the current viewer. */
typedef struct {
    uint32_t next;           /**< First matching board omitted or zero. */
    unsigned count;          /**< Populated row count. */
    ArticleBoardRow rows[8]; /**< Owned board summaries. */
} ArticleBoardsPage;

/**
 * @brief List visible board titles with separate read checks for unread counts.
 * @param actor Session identity and grants, NULL for a guest.
 * @param start Inclusive existing board ID, zero selects board one.
 * @param children_only Nonzero to restrict results to direct children of the starting board.
 * @param out Page of up to eight boards with counts where available.
 * @return ARTICLE_OK on success. A missing starting board yields ARTICLE_BOARD_DENIED.
 */
ArticleOutcome article_boards(const ArticleActor *actor, uint32_t start, int children_only,
                              ArticleBoardsPage *out);

/**
 * @brief Find another readable board with unread articles, wrapping once.
 * @param actor Signed-in member and current grants.
 * @param current Existing board to skip.
 * @param out Board summary with ID zero when no other board qualifies.
 * @return ARTICLE_OK even when no other board qualifies. A broken catalog walk yields
 *     ARTICLE_STORAGE.
 */
ArticleOutcome article_next_board(const ArticleActor *actor, uint32_t current,
                                  ArticleBoardRow *out);

/** Terminal discovery uses effective visibility, including public titles that
 * require a separate board password. Tree roots also include boards visible
 * to a delegated SIGOP whose real parent is private. */
typedef enum { ARTICLE_BOARD_TREE, ARTICLE_BOARD_FLAT } ArticleBoardList;

/**
 * @brief Discover visible boards without changing selection.
 * @param actor Signed-in member and current grants.
 * @param mode Flat list or one tree level.
 * @param parent Readable parent in tree mode, zero for roots or a flat list.
 * @param start Inclusive existing board ID, zero starts at board one.
 * @param out Terminal page without unread counts, child indicators in tree mode only.
 * @return ARTICLE_OK on success. An unreadable parent or a parent in flat mode yields
 *     ARTICLE_BOARD_DENIED.
 */
ArticleOutcome article_board_catalog(const ArticleActor *actor, ArticleBoardList mode,
                                     uint32_t parent, uint32_t start, ArticleBoardsPage *out);

/**
 * @brief Resolve a unique visible title with ASCII case folding.
 * @param actor Signed-in member and current grants.
 * @param title Nonempty board title.
 * @param id Matched ID on success, subject to a separate read check.
 * @return ARTICLE_OK for a unique match, ARTICLE_BOARD_DENIED for none, ARTICLE_INVALID_QUERY
 *     for ambiguity or bad input, or an identity or store error.
 */
ArticleOutcome article_board_named_folded(const ArticleActor *actor, const char *title,
                                          uint32_t *id);

/**
 * @brief Resolve a unique visible title by exact comparison.
 * @param actor Signed-in member and current grants.
 * @param title Nonempty board title.
 * @param id Matched ID on success, subject to a separate read check.
 * @return ARTICLE_OK for a unique match, ARTICLE_BOARD_DENIED for none, ARTICLE_INVALID_QUERY
 *     for ambiguity or bad input, or an identity or store error.
 */
ArticleOutcome article_board_named(const ArticleActor *actor, const char *title, uint32_t *id);

/**
 * @brief Copy a visible article to the shared editing buffer of the current member.
 *
 * Requires read access without an inspection override. No posting permission is needed. This
 * operation does not mark the article read or consume a draft.
 *
 * @param actor Signed-in member and current grants.
 * @param board Board containing the article.
 * @param id Visible article ID.
 * @param scratch Worker scratch cleared on every return, including success.
 * @param capacity Scratch bytes including the NUL, CONTENT_BODY + 1 fits any valid article.
 * @return ARTICLE_OK on persistence or an access, lookup, capacity or storage error.
 */
ArticleOutcome article_import_buffer(const ArticleActor *actor, uint32_t board, uint32_t id,
                                     char *scratch, size_t capacity);
#endif
