#ifndef LINER_CONFERENCE_CORE_H
#define LINER_CONFERENCE_CORE_H
#include <stdint.h>

/**
 * @file
 * @brief Worker-owned SQLite operations for line conferences and TOPIC.
 * The two streams have independent markers. Each request resolves the
 * current session identity before accessing the database.
 */

/** @brief Opaque SQLite handle borrowed from the worker. */
typedef struct sqlite3 sqlite3;

/** @brief Persistent room range and fixed capacities of a reply and a UTF-8 message. */
enum {
    CONFERENCE_ROOMS = 1500, /**< Highest valid room number. */
    CONFERENCE_PAGE = 8,     /**< Maximum number of rows returned per call. */
    CONFERENCE_TEXT = 512    /**< Message bytes excluding the NUL terminator. */
};
/** @brief Largest stored line ID and accepted cursor, inclusive. */
#define CONFERENCE_LAST_ID 2147483646u

/** @brief Keep room and TOPIC action ranges contiguous for dispatch. */
typedef enum {
    CONFERENCE_LIST,     /**< Page through rooms by ascending ID. */
    CONFERENCE_HISTORY,  /**< Page through one room without advancing its marker. */
    CONFERENCE_UNREAD,   /**< List unread lines in one room or across rooms. */
    CONFERENCE_POST,     /**< Post one line to an existing room. */
    CONFERENCE_POSITION, /**< Fetch one room's saved read marker. */
    CONFERENCE_SEEN,     /**< Advance markers through the given line, never backwards. */
    CONFERENCE_CREATE,   /**< Create a numbered room as an administrator. */
    TOPIC_HISTORY,       /**< List visible TOPIC entries in ascending order. */
    TOPIC_UNREAD,        /**< List visible entries after the member's TOPIC marker. */
    TOPIC_REVERSE,       /**< Page from newer entries to older ones. */
    TOPIC_POST,          /**< Post a TOPIC entry. */
    TOPIC_DELETE,        /**< Clear content as author or administrator, retaining the ID. */
    TOPIC_SEEN           /**< Advance the independent TOPIC marker. */
} ConferenceAction;

/** @brief Result shared by identity resolution and the requested operation. */
typedef enum {
    CONFERENCE_OK,      /**< Operation succeeded, possibly with no rows. */
    CONFERENCE_LOGIN,   /**< No authenticated member. */
    CONFERENCE_EXPIRED, /**< Invalid session or stale identity. */
    CONFERENCE_DENIED,  /**< Guest or insufficient authority. */
    CONFERENCE_INVALID, /**< Invalid action, parameters or message. */
    CONFERENCE_MISSING, /**< No matching target, including an unauthorized deletion. */
    CONFERENCE_EXISTS,  /**< The requested room number is taken. */
    CONFERENCE_STORAGE  /**< Unavailable database, invalid stored data or write failure. */
} ConferenceStatus;

/** @brief Identity claims to be rechecked by the session owner on every call. */
typedef struct {
    unsigned long session; /**< Nonzero connection identifier. */
    int slot;              /**< Nonnegative session slot. */
    uint32_t user;         /**< Nonzero member number. */
    uint32_t epoch;        /**< Authentication generation supplied by the session. */
} ConferenceActor;

/** @brief Trusted snapshot, copied for this request only. */
typedef struct {
    char name[81];     /**< Display name, up to 80 UTF-8 bytes plus NUL. */
    int administrator; /**< One for an administrator, zero otherwise. */
    int guest;         /**< Nonzero blocks both room and TOPIC operations. */
} ConferenceIdentity;

/**
 * @brief Revalidate the member and session before accessing stored data.
 * @param[in] context Borrowed resolver state, possibly NULL.
 * @param[in] actor Borrowed claims to verify.
 * @param[out] identity Zero-initialized destination for the current identity.
 * @return CONFERENCE_OK on success or the status to propagate without executing the request.
 */
typedef ConferenceStatus (*ConferenceResolve)(void *context, const ConferenceActor *actor,
                                              ConferenceIdentity *identity);

/** @brief Caller-owned operation, with no borrowed strings. */
typedef struct {
    ConferenceAction action; /**< Determines which fields are used. */
    uint32_t room;   /**< Zero for TOPIC, optional for room listing, all rooms for unread/seen. */
    uint32_t cursor; /**< Exclusive page boundary (zero starts), or exact ID for seen/delete. */
    char text[CONFERENCE_TEXT + 1]; /**< NUL-terminated body or room title (up to 80 bytes). */
} ConferenceRequest;

/** @brief One copied line in a room or on TOPIC. */
typedef struct {
    uint32_t id;                    /**< Persistent ID in this stream. */
    uint32_t room;                  /**< Room number, zero for TOPIC. */
    uint32_t user;                  /**< Posting member. */
    uint64_t time;                  /**< Posting timestamp in seconds since the Unix epoch. */
    char name[81];                  /**< Display name at posting. */
    char text[CONFERENCE_TEXT + 1]; /**< UTF-8 text including a trailing NUL. */
} ConferenceLine;

/** @brief Copied room directory entry. */
typedef struct {
    uint32_t id;    /**< Room number starting at one. */
    char title[81]; /**< NUL-terminated UTF-8 title. */
} ConferenceRoom;

/** @brief Fully owned result. No field refers to SQLite-owned memory. */
typedef struct {
    ConferenceStatus status; /**< Same as the return value. */
    ConferenceAction action; /**< Requested operation, zero if no request was supplied. */
    uint32_t room;           /**< Requested room on success, zero for TOPIC. */
    uint32_t position;       /**< Last returned line, post ID, marker or affected ID by action. */
    uint32_t next;           /**< Exclusive continuation cursor, zero if no more rows. */
    unsigned count;          /**< Valid entries in rows, at most CONFERENCE_PAGE. */
    union {
        ConferenceRoom rooms[CONFERENCE_PAGE]; /**< Room directory only. */
        ConferenceLine lines[CONFERENCE_PAGE]; /**< Room and TOPIC messages. */
    } rows;                                    /**< Select the array according to action. */
} ConferenceReply;

/**
 * @brief Create missing conference and TOPIC tables and seed the default room.
 * @param[in,out] db Open SQLite handle, retained by the caller on the owner thread.
 * @retval 1 All statements completed.
 * @retval 0 SQLite failed. Earlier statements may already have taken effect.
 */
int conference_schema(sqlite3 *db);

/**
 * @brief Execute one operation synchronously on the owner thread.
 * @param[in,out] db Borrowed SQLite handle or NULL for unavailable storage.
 * @param[in] resolve Session resolver. A missing resolver rejects the operation.
 * @param[in] context Borrowed resolver state, possibly NULL.
 * @param[in] actor Borrowed session claims, NULL when not logged in.
 * @param[in] request Borrowed operation, NULL is invalid.
 * @param[out] reply Required independent storage. On error only action and status survive.
 * @return The resolved ConferenceStatus. Only CONFERENCE_OK supplies usable result data.
 * @note The caller owns any enclosing transaction. An error does not imply rollback.
 * @callgraph
 */
ConferenceStatus conference_run(sqlite3 *db, ConferenceResolve resolve, void *context,
                                const ConferenceActor *actor, const ConferenceRequest *request,
                                ConferenceReply *reply);
#endif
