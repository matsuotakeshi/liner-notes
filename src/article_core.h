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
 * duration of a call; no body, credential or result pointer is retained. */
typedef struct {
    uint32_t user, epoch;
    const uint32_t *board_grants;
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

/** Local editing admission and posting. Preparation grants no durable authority:
 * post repeats identity/ACL/parent/guest checks and validates current limits.
 * Borrowed strings must be NUL-terminated; caller keeps them alive for the call.
 * The authenticated name wins over guest_name. No remote origin/time override.
 * out_id is zero on failure; acknowledged IDs follow durable store publication.
 * No implicit SEEN, session selection or draft deletion. Worker-thread only. */
ArticleOutcome article_prepare_post(const ArticleActor *actor, uint32_t board, uint32_t parent);
/** Repeat admission and publish the committed ID in out_id. Failures return zero in out_id. */
ArticleOutcome article_post(const ArticleActor *actor, uint32_t board, uint32_t parent,
                            const char *guest_name, const char *title, const char *body,
                            uint32_t *out_id);

/** Member-owned saved article copy, distinct from the live editor and posting.
 * Status reveals only the revision (0 = none). Resume copies metadata/body
 * only after current read/write ACL and parent visibility checks. Outputs are
 * caller-owned and cleared on error; body needs room for its terminating NUL.
 * Save/remove use the store's exact revision comparison, never force overwrite.
 * Removal/status remain available after board access is lost. Empty body can
 * be saved; posting quotas/format upgrades are checked by article_post later.
 * No target-member override, session/SEEN mutation or implicit copy removal.
 * Input/output buffers must not overlap. Calls run on the existing worker. */
typedef struct {
    uint32_t board, parent, revision;
    char title[81];
} ArticleDraftView;
/** Read only the revision of the current member's draft. Zero means absent. */
ArticleOutcome article_draft_status(const ArticleActor *actor, uint32_t *revision);
/** Copy a readable and writable draft into caller buffers. See ArticleDraftView. */
ArticleOutcome article_draft_resume(const ArticleActor *actor, ArticleDraftView *out, char *body,
                                    size_t capacity);
/** Save only at the expected revision. The supplied body may be empty. */
ArticleOutcome article_draft_save(const ArticleActor *actor, uint32_t board, uint32_t parent,
                                  const char *title, const char *body, uint32_t expected,
                                  uint32_t *revision);
/** Remove the caller's own draft at the expected revision, even after loss of board access. */
ArticleOutcome article_draft_remove(const ArticleActor *actor, uint32_t expected,
                                    uint32_t *revision);

/** Board entry resolves current visibility and inherited password requirements.
 * password_board is the board requiring a password, NOT a password revision;
 * on a challenge only id/password_board are returned. Otherwise title/menu
 * describe the authorized destination. Core never changes session selection,
 * grants or retry throttles; a later request must reauthorize independently. */
typedef struct {
    uint32_t id, password_board;
    int menu, has_children;
    char title[81];
} ArticleBoardEntry;
/** Resolve the requested board or password challenge without changing selection. */
ArticleOutcome article_enter_board(const ArticleActor *actor, uint32_t board,
                                   ArticleBoardEntry *out);
/** INFO requires current read access, including all password grants. Caller owns
 * metadata and long-information storage (capacity includes NUL). Errors clear
 * both outputs. No article scan, read mark, selection or editor side effects. */
typedef struct {
    uint32_t id;
    size_t information_size;
    char title[81], description[321];
} ArticleBoardInfo;
/** Copy accessible board information into the caller's bounded buffer. */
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
typedef struct {
    uint32_t sequence, actor, target, board;
    uint64_t time;
    ArticleAuditAction action;
    char actor_name[33];
} ArticleAuditRow;
typedef struct {
    uint32_t start, next, article, actor;
    unsigned count;
    ArticleAuditRow rows[8];
} ArticleAuditPage;
/** Filter the combined history using current authority. Errors discard the whole page. */
ArticleOutcome article_audit(const ArticleActor *actor, uint32_t current_board, uint32_t start,
                             uint32_t article, uint32_t actor_id, const char *actor_name,
                             ArticleAuditPage *out);

/** Worker-only management, independent of the displayed/current board.
 * Reauthorize actor and actual target on every call. No session mutation.
 * Author changes preserve local/imported behavior and emit only the existing
 * A journal record. Guest policy is published only after durable save.
 * SIGOP assignment requires administrator or an ancestor's SIGOP authority;
 * a direct SIGOP alone cannot replace itself. target=0 removes assignment.
 * Epoch notifications are owned values, empty for no-op/error. */
typedef struct {
    uint32_t previous, previous_epoch, current, current_epoch;
    int changed;
} ArticleRoleChange;
/** Journal the new author before publishing the change on the actual target board. */
ArticleOutcome article_author_set(const ArticleActor *actor, uint32_t id, uint32_t target);
/** Save the board guest policy before making it visible. */
ArticleOutcome article_guest_set(const ArticleActor *actor, uint32_t board, unsigned enabled);
/** Check delegation authority and return owned epoch changes. A zero target removes the role. */
ArticleOutcome article_sigop_set(const ArticleActor *actor, uint32_t board, uint32_t target,
                                 ArticleRoleChange *out);

/** Require management authority to withdraw an article that has replies. */
ArticleOutcome article_net_withdraw(const ArticleActor *actor, uint32_t board, uint32_t id,
                                    int confirmed);
/** For non-managers restrict changes to the latest article. NULL title requests withdrawal. */
ArticleOutcome article_wani_change(const ArticleActor *actor, uint32_t board, uint32_t id,
                                   int confirmed, const char *title);
/** Require confirmation before journaling a local withdrawal. Imported articles are excluded. */
ArticleOutcome article_withdraw(const ArticleActor *actor, uint32_t board, uint32_t id,
                                int confirmed);
/** Check ownership or management and posting permission. Journal before changing the title. */
ArticleOutcome article_retitle(const ArticleActor *actor, uint32_t board, uint32_t id,
                               const char *title);
/** Local moderation only: current board manager AND read access required.
 * Imported articles are allowed; withdrawn articles cannot be hidden/restored.
 * Restore clears this article's local flag, never an ancestor's or origin's
 * withdrawal. No extras/link event is emitted by either operation. */
ArticleOutcome article_hide(const ArticleActor *actor, uint32_t board, uint32_t id);
/** Recheck management and read access before reversing a hide. */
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
    char login[33];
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
 * caller. Hidden/withdrawn results contain only IDs and state, never title,
 * author or body. On any error the result and supplied body buffer are cleared.
 * NULL actor means guest. Inspection always rechecks the actual board's ACL.
 * No selection, seen-state or access-log side effect: the legacy worker keeps
 * those responsibilities until their own service extraction. */
typedef enum {
    ARTICLE_EMPTY,
    ARTICLE_VISIBLE,
    ARTICLE_CONCEALED,
    ARTICLE_WITHDRAWN
} ArticleViewState;
typedef struct {
    uint32_t id, board, parent;
    uint32_t root;
    uint64_t created;
    ArticleViewState state;
    int inspected_hidden;
    size_t body_size;
    char author[33], title[81];
} ArticleView;
/** Metadata-only read, constrained to the selected board. No body or read mark. */
ArticleOutcome article_header(const ArticleActor *actor, uint32_t board, uint32_t id,
                              ArticleView *out);
/** Read into caller storage. Inspection does not bypass board access. See ArticleViewState. */
ArticleOutcome article_read(const ArticleActor *actor, uint32_t id, int inspect, ArticleView *out,
                            char *body, size_t capacity);
/** Owned, bounded current-board pages. No body/hidden metadata is returned.
 * LIST returns up to 5 rows and the visible board total; SEARCH up to 8 rows
 * after at most 256 index candidates, with total=0 (no global count). next=0
 * means end; start=0 means first page. Reauthorize every call, not just page 1.
 * Errors clear the entire page. No SEEN/cursor/session state is mutated. */
typedef struct {
    uint32_t id, board, parent;
    char title[81], author[33];
    uint64_t created;
} ArticleSummary;
/** Select a related visible article; no body/read mark/audit/selection mutation.
 * Hidden parent chains move upward; hidden children/next siblings move forward,
 * previous siblings backward. A hidden current article may still navigate out.
 * id=0 means no visible neighbour. Invalid references/cycles fail closed and
 * all errors clear the caller-owned result. Recheck identity/board ACL per call. */
typedef enum { ARTICLE_PARENT, ARTICLE_CHILD, ARTICLE_NEXT, ARTICLE_PREVIOUS } ArticleDirection;
ArticleOutcome article_navigate(const ArticleActor *actor, uint32_t board, uint32_t current,
                                ArticleDirection direction, ArticleSummary *out);
typedef struct {
    uint32_t total, next;
    unsigned count, unread_mask;
    ArticleSummary rows[8];
} ArticlePage;
/** LIST returns up to five visible rows, total visible count and next visible ID.
 * SEARCH returns up to eight rows, no total and the first unscanned ID.
 * Both clear partial output on failure. A zero next cursor means end. */
ArticleOutcome article_list(const ArticleActor *actor, uint32_t board, uint32_t start,
                            ArticlePage *out);
/** Check visibility before looking in a body. An empty page can still have a continuation. */
ArticleOutcome article_search(const ArticleActor *actor, uint32_t board, uint32_t start,
                              const char *query, ArticlePage *out);
/** Member-only thread in either direction. A nonzero until enables the
 * inclusive time window, excluding undated rows. No read marks. */
ArticleOutcome article_vs_thread(const ArticleActor *actor, uint32_t board, uint32_t root,
                                 uint32_t cursor, int descending, uint64_t since, uint64_t until,
                                 ArticlePage *out);
/** A visible base and its visible descendants in article-ID order. Guests
 * require board read access. A nonzero cursor can follow an empty page. */
ArticleOutcome article_append_page(const ArticleActor *actor, uint32_t board, uint32_t root,
                                   uint32_t cursor, ArticlePage *out);
/** Authorized flat titles with the caller's individual unread markers.
 * A missing or empty query lists all visible titles. Does not mark articles. */
ArticleOutcome article_board_titles(const ArticleActor *actor, uint32_t board, uint32_t start,
                                    const char *query, ArticlePage *out);
/** Return member-only flat summaries in the requested direction without changing read state. */
ArticleOutcome article_browse_board(const ArticleActor *actor, uint32_t board, uint32_t start,
                                    int descending, ArticlePage *out);

typedef enum { ARTICLE_HERE, ARTICLE_ALL, ARTICLE_SUBTREE } ArticleScope;
/** NEWS metadata pages: inclusive timestamps; until=0 means no upper bound.
 * Unknown (zero) creation times are excluded. Scope root need not be readable
 * for ALL/SUBTREE, but every result's board must be. Scan at most 256 IDs,
 * return at most 8 rows, total=0. start=0 means 1; an empty continuation is
 * valid. No body reads, acknowledgement or check-time/session mutation. */
ArticleOutcome article_news_filtered(const ArticleActor *actor, uint32_t board, ArticleScope scope,
                                     uint32_t start, uint64_t since, uint64_t until, int unread,
                                     ArticlePage *out);
/** Use the same time and scope rules as article_news_filtered without testing read state. */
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
    uint32_t board;
    ArticleScope scope;
    const char *author, *query;
} ArticleFilter;
typedef struct {
    ArticleSummary article;
    uint32_t next;
} ArticleScan;
/** Return a page of authorized matches using the borrowed ArticleFilter. */
ArticleOutcome article_find(const ArticleActor *actor, const ArticleFilter *filter, uint32_t start,
                            ArticlePage *out);
/** Scan strictly before or after current. A zero result ID means no visible neighbour. */
ArticleOutcome article_flat_neighbour(const ArticleActor *actor, uint32_t board, uint32_t current,
                                      int backwards, ArticleSummary *out);
/** Return the first visible match from the inclusive start without changing read state. */
ArticleOutcome article_scan(const ArticleActor *actor, const ArticleFilter *filter, uint32_t start,
                            int descending, ArticleScan *out);
/** Whole thread containing article, in existing depth-first order. start=0
 * begins at its root; other cursors must belong to this thread and board.
 * Up to 8 visible rows, next=next visible node or 0. Hidden nodes contribute
 * no rows. root remains the thread identifier even for an empty hidden tree.
 * Depth is structural; indentation belongs to UI. Errors clear all output. */
typedef struct {
    ArticleSummary summary;
    uint32_t depth;
} ArticleTreeRow;
typedef struct {
    uint32_t root, next;
    unsigned count;
    ArticleTreeRow rows[8];
} ArticleTreePage;
/** Resolve the root and walk the thread in depth-first order. No read marks. */
ArticleOutcome article_tree(const ArticleActor *actor, uint32_t board, uint32_t target,
                            uint32_t start, ArticleTreePage *out);
/** Authenticated member's own read state. No target-member override; only
 * readable, effectively visible articles may be marked. Nonzero seen=read. */
ArticleOutcome article_mark_seen(const ArticleActor *actor, uint32_t board, uint32_t id, int seen);
/** thread=0 means whole board; otherwise use that article's containing thread.
 * total/first cover the whole scope; rows start at start (0=1), at most 8.
 * next is the next eligible ID or 0. Neither listing nor selecting first
 * acknowledges delivery. Every call rechecks identity/ACL; errors clear output. */
typedef struct {
    ArticleSummary summary;
    uint32_t root;
} ArticleUnreadRow;
typedef struct {
    uint32_t total, first, next;
    unsigned count;
    ArticleUnreadRow rows[8];
} ArticleUnreadPage;
/** List unread articles of the current member without acknowledging them. */
ArticleOutcome article_unread(const ArticleActor *actor, uint32_t board, uint32_t thread,
                              uint32_t start, ArticleUnreadPage *out);
/** Root threads, ascending IDs, inclusive start (0=1), up to 5 rows.
 * Replies/latest/unread include only effectively visible nodes. Latest means
 * greatest visible ID, not greatest timestamp; updated is that node's created.
 * Guests may list all threads; unread_only requires membership. No marking.
 * Total covers all qualifying roots; next is the next root or 0.
 * Output is owned, with no formatted dates/body/index pointers. Errors clear it. */
typedef struct {
    ArticleSummary summary;
    uint32_t replies, latest, unread;
    uint64_t updated, created;
    char author[33];
} ArticleNoteRow;
typedef struct {
    uint32_t total, next;
    unsigned count;
    int unread_known;
    ArticleNoteRow rows[5];
} ArticleNotesPage;
/** Restrict the member's unread root index to a time window. */
ArticleOutcome article_notes_window(const ArticleActor *actor, uint32_t board, uint32_t start,
                                    uint64_t since, uint64_t until, ArticleNotesPage *out);
/** Return root summaries with visible reply counts. Unread-only mode requires membership. */
ArticleOutcome article_notes(const ArticleActor *actor, uint32_t board, uint32_t start,
                             int unread_only, ArticleNotesPage *out);
/** Bounded forward/backward scan of roots or replies in posting order.
 * An optional query matches titles only. next is the inclusive continuation. */
ArticleOutcome article_browse_notes(const ArticleActor *actor, uint32_t board, uint32_t root,
                                    uint32_t start, int descending, int unread, const char *query,
                                    ArticlePage *out);
/** Catalog-order board discovery. start=0 means board 1; children_only filters
 * direct children of start (legacy menu-node listing). At most eight owned
 * rows; next is an inclusive catalog cursor. Visible locked boards keep title
 * and write capability but have unread_known=0. Guests never read seen state.
 * NEXTBOARD requires membership, skips current and wraps to board 1. id=0
 * means no other readable board with unread articles. No session/read mutation.
 * Recheck identity/grants on every call; errors clear all output. */
typedef struct {
    uint32_t id, parent, depth, unread;
    int writable, unread_known, has_children;
    char title[81];
} ArticleBoardRow;
typedef struct {
    uint32_t next;
    unsigned count;
    ArticleBoardRow rows[8];
} ArticleBoardsPage;
/** List visible titles. Read permission is checked separately for unread counts. */
ArticleOutcome article_boards(const ArticleActor *actor, uint32_t start, int children_only,
                              ArticleBoardsPage *out);
/** Skip current and wrap once. A zero ID means no other readable board with unread articles. */
ArticleOutcome article_next_board(const ArticleActor *actor, uint32_t current,
                                  ArticleBoardRow *out);
/** Terminal discovery uses effective visibility, including public titles that
 * require a separate board password. Tree roots also include boards visible
 * to a delegated SIGOP whose real parent is private. */
typedef enum { ARTICLE_BOARD_TREE, ARTICLE_BOARD_FLAT } ArticleBoardList;
/** Return the visible flat list or tree for the member without changing board selection. */
ArticleOutcome article_board_catalog(const ArticleActor *actor, ArticleBoardList mode,
                                     uint32_t parent, uint32_t start, ArticleBoardsPage *out);
/** Resolve a unique visible title with ASCII case folding. Ambiguity is an invalid query. */
ArticleOutcome article_board_named_folded(const ArticleActor *actor, const char *title,
                                          uint32_t *id);
/** Resolve a unique visible title by exact comparison. The result grants no read permission. */
ArticleOutcome article_board_named(const ArticleActor *actor, const char *title, uint32_t *id);

/** Import a visible article from the current board into the actor's own common
 * buffer. No posting/inspect override, read-state mutation or draft consumption.
 * Caller provides worker-owned scratch (CONTENT_BODY+1 for any valid article).
 * Scratch is cleared on every return, including successful persistence. */
ArticleOutcome article_import_buffer(const ArticleActor *actor, uint32_t board, uint32_t id,
                                     char *scratch, size_t capacity);
#endif
