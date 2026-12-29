/**
 * @file
 * @brief In-memory events and snapshots shared with authenticated chat adapters.
 */
#ifndef LINER_CHAT_TYPES_H
#define LINER_CHAT_TYPES_H
#include <stdint.h>
#include "app_limits.h"

/** Maximum message bytes, excluding the NUL terminator. */
#define CHAT_TEXT 512
/** Maximum UTF-8 bytes in a connection memo, excluding the terminator. */
enum { CHAT_MEMO_BYTES = 80 };
/** Number of recent room events retained for replay, including joins and leaves. */
#define CHAT_HISTORY 20

/** @brief Synchronous event with inline strings and no owned pointers. */
typedef struct {
    /** J/L join/leave, X disconnect, S public, I/O private, C call, W row, A/M settings, E end. */
    char kind;
    int replay;       /**< Set on history replay and selected list responses. */
    int presence_end; /**< Distinguishes a presence terminator from a settings terminator. */
    uint32_t user;    /**< Member number when the event carries an identity. */
    unsigned long connection; /**< Source or other party. Cleared for restored public speech. */
    char login[33];           /**< Login name, or a muted login for an M event. */
    char name[81];            /**< Display name. */
    char text[CHAT_TEXT + 1]; /**< NUL-terminated message, memo or setting according to kind. */
} ChatEvent;

/** @brief Caller-owned copy of a connection at the time of a presence query. */
typedef struct {
    unsigned long connection; /**< Reusable connection number. */
    uint64_t generation;      /**< Pair with connection for deferred private delivery. */
    int accepts_telegram;     /**< Current receive and mute settings relative to the requester. */
    int in_chat;              /**< Nonzero while in the public room. */
    char login[33];           /**< Member login. */
    char name[81];            /**< Display name. */
    char memo[CHAT_MEMO_BYTES + 1];            /**< One-line memo, possibly empty. */
} ChatPresenceRow;

/** @brief Snapshot in peer slot order. Only rows below count are valid. */
typedef struct {
    unsigned count;                       /**< Number of populated rows, zero on rejection. */
    ChatPresenceRow rows[CONNECTION_MAX]; /**< Independent of subsequent peer changes. */
} ChatPresence;

/**
 * @brief Deliver a borrowed event synchronously without reentering the room.
 * @param[in,out] context Caller-provided callback state, possibly NULL.
 * @param[in] event Valid only during the call. Copy it before queuing.
 * @return Nonzero for acceptance. Only calls and inbound private delivery use this result.
 */
typedef int (*ChatNotify)(void *context, const ChatEvent *event);
#endif
