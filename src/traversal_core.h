#ifndef TRAVERSAL_CORE_H
#define TRAVERSAL_CORE_H
#include <stdint.h>
/** @file
 * @brief Session-owned reader and checkpoint windows. No UI, storage or ACL decisions.
 */
typedef struct {
    int active, automatic, cancel_pending;
} ReaderState;
typedef struct {
    uint32_t cursor;
    int descending;
} ReaderPosition;
typedef enum { READER_REPEAT, READER_PREVIOUS, READER_FORWARD, READER_BACKWARD } ReaderMove;
ReaderPosition reader_move(ReaderMove, uint32_t current, int descending, uint32_t distance);
void reader_stop(ReaderState *, int pending);
/* Call only after the caller checks the completion's session and slot. */
int reader_cancel_completion(ReaderState *, int sequence);
void reader_complete(ReaderState *, int sequence, int selected, int failed);

/* Public CHECK selectors match the first three MemberCheckKind values.
 * Other checkpoint kinds are private to their respective scan commands. */
enum {
    CHECK_TARGET_ARTICLES = 0,
    CHECK_TARGET_MAIL = 1,
    CHECK_TARGET_FILES = 2,
    CHECK_TARGET_INVALID = 3
};
typedef struct {
    char key[80];
    int scope, automatic, committing, active, pending, finished;
    uint32_t board, cursor;
    uint64_t since, until;
} CheckTraversal;

/**
 * @brief Convert the active window to a zero-based CHECK service number.
 * @param[in] check Borrowed session state, including inactive windows.
 * @return The service number, or CHECK_TARGET_INVALID if no window is active.
 */
static inline unsigned check_traversal_kind(const CheckTraversal *check) {
    return check->active ? (unsigned)check->active - 1 : CHECK_TARGET_INVALID;
}

typedef struct {
    unsigned kind;
    uint64_t until;
    char key[80];
} CheckCommit;
void check_traversal_reset(CheckTraversal *);
void check_traversal_begin(CheckTraversal *, unsigned kind, uint64_t since, uint64_t until);
void check_traversal_page(CheckTraversal *, int has_end, uint32_t next);
int check_traversal_commit(const CheckTraversal *, CheckCommit *);
void check_traversal_committed(CheckTraversal *, int saved);
int check_traversal_auto_ready(const CheckTraversal *, int page, int pending, int closing,
                               int drained);
#endif
