#ifndef CHAT_H
#define CHAT_H

/** @file
 * @brief Event-loop interface to the single shared chat room and public speech journal.
 *
 * Supply authenticated identities, current settings and privileges. Connection numbers
 * can be reused. Capture a destination generation before deferring message input.
 * Strings are borrowed for the call. Notifications run synchronously. Never reenter
 * the room or retain event pointers. Copy a notification before queuing it.
 */
#include <stdint.h>
#include "chat_preferences.h"
#include "chat_types.h"

/** @brief Open the public journal once at startup, before accepting connections.
 * @param[in] path Borrowed local journal path.
 * @return 1 after complete replay, 0 on failure. Stop startup on error. A prefix of
 * history may already have been restored. Close a successful open with chat_log_close().
 */
int chat_log_open(const char *path);

/** @brief Release the journal after service shutdown. Does not unregister peers. */
void chat_log_close(void);

/**
 * @brief Validate a nonempty UTF-8 string within CHAT_TEXT bytes.
 * @param[in] s Borrowed NUL-terminated string.
 * @return 1 for valid text excluding C0, DEL and C1 controls, otherwise 0.
 */
int chat_text_valid(const char *s);

/**
 * @brief Enter with revision-zero defaults. See chat_join_config().
 * @param[in] id Connection number.
 * @param[in] user Authenticated member number.
 * @param[in] login Valid member login, at most 32 bytes.
 * @param[in] name Valid display name, at most 80 bytes.
 * @param[in] notify Synchronous non-NULL callback.
 * @param[in] context Borrowed callback state, valid for the registration lifetime.
 * @return 1 if joined, 0 on rejection or duplicate entry.
 * @note Without prior registration, leaving the room also releases the connection slot.
 */
int chat_join(unsigned long id, uint32_t user, const char *login, const char *name,
              ChatNotify notify, void *context);

/**
 * @brief Enter the room, replay visible history, then announce entry.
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
int chat_join_config(unsigned long id, uint32_t user, const char *login, const char *name,
                     ChatNotify notify, void *context, const ChatPreferences *settings);

/**
 * @brief Copy settings to all registrations of this member at or below the supplied revision.
 * @param[in] user Authenticated member number.
 * @param[in] settings Trusted snapshot, copied during the call.
 */
void chat_apply_preferences(uint32_t user, const ChatPreferences *settings);

/**
 * @brief Register a resident connection or refresh preferences for the same member.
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
int chat_register(unsigned long id, uint32_t user, const char *login, const char *name,
                  ChatNotify notify, void *context, const ChatPreferences *settings);

/**
 * @brief Remove a registration and invalidate its private delivery generation.
 * @param[in] id Connection number. An absent registration has no effect.
 * @note A resident in the room receives its own leave notification before removal.
 * Outside the room only the remaining registrations receive a disconnect event.
 */
void chat_disconnect(unsigned long id);

/**
 * @brief Send all registered identities and a presence terminator to a registered peer.
 * @param[in] id Connection number.
 */
void chat_online(unsigned long id);

/**
 * @brief Copy presence rows for a matching member and connection.
 * @param[in] id Connection number.
 * @param[in] user Authenticated member number.
 * @param[in] room_only Nonzero restricts the requester and rows to the room.
 * @param[out] out Caller storage. Count is zero on rejection.
 * @return 1 on success, 0 on rejection. Only rows below the returned count are valid.
 */
int chat_presence(unsigned long id, uint32_t user, int room_only, ChatPresence *out);

/**
 * @brief Set call eligibility for an existing registration.
 * @param[in] id Connection number.
 * @param[in] enabled Nonzero for an administrator verified by the caller.
 */
void chat_admin(unsigned long id, int enabled);

/**
 * @brief Copy or clear a one-line presence memo.
 * @param[in] id Connection number.
 * @param[in] text Empty to clear, otherwise valid text up to 80 bytes.
 * @return 1 on success, 0 for an absent peer or invalid memo.
 */
int chat_memo(unsigned long id, const char *text);

/**
 * @brief Notify other registered administrators. A valid attempt starts a 30-second interval.
 * @param[in] id Connection number.
 * @param[in] text Borrowed message text.
 * @param[in] now Monotonic timestamp in milliseconds.
 * @return Count of accepting callbacks, -1 if too soon, -2 for absent sender or invalid text.
 */
int chat_call(unsigned long id, const char *text, uint64_t now);

/**
 * @brief Announce departure and trim history after the last participant leaves.
 * @param[in] id Connection number.
 * @note A resident remains registered for private delivery. A room-only slot is released.
 */
void chat_leave(unsigned long id);

/**
 * @brief Save public speech before adding it to history and broadcasting.
 * @param[in] id Connection number.
 * @param[in] text Borrowed message text.
 * @param[in] now Monotonic timestamp in milliseconds.
 * @return 1 broadcast, 0 invalid text or not in room, -1 too soon, -4 save failed.
 * @note A failed save consumes the shared 500 ms interval but produces no history or broadcast.
 */
int chat_say(unsigned long id, const char *text, uint64_t now);

/**
 * @brief Send room identities and a presence terminator to a registered peer.
 * @param[in] id Connection number.
 */
void chat_who(unsigned long id);

/**
 * @brief Bind a deferred private delivery to the current registration.
 * @param[in] from Sending connection.
 * @param[in] to Destination connection.
 * @return Nonzero destination generation for distinct registered peers, otherwise zero. Does not
 * check reception settings. Capture this before input and pass it to chat_private_scoped().
 */
uint64_t chat_target_generation(unsigned long from, unsigned long to);

/**
 * @brief Check for distinct registered endpoints without reserving a destination.
 * @param[in] from Sending connection.
 * @param[in] to Destination connection.
 * @return 1 if both exist and differ, otherwise 0.
 */
int chat_target(unsigned long from, unsigned long to);

/**
 * @brief Change private reception for this registration only.
 * @param[in] id Connection number.
 * @param[in] enabled Nonzero permits reception subject to mutes.
 * @return 1 if registered, 0 if absent.
 */
int chat_receive(unsigned long id, int enabled);

/**
 * @brief Change one local mute slot. Removing an absent mute succeeds.
 * @param[in] id Connection number.
 * @param[in] login Other login, up to 32 bytes.
 * @param[in] enabled Nonzero adds a mute. Zero removes it.
 * @return 1 on success, 0 for invalid input, unknown new target or exhausted slots.
 */
int chat_mute(unsigned long id, const char *login, int enabled);

/**
 * @brief Emit reception mode, mute entries and an end event for a registered peer.
 * @param[in] id Connection number.
 */
void chat_settings(unsigned long id);

/**
 * @brief Send immediately using the current generation. Use chat_private_scoped() for
 * deferred input.
 * @param[in] from Sending connection.
 * @param[in] to Destination connection.
 * @param[in] text Borrowed message text.
 * @param[in] now Monotonic timestamp in milliseconds.
 * @return 1 on accepted delivery, 0 invalid text, -1 too soon, -2 unavailable or rejected
 * delivery, -3 reception disabled or muted.
 */
int chat_private(unsigned long from, unsigned long to, const char *text, uint64_t now);

/**
 * @brief Deliver directly to the selected registration without saving or broadcasting.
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
int chat_private_scoped(unsigned long from, unsigned long to, uint64_t generation, const char *text,
                        uint64_t now);

#endif
