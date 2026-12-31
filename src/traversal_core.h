#ifndef TRAVERSAL_CORE_H
#define TRAVERSAL_CORE_H
#include <stdint.h>
/** @file
 * @brief Session-owned reader and checkpoint windows. No UI, storage or ACL decisions.
 */

/** Reading flags for a single session. */
typedef struct {
    int active;         /**< Whether the reader is active. */
    int automatic;      /**< Whether to advance automatically. */
    int cancel_pending; /**< Consume on the next checked completion. */
} ReaderState;

/** Position for the next reader request. */
typedef struct {
    uint32_t cursor; /**< First ID to consider, or zero for no position. */
    int descending;  /**< Nonzero for descending ID order. */
} ReaderPosition;

/** Supported moves relative to the current content ID. */
typedef enum { READER_REPEAT, READER_PREVIOUS, READER_FORWARD, READER_BACKWARD } ReaderMove;

/**
 * @brief Calculate a reader position without loading a row.
 * @param[in] move REPEAT keeps the position. PREVIOUS reverses the direction for one ID.
 * @param[in] id Current content ID.
 * @param[in] descending Direction before this move.
 * @param[in] distance ID delta used only by FORWARD and BACKWARD.
 * @return Cursor and direction. A step outside the ID range yields cursor zero.
 */
ReaderPosition reader_move(ReaderMove move, uint32_t id, int descending, uint32_t distance);

/**
 * @brief Stop manual and automatic reading.
 * @param[in,out] r Session reader state.
 * @param[in] pending Whether an outstanding completion may need cancellation.
 */
void reader_stop(ReaderState *r, int pending);

/**
 * @brief Consume the cancellation flag after the caller checks session and slot.
 * @param[in,out] r Session reader state. Even a nonsequence reply clears the flag.
 * @param[in] sequence Whether this completion belongs to a reader sequence.
 * @return Nonzero if the caller must discard the sequence completion.
 */
int reader_cancel_completion(ReaderState *r, int sequence);

/**
 * @brief Apply a completion that was not cancelled.
 * @param[in,out] r Reader state. Only the active flag may change.
 * @param[in] sequence Whether the reply belongs to a reader sequence.
 * @param[in] selected Nonzero keeps a sequence active, zero ends it.
 * @param[in] failed A failure outside a sequence also ends reading.
 */
void reader_complete(ReaderState *r, int sequence, int selected, int failed);

/** Public CHECK selectors match the first three MemberCheckKind values.
 * Other checkpoint kinds are private to their respective scan commands. */
enum {
    CHECK_TARGET_ARTICLES = 0,
    CHECK_TARGET_MAIL = 1,
    CHECK_TARGET_FILES = 2,
    CHECK_TARGET_INVALID = 3
};

/** Active selection, page state and time bounds for CHECK. */
typedef struct {
    char key[80];    /**< Checkpoint key scoped to the selected service. */
    int scope;       /**< Article scope for this selection. */
    int automatic;   /**< Whether to save automatically when ready. */
    int committing;  /**< A save reply is outstanding. */
    int active;      /**< Zero when inactive, otherwise one plus the service number. */
    int pending;     /**< A page reply is outstanding. */
    int finished;    /**< The last page supplied an end marker and no next cursor. */
    uint32_t board;  /**< Selected board for article scans. */
    uint32_t cursor; /**< Service-specific page position. */
    uint64_t since;  /**< Lower bound held across pages. */
    uint64_t until;  /**< Upper bound retained for retries. */
} CheckTraversal;

/**
 * @brief Convert the active window to a zero-based CHECK service number.
 * @param[in] check Borrowed session state, including inactive windows.
 * @return The service number, or CHECK_TARGET_INVALID if no window is active.
 */
static inline unsigned check_traversal_kind(const CheckTraversal *check) {
    return check->active ? (unsigned)check->active - 1 : CHECK_TARGET_INVALID;
}

/** Self-contained request for the checkpoint worker. */
typedef struct {
    unsigned kind;  /**< Zero-based CHECK selector. */
    uint64_t until; /**< Upper time bound to save. */
    char key[80];   /**< Checkpoint key scoped to the selected service. */
} CheckCommit;

/**
 * @brief Discard window bounds, page position and page status.
 * @param[in,out] c Session window. Selection, automatic mode and commit flag survive.
 */
void check_traversal_reset(CheckTraversal *c);

/**
 * @brief Open the selected window from a validated checkpoint result.
 * @param[in,out] c Session state with key, scope and board already selected.
 * @param[in] kind Zero-based CHECK selector below CHECK_TARGET_INVALID.
 * @param[in] since Lower time bound returned by the worker.
 * @param[in] until Upper bound to retain across pages and any save retries.
 */
void check_traversal_begin(CheckTraversal *c, unsigned kind, uint64_t since, uint64_t until);

/**
 * @brief Clear the page wait and record whether the final page was reached.
 * @param[in,out] c Session window for this reply.
 * @param[in] has_end Whether the response supplied page metadata.
 * @param[in] next Continuation cursor. Zero ends a window only with page metadata.
 */
void check_traversal_page(CheckTraversal *c, int has_end, uint32_t next);

/**
 * @brief Prepare a save request without advancing the stored checkpoint.
 * @param[in] c Session window. The caller controls outstanding operations.
 * @param[out] out Separate destination for the copied kind, time and key, cleared on failure.
 * @return One for an active, finished window. Zero otherwise.
 */
int check_traversal_commit(const CheckTraversal *c, CheckCommit *out);

/**
 * @brief Consume a save result and clear the commit flag.
 * @param[in,out] c Session window that supplied the save request.
 * @param[in] saved Success closes the window. Failure disables automatic mode
 *     and preserves the same window for an explicit retry.
 */
void check_traversal_committed(CheckTraversal *c, int saved);

/**
 * @brief Check whether a finished automatic traversal may request a save.
 * @param[in] c Current session window.
 * @param[in] page Whether displayed text still awaits paging.
 * @param[in] pending Whether a worker operation is outstanding.
 * @param[in] closing Whether the session is closing.
 * @param[in] drained Output readiness. The caller may check the queue separately.
 * @return Nonzero if the window is ready and the supplied conditions allow saving.
 */
int check_traversal_auto_ready(const CheckTraversal *c, int page, int pending, int closing,
                               int drained);
#endif
