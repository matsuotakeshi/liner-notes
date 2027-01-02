#ifndef LINER_MEMBER_INDEX_H
#define LINER_MEMBER_INDEX_H

/** @file
 * @brief Worker-private account and read page caches derived from RTMEMB01.
 * Serialize all access with the member journal. No access policy is enforced here.
 */
#include "chat_preferences.h"
#include "member_record.h"

/** @brief Cached metadata for an optional journal-backed draft. */
typedef struct {
    uint32_t board;    /**< Destination board, zero when the slot is vacant. */
    uint32_t parent;   /**< Reply target, zero for a new topic. */
    uint32_t revision; /**< Current version, retained even when a draft is removed. */
    uint32_t length;   /**< Body size in bytes, excluding the terminator. */
    uint64_t offset;   /**< Body position in the open journal, valid while occupied. */
    char title[81];    /**< Cached title. Check termination before using a restored cell. */
} DraftIndex;

/** @brief Rebuildable account cell. Its layout also determines the checkpoint cell size.
 * @warning The cell includes private authentication material. Never expose it to adapters.
 */
typedef struct {
    DraftIndex draft;              /**< Draft metadata for this account. */
    int level;                     /**< Recorded membership level. */
    int pending;                   /**< Whether approval is still required. */
    int deleted;                   /**< Removal kind, zero for a non-retired account. */
    uint32_t removed_actor;        /**< Member ID recorded on removal. */
    uint64_t removed_time;         /**< Timestamp recorded on removal. */
    uint32_t groups;               /**< First word of group membership bits. */
    uint32_t group_high[3];        /**< Remaining membership words in ascending order. */
    unsigned columns;              /**< Stored terminal width, possibly unset. */
    unsigned rows;                 /**< Stored terminal height, possibly unset. */
    unsigned aux;                  /**< Additional flags from the extended preference record. */
    int editor;                    /**< Saved editor selection. */
    uint32_t mail_notify_revision; /**< Revision for changes to mail notifications. */
    uint32_t chat_revision;        /**< Revision shared by chat reception and mutes. */
    uint32_t muted[CHAT_MUTE_CAPACITY]; /**< Muted member IDs with zero for free slots. */
    int mail_notify_deny;               /**< Mail notifications disabled. */
    int chat_deny;                      /**< Chat reception disabled. */
    int preferences;                    /**< Whether any display preferences were recorded. */
    int language;                       /**< Language value from the last preference record. */
    int pager;                          /**< Page pause setting from the last preference record. */
    char name[33];                      /**< Reserved login name, retained on removal. */
    unsigned char salt[MEMBER_SALT_BYTES]; /**< Password salt, cleared on removal. */
    unsigned char hash[MEMBER_HASH_BYTES]; /**< Password verifier, cleared on removal. */
    uint32_t last_seen; /**< Upper bound for scanning read flags, which may contain holes. */
} User;

/** @brief Fixed page geometry used by the read index. */
enum {
    SEEN_PAGE_BYTES = 512,                   /**< Size of one cached bitmap in bytes. */
    SEEN_PAGE_ARTICLES = SEEN_PAGE_BYTES * 8 /**< Number of article bits in one page. */
};

/** @brief Open both caches and restore their shared journal checkpoint if possible.
 * @param[in] path Borrowed journal path used to locate the working indexes.
 * @param[in] fd Locked journal descriptor, retained by the caller.
 * @param[out] count Allocated member count on restoration only.
 * @param[out] profile_required Profile policy marker on restoration only.
 * @retval 1 Both caches match the same journal and metadata.
 * @retval 0 Both caches were reset for replay. Both outputs remain untouched.
 * @note The indexes remain open in either case. Fatal working-index errors exit the worker.
 * @see member_index_close, member_index_discard
 */
int member_index_open(const char *path, int fd, uint32_t *count, int *profile_required);

/** @brief Write or invalidate both checkpoints in restoration order.
 * @param[in] fd Locked journal descriptor borrowed for the signature.
 * @param[in] count Allocated member count, including retired names.
 * @param[in] profile_required Profile policy marker to checkpoint with the count.
 * @pre Call only for a healthy journal before closing its indexes.
 * @note The writes are sequential. Restoration validates the pair together.
 */
void member_index_checkpoint(int fd, uint32_t count, int profile_required);

/** @brief Release prepared statements and both caches, invalidating borrowed cells.
 * @post The caller still owns the journal descriptor.
 */
void member_index_close(void);

/** @brief Roll back both working indexes after a failed journal replay.
 * @pre The caller still holds the journal lock.
 * @post Statements and cells are released. Neither cache publishes partial rows.
 */
void member_index_discard(void);

/** @brief Access a working account cell under the journal lock.
 * @param[in] slot Zero-based slot chosen by the caller.
 * @return Borrowed mutable cell. Copy needed values before another account lookup.
 * @pre The index is open. The caller checks the slot and account state.
 */
User *member_index_user(uint64_t slot);

/** @brief Access the bitmap containing a given article position.
 * @param[in] id One-based member ID.
 * @param[in] article Position used to select the page, including zero for the first page.
 * @return Borrowed mutable page start. Copy needed bytes before another page lookup.
 * @pre The read index is open and the caller holds the journal lock.
 */
unsigned char *member_index_page(uint32_t id, uint32_t article);

/** @brief Look up a login reservation without checking account status.
 * @param[in] name Borrowed NUL-terminated login.
 * @return One-based member ID, including retired accounts, or zero if absent or closed.
 */
uint32_t member_index_find(const char *name);

/** @brief Index a durable account name during journal insertion or replay.
 * @param[in] name Validated unique login borrowed through statement reset.
 * @param[in] id Assigned one-based member ID.
 * @pre The account index is open. A duplicate mapping is a fatal index error.
 */
void member_index_remember(const char *name, uint32_t id);

/** @brief Check cached title termination and load the body of an occupied draft.
 * @param[in] fd Borrowed journal descriptor. Seeking may change its position.
 * @param[in] draft Borrowed metadata belonging to this journal.
 * @param[out] body Caller buffer, untouched on vacancy. Discard contents on failure.
 * @param[in] capacity Buffer size in bytes, including room for the terminator.
 * @retval 1 Valid vacant slot or a complete NUL-terminated body.
 * @retval 0 Unterminated title, invalid destination or range, or failed journal read.
 */
int member_index_read_draft(int fd, const DraftIndex *draft, char *body, size_t capacity);

#endif
