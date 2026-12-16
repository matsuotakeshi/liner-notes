/**
 * @file
 * @brief Event-loop-owned public chat, presence, calls and private delivery.
 *
 * The session adapter supplies authenticated identities, privileges and settings.
 * Neither a connection number nor a member number authenticates a request.
 * All strings are borrowed NUL-terminated inputs. Callbacks are synchronous,
 * must not reenter the core and may not retain borrowed event pointers.
 */
#ifndef LINER_CHAT_CORE_H
#define LINER_CHAT_CORE_H
#include "app_limits.h"
#include "chat_types.h"
#include "chat_preferences.h"

/** @brief Optional event-loop hooks. Their context must outlive the hooks. */
typedef struct {
    void *context; /**< Borrowed adapter state, possibly NULL. */
    int (*save)(void *context,
                const ChatEvent *event); /**< Nonzero commits speech before broadcast. */
    int (*enabled)(void *context);       /**< Nonzero keeps public speech when the room empties. */
} ChatPersistence;

/** @brief Connection state. The core owns all inline copies, never the callback context. */
typedef struct {
    uint32_t revision;   /**< Most recent preference snapshot applied. */
    int used;            /**< Slot is registered. */
    int room;            /**< Participating in public chat. */
    int resident;        /**< Registration survives leaving the room. */
    int said;            /**< A send has consumed the shared interval. */
    int deny;            /**< Refuse incoming private messages. */
    char muted[32][33];  /**< Muted logins, empty slots start with NUL. */
    uint64_t last;       /**< Last rate-limited public or private send, in milliseconds. */
    uint64_t called_at;  /**< Last accepted call attempt, in milliseconds. */
    uint64_t generation; /**< Nonzero registration generation, unchanged on room entry. */
    int admin;           /**< Eligible for calls, supplied by the trusted adapter. */
    int called;          /**< A call has consumed its own interval. */
    ChatEvent identity;  /**< Connection and member identity. Text holds the memo. */
    ChatNotify notify;   /**< Registered synchronous delivery callback. */
    void *context;       /**< Borrowed until this registration is removed. */
} ChatPeer;

/** @brief Zero-initialize once before use. Never reset while peers are registered. */
typedef struct {
    ChatPeer peers[CONNECTION_MAX];  /**< Registered slots, including members outside the room. */
    ChatEvent history[CHAT_HISTORY]; /**< Oldest first. No private events. */
    unsigned history_count;          /**< Number of valid history entries. */
    uint64_t next_generation;        /**< Last issued generation. Never wraps. */
    ChatPersistence persistence;     /**< Optional hooks, zero for memory-only chat. */
} ChatCore;

/**
 * @brief Seed history before accepting connections. No callback or write occurs.
 * @param[in,out] core Event-loop-owned chat state.
 * @param[in] event Borrowed log record, NULL is rejected.
 * @return 1 for valid public speech copied without a live connection or replay flag, 0 otherwise.
 */
int chat_core_restore_public(ChatCore *core, const ChatEvent *event);

/**
 * @brief Validate a nonempty UTF-8 string within CHAT_TEXT bytes.
 * @param[in] text Borrowed NUL-terminated string.
 * @return 1 for valid text excluding C0, DEL and C1 controls, otherwise 0.
 */
int chat_core_text_valid(const char *text);

/**
 * @brief Change private reception for this registration only.
 * @param[in,out] core Event-loop-owned chat state.
 * @param[in] id Connection number.
 * @param[in] enabled Nonzero permits reception subject to mutes.
 * @return 1 if registered, 0 if absent.
 */
int chat_core_receive(ChatCore *core, unsigned long id, int enabled);

/**
 * @brief Change one local mute slot. Removing an absent mute succeeds.
 * @param[in,out] core Event-loop-owned chat state.
 * @param[in] id Connection number.
 * @param[in] login Other login, up to 32 bytes.
 * @param[in] enabled Nonzero adds a mute. Zero removes it.
 * @return 1 on success, 0 for invalid input, unknown new target or exhausted slots.
 */
int chat_core_mute(ChatCore *core, unsigned long id, const char *login, int enabled);

/**
 * @brief Emit reception mode, mute entries and an end event for a registered peer.
 * @param[in] core Event-loop-owned chat state.
 * @param[in] id Connection number.
 */
void chat_core_settings(ChatCore *core, unsigned long id);

/**
 * @brief Copy settings to all registrations of this member at or below the supplied revision.
 * @param[in,out] core Event-loop-owned chat state.
 * @param[in] user Authenticated member number.
 * @param[in] settings Trusted snapshot, copied during the call.
 */
void chat_core_apply_preferences(ChatCore *core, uint32_t user, const ChatPreferences *settings);

/**
 * @brief Enter with revision-zero defaults. See chat_core_join_config().
 * @param[in,out] core Event-loop-owned chat state.
 * @param[in] id Connection number.
 * @param[in] user Authenticated member number.
 * @param[in] login Valid member login, at most 32 bytes.
 * @param[in] name Valid display name, at most 80 bytes.
 * @param[in] notify Synchronous non-NULL callback.
 * @param[in] context Borrowed callback state, valid for the registration lifetime.
 * @return 1 if joined, 0 on rejection or duplicate entry.
 */
int chat_core_join(ChatCore *core, unsigned long id, uint32_t user, const char *login,
                   const char *name, ChatNotify notify, void *context);

/**
 * @brief Register a resident connection or refresh preferences for the same member.
 * @param[in,out] core Event-loop-owned chat state.
 * @param[in] id Connection number.
 * @param[in] user Authenticated member number.
 * @param[in] login Valid member login, at most 32 bytes.
 * @param[in] name Valid display name, at most 80 bytes.
 * @param[in] notify Synchronous non-NULL callback.
 * @param[in] context Borrowed callback state, valid for the registration lifetime.
 * @param[in] settings Trusted snapshot, copied during the call.
 * @return 1 if registered, 0 on identity conflict, invalid new peer, full table or generation
 * exhaustion.
 * @note An existing connection keeps its original callback and identity. New peers inherit newer
 * settings from active registrations.
 */
int chat_core_register(ChatCore *core, unsigned long id, uint32_t user, const char *login,
                       const char *name, ChatNotify notify, void *context,
                       const ChatPreferences *settings);

/**
 * @brief Enter the room, replay visible history, then announce entry.
 * @param[in,out] core Event-loop-owned chat state.
 * @param[in] id Connection number.
 * @param[in] user Authenticated member number.
 * @param[in] login Valid member login, at most 32 bytes.
 * @param[in] name Valid display name, at most 80 bytes.
 * @param[in] notify Synchronous non-NULL callback.
 * @param[in] context Borrowed callback state, valid for the registration lifetime.
 * @param[in] settings Trusted snapshot, copied during the call.
 * @return 1 if joined, 0 on duplicate entry or registration failure.
 * @note Supply a valid name and callback even for a registered peer. Replay uses the supplied
 * callback. Live events use the registered callback.
 */
int chat_core_join_config(ChatCore *core, unsigned long id, uint32_t user, const char *login,
                          const char *name, ChatNotify notify, void *context,
                          const ChatPreferences *settings);

/**
 * @brief Announce departure and trim history after the last participant leaves.
 * @param[in,out] core Event-loop-owned chat state.
 * @param[in] id Connection number.
 * @note No effect outside the room. A join without prior registration releases its slot on leave.
 */
void chat_core_leave(ChatCore *core, unsigned long id);

/**
 * @brief Remove a registration. Emit leave if in the room, otherwise disconnect.
 * @param[in,out] core Event-loop-owned chat state.
 * @param[in] id Connection number.
 */
void chat_core_disconnect(ChatCore *core, unsigned long id);

/**
 * @brief Set call eligibility for an existing registration.
 * @param[in,out] core Event-loop-owned chat state.
 * @param[in] id Connection number.
 * @param[in] enabled Nonzero for an administrator verified by the caller.
 */
void chat_core_admin(ChatCore *core, unsigned long id, int enabled);

/**
 * @brief Copy or clear a one-line presence memo.
 * @param[in,out] core Event-loop-owned chat state.
 * @param[in] id Connection number.
 * @param[in] text Empty to clear, otherwise valid text up to 80 bytes.
 * @return 1 on success, 0 for an absent peer or invalid memo.
 */
int chat_core_memo(ChatCore *core, unsigned long id, const char *text);

/**
 * @brief Notify other registered administrators. A valid attempt starts a 30-second interval.
 * @param[in,out] core Event-loop-owned chat state.
 * @param[in] id Connection number.
 * @param[in] text Borrowed message text.
 * @param[in] now Monotonic timestamp in milliseconds.
 * @return Count of accepting callbacks, -1 if too soon, -2 for absent sender or invalid text.
 */
int chat_core_call(ChatCore *core, unsigned long id, const char *text, uint64_t now);

/**
 * @brief Send all registered identities and a presence terminator to a registered peer.
 * @param[in] core Event-loop-owned chat state.
 * @param[in] id Connection number.
 */
void chat_core_online(ChatCore *core, unsigned long id);

/**
 * @brief Copy presence rows for a matching member and connection.
 * @param[in] core Event-loop-owned chat state.
 * @param[in] id Connection number.
 * @param[in] user Authenticated member number.
 * @param[in] room_only Nonzero restricts the requester and rows to the room.
 * @param[out] out Caller storage. Count is zero on rejection.
 * @return 1 on success, 0 on rejection. Only rows below the returned count are valid.
 */
int chat_core_presence(ChatCore *core, unsigned long id, uint32_t user, int room_only,
                       ChatPresence *out);

/**
 * @brief Save public speech before adding it to history and broadcasting.
 * @param[in,out] core Event-loop-owned chat state.
 * @param[in] id Connection number.
 * @param[in] text Borrowed message text.
 * @param[in] now Monotonic timestamp in milliseconds.
 * @return 1 broadcast, 0 invalid text or not in room, -1 too soon, -4 save failed.
 * @note A failed save consumes the shared 500 ms interval but produces no history or broadcast.
 */
int chat_core_say(ChatCore *core, unsigned long id, const char *text, uint64_t now);

/**
 * @brief Send room identities and a presence terminator to a registered peer.
 * @param[in] core Event-loop-owned chat state.
 * @param[in] id Connection number.
 */
void chat_core_who(ChatCore *core, unsigned long id);

/**
 * @brief Bind a deferred private delivery to the current registration.
 * @param[in] core Event-loop-owned chat state.
 * @param[in] from Sending connection.
 * @param[in] to Destination connection.
 * @return Nonzero destination generation for distinct registered peers, otherwise zero. Does not
 * check reception settings.
 */
uint64_t chat_core_target_generation(ChatCore *core, unsigned long from, unsigned long to);

/**
 * @brief Check for distinct registered endpoints without reserving a destination.
 * @param[in] core Event-loop-owned chat state.
 * @param[in] from Sending connection.
 * @param[in] to Destination connection.
 * @return 1 if both exist and differ, otherwise 0.
 */
int chat_core_target(ChatCore *core, unsigned long from, unsigned long to);

/**
 * @brief Deliver directly to the selected registration without saving or broadcasting.
 * @param[in,out] core Event-loop-owned chat state.
 * @param[in] from Sending connection.
 * @param[in] to Destination connection.
 * @param[in] generation Generation captured when selecting the destination.
 * @param[in] text Borrowed message text.
 * @param[in] now Monotonic timestamp in milliseconds.
 * @return 1 accepted, -2 stale or unavailable destination, self, missing sender or delivery
 * failure, -3 denied or muted, 0 invalid text, -1 too soon.
 * @note Only successful inbound delivery consumes the shared 500 ms interval. Sender echo is best
 * effort.
 */
int chat_core_private_scoped(ChatCore *core, unsigned long from, unsigned long to,
                             uint64_t generation, const char *text, uint64_t now);

/**
 * @brief Send immediately using the current generation. Use chat_core_private_scoped() for
 * deferred input.
 * @param[in,out] core Event-loop-owned chat state.
 * @param[in] from Sending connection.
 * @param[in] to Destination connection.
 * @param[in] text Borrowed message text.
 * @param[in] now Monotonic timestamp in milliseconds.
 * @return Same outcomes as chat_core_private_scoped().
 */
int chat_core_private(ChatCore *core, unsigned long from, unsigned long to, const char *text,
                      uint64_t now);

#endif
