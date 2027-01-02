/**
 * @file moderation.h
 * @brief Startup administrator roles and board-worker moderation journal.
 *
 * The board worker owns these operations after startup. Check journal health
 * separately from the in-memory predicates. Write failures must not be
 * interpreted as successful actions.
 */
#ifndef MODERATION_H
#define MODERATION_H
#include <stdint.h>

/** @brief Caller-owned snapshot of one committed moderation action. */
typedef struct {
    uint32_t sequence; /**< One-based journal position. */
    uint32_t target;   /**< Article for M, member for S or K. */
    uint32_t board;    /**< Current board on article lookup, zero for member actions. */
    uint32_t actor;    /**< Member that requested the action. */
    uint64_t time;     /**< Recorded timestamp in seconds, or zero when unavailable. */
    char kind;         /**< M for article visibility, S for suspension, K for chat removal. */
    int enabled;       /**< Set for hide, suspend or kick. Clear for restore or reinstate. */
} ModerationEntry;

/** @brief Read the current moderation journal position.
 * @return Last sequence number, zero if no actions have been recorded since initialization.
 */
uint32_t moderation_count(void);

/** @brief Read one committed action on the board worker without retaining history.
 * @param[in] sequence One-based journal number.
 * @param[out] entry Required destination. Article events report the current board.
 * @return One on success. A closed or broken store or an out-of-range request returns zero.
 * A read or validation failure also marks the store broken. Ignore the output on failure.
 */
int moderation_entry(uint32_t sequence, ModerationEntry *entry);

/** @brief Replace the administrator set before opening the journal.
 * @param[in] path Borrowed file name, or NULL to clear all assignments.
 * @return Nonzero on success, zero with no assignments if loading fails.
 */
int moderation_admins(const char *path);

/** @brief Check the startup role and current account activity.
 * @param[in] user Member number.
 * @return Nonzero for an active configured administrator.
 */
int moderation_admin(uint32_t user);

/** @brief Open and replay actions after the board index and administrators are ready.
 * @param[in] board_path Borrowed prefix for the moderation journal path.
 * @param[in] count Loaded article count used to bound replay.
 * @param[in] board_of Current-board callback retained for historical reads until close.
 * @param[in] was_on Article and recorded-board validator retained through replay and reads.
 * @return Nonzero on success. On failure call moderation_close() and discard partial state.
 */
int moderation_open(const char *board_path, uint32_t count, uint32_t (*board_of)(uint32_t),
                    int (*was_on)(uint32_t, uint32_t));

/** @brief Release the descriptor and article visibility flags, including after a failed open. */
void moderation_close(void);

/** @brief Inspect the journal fault flag independently of whether the journal is open.
 * @return Nonzero after a recorded storage or validation fault.
 */
int moderation_broken(void);

/** @brief Check the immutable startup assignment, even for inactive members.
 * @param[in] user Member number.
 * @return Nonzero if the member is protected from suspension and chat removal.
 */
int moderation_protected(uint32_t user);

/** @brief Record an authorized chat removal before the caller disconnects the participant.
 * @param[in] user Target member.
 * @param[in] actor Acting administrator.
 * @return Nonzero after commit, zero on refusal or failure. No chat state is replayed.
 */
int moderation_chat_kick(uint32_t user, uint32_t actor);

/** @brief Check suspension and membership approval for a member slot.
 * @param[in] user Member number.
 * @return Nonzero for a suspended or unapproved in-range member. Zero is not proof of identity.
 */
int moderation_suspended(uint32_t user);

/** @brief Read the member's in-memory revocation generation.
 * @param[in] user Member number.
 * @return Current generation, zero initially and for invalid numbers.
 */
uint32_t moderation_epoch(uint32_t user);

/**
 * @brief Check the two revocation signals for a member request on the board worker.
 * @param[in] user Account number supplied by the authenticated session.
 * @param[in] epoch Credential generation captured for this request.
 * @return Nonzero on suspension or generation mismatch, zero if neither was observed.
 * @note A zero result does not grant access. Callers own guest handling, storage health,
 * account lookup and operation-specific permissions. Suspension stops the epoch lookup.
 */
static inline int moderation_session_revoked(uint32_t user, uint32_t epoch) {
    return moderation_suspended(user) || moderation_epoch(user) != epoch;
}

/** @brief Advance the in-memory generation after a credential change.
 * @param[in] user Member number. Ignore zero and out-of-range values.
 */
void moderation_credentials_changed(uint32_t user);

/** @brief Commit a suspension change before publishing the new state and generation.
 * @param[in] user Target member.
 * @param[in] actor Acting administrator.
 * @param[in] suspend Nonzero to suspend, zero to reinstate.
 * @return Nonzero on commit or an authorized no-op, zero on refusal or failure.
 */
int moderation_suspend(uint32_t user, uint32_t actor, int suspend);

/** @brief Inspect the in-memory article flag without checking existence or read permission.
 * @param[in] article Article number.
 * @return Nonzero if hidden, zero for a clear or unallocated slot.
 */
int moderation_hidden(uint32_t article);

/** @brief Check board management scope and sync a visibility change before publishing it.
 * @param[in] article Article number validated by the caller.
 * @param[in] board Actual article board established by the caller.
 * @param[in] actor Acting member.
 * @param[in] hidden Nonzero to hide, zero to restore.
 * @return Nonzero on commit or an authorized no-op, zero on refusal or failure.
 */
int moderation_set(uint32_t article, uint32_t board, uint32_t actor, int hidden);
#endif
