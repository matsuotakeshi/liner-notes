#ifndef MODERATION_H
#define MODERATION_H
#include <stdint.h>
/* Immutable startup roles; all APIs owned by the board worker after startup. */
typedef struct {
    uint32_t sequence, target, board, actor;
    uint64_t time;
    char kind;
    int enabled;
} ModerationEntry;
uint32_t moderation_count(void);
/** Read one committed action on the board worker without retaining history.
 * @param sequence One-based journal number.
 * @param[out] entry On success, the action with the current board for article events.
 * @return One on success. An out-of-range request returns zero. A read or
 * validation failure also marks the store broken. Ignore the output on failure.
 */
int moderation_entry(uint32_t sequence, ModerationEntry *entry);
int moderation_admins(const char *path);
int moderation_admin(uint32_t user);
int moderation_open(const char *board_path, uint32_t count, uint32_t (*board_of)(uint32_t),
                    int (*was_on)(uint32_t, uint32_t));
void moderation_close(void);
int moderation_broken(void);
int moderation_protected(uint32_t user);
int moderation_chat_kick(uint32_t user, uint32_t actor);
int moderation_suspended(uint32_t user);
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

void moderation_credentials_changed(uint32_t user);
int moderation_suspend(uint32_t user, uint32_t actor, int suspend);
int moderation_hidden(uint32_t article);
/* Append + fsync before publishing state; failures disable board access. */
int moderation_set(uint32_t article, uint32_t board, uint32_t actor, int hidden);
#endif
