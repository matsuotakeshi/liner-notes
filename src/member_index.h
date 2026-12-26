#ifndef LINER_MEMBER_INDEX_H
#define LINER_MEMBER_INDEX_H

/** @file
 * @brief Worker-private account and read page caches derived from RTMEMB01.
 * Serialize all access with the member journal. No access policy is enforced here.
 */
#include "chat_preferences.h"
#include "member_record.h"

typedef struct {
    uint32_t board, parent, revision, length;
    uint64_t offset;
    char title[81];
} DraftIndex;
typedef struct {
    DraftIndex draft;
    int level, pending, deleted;
    uint32_t removed_actor;
    uint64_t removed_time;
    uint32_t groups, group_high[3];
    unsigned columns, rows, aux;
    int editor;
    uint32_t mail_notify_revision;
    uint32_t chat_revision;
    uint32_t muted[CHAT_MUTE_CAPACITY];
    int mail_notify_deny, chat_deny;
    int preferences, language, pager;
    char name[33];
    unsigned char salt[MEMBER_SALT_BYTES], hash[MEMBER_HASH_BYTES];
    uint32_t last_seen;
} User;

/** Each read cell holds 4096 flags. Keep the existing on-disk key and page size. */
enum { SEEN_PAGE_BYTES = 512, SEEN_PAGE_ARTICLES = SEEN_PAGE_BYTES * 8 };

/** Borrow the locked journal descriptor. Return 1 with restored metadata, or 0
 * with both caches reset for replay and both outputs untouched. */
int member_index_open(const char *path, int fd, uint32_t *count, int *profile_required);

/** Checkpoint both caches before closing the journal, only on clean shutdown. */
void member_index_checkpoint(int fd, uint32_t count, int profile_required);

/** Release both caches, invalidating all cell pointers. */
void member_index_close(void);

/** Borrow a zero-based account slot. Do not retain across cache walks. */
User *member_index_user(uint64_t slot);

/** Borrow a read page by one-based member ID and article. Copy before another lookup. */
unsigned char *member_index_page(uint32_t id, uint32_t article);

/** Return a reserved login ID, including retired names, or zero if absent. */
uint32_t member_index_find(const char *name);

/** Publish a validated, durable account name while inserting or replaying a row. */
void member_index_remember(const char *name, uint32_t id);

/** Validate the cached title and read any draft body from the borrowed journal. */
int member_index_read_draft(int fd, const DraftIndex *draft, char *body, size_t capacity);

#endif
