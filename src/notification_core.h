#ifndef LINER_NOTIFICATION_CORE_H
#define LINER_NOTIFICATION_CORE_H
#include <stdint.h>

/**
 * @file
 * @brief Queue authorized notices separately from private mail counts.
 * The event loop owns the state for each connection and supplies trusted
 * session snapshots. The caller handles authentication and output.
 */

/** @brief Reasons to defer delivery. Mail observes all flags. Announcements
 * observe only the flags through NOTICE_PAGE. */
enum {
    NOTICE_DOOR = 1u << 0,     /**< Door session. */
    NOTICE_BINARY = 1u << 1,   /**< Binary protocol. */
    NOTICE_TRANSFER = 1u << 2, /**< File transfer. */
    NOTICE_SECRET = 1u << 3,   /**< Secret input. */
    NOTICE_PENDING = 1u << 4,  /**< Pending operation. */
    NOTICE_PAGE = 1u << 5,     /**< Page stop. */
    NOTICE_EDITOR = 1u << 6,   /**< Editor. */
    NOTICE_TIMER = 1u << 7,    /**< Timer. */
    NOTICE_INPUT = 1u << 8,    /**< Input in progress. */
    NOTICE_CHAT = 1u << 9,     /**< Chat. */
    NOTICE_SCAN = 1u << 10     /**< Scan. */
};

/** @brief Snapshot for the connection that owns the notification state. */
typedef struct {
    uint32_t user;           /**< Current member, zero when not logged in. */
    unsigned blocked;        /**< Combined delivery flags. */
    int active;              /**< Connection is in use. */
    int closing;             /**< Stop accepting new notices while closing. */
    int interactive;         /**< Session currently accepts terminal interaction. */
    int restore_interactive; /**< Return to interactive mode after binary traffic. */
} NotificationAudience;

/** @brief One member's mail preference and pending delivery count. */
typedef struct {
    int denied;        /**< Nonzero suppresses mail notifications. */
    uint32_t revision; /**< Last accepted preference revision. */
    uint32_t arrivals; /**< Undelivered arrivals, saturated at UINT32_MAX. */
} NotificationMail;

/** @brief Zero-initialize per connection. Reset private state on account changes. */
typedef struct {
    NotificationMail mail;    /**< Holds counts without message content. */
    char announcements[4096]; /**< Owned CRLF-delimited notices with a trailing NUL. */
} NotificationState;

/**
 * @brief Check whether a session or its UI can apply a preference snapshot.
 * Equal revisions let a reset adapter restore its separate copy.
 * @param[in] current_user Member currently using this session.
 * @param[in] current_revision Last revision applied to this copy.
 * @param[in] user Owner of the supplied preference.
 * @param[in] revision Revision of the supplied preference.
 * @return Nonzero for the same nonzero member and an equal or newer revision.
 */
static inline int notification_mail_applies(uint32_t current_user, uint32_t current_revision,
                                            uint32_t user, uint32_t revision) {
    return user && current_user == user && revision >= current_revision;
}

/**
 * @brief Reset mail state at login without discarding announcements.
 * @param[in,out] state Connection state whose mail preference and count are reset.
 */
void notification_mail_reset(NotificationState *state);

/**
 * @brief Discard private arrivals on logout or revocation.
 * @param[in,out] state Connection state. Preferences and announcements survive.
 */
void notification_mail_discard(NotificationState *state);

/**
 * @brief Apply an eligible preference, dropping pending arrivals on denial.
 * @param[in,out] state Connection state holding the current preference revision.
 * @param[in] current Current member of this connection.
 * @param[in] user Owner of the supplied preference.
 * @param[in] deny Nonzero to suppress mail notices.
 * @param[in] revision Revision to compare with the stored snapshot.
 */
void notification_mail_preference(NotificationState *state, uint32_t current, uint32_t user,
                                  int deny, uint32_t revision);

/**
 * @brief Count one arrival for an eligible recipient without displaying it.
 * Interactive sessions can keep counting during a temporary binary transfer
 * if they will resume terminal interaction.
 * @param[in,out] state Connection state holding the mail count.
 * @param[in] audience Borrowed session snapshot for this connection.
 * @param[in] recipient Nonzero recipient ID to match against the member.
 */
void notification_mail_arrived(NotificationState *state, const NotificationAudience *audience,
                               uint32_t recipient);

/**
 * @brief Consume the aggregate once, only when delivery is permitted.
 * @param[in,out] state Connection state with the current member's arrivals.
 * @param[in] audience Borrowed session snapshot for this connection.
 * @return Number consumed. Zero if none are queued or delivery is blocked.
 */
uint32_t notification_mail_take(NotificationState *state, const NotificationAudience *audience);

/**
 * @brief Append one authorized administrator announcement and CRLF together.
 * @param[in,out] state Connection state, unchanged on rejection.
 * @param[in] audience Active interactive session, including a guest, not closing.
 * @param[in] text Borrowed NUL-terminated notice separate from the queue.
 * @return One if queued, zero for an ineligible session or insufficient space.
 */
int notification_announce(NotificationState *state, const NotificationAudience *audience,
                          const char *text);

/**
 * @brief Inspect queued notices without consuming them, even while closing.
 * @param[in] state Connection state owning the notice text.
 * @param[in] audience Snapshot whose flags determine whether output must wait.
 * @return NULL if blocked or empty. Otherwise the borrowed string is valid
 *         until the next append, clear or disposal of the connection state.
 */
const char *notification_announcement_peek(const NotificationState *state,
                                           const NotificationAudience *audience);

/**
 * @brief Empty the announcement queue without consuming mail.
 * @param[in,out] state Connection state. Any borrowed notice expires.
 */
void notification_announcement_clear(NotificationState *state);
#endif
