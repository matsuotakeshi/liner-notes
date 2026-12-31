#ifndef MAIL_NAVIGATION_CORE_H
#define MAIL_NAVIGATION_CORE_H
#include <stdint.h>
#include "mail_query.h"
#include "traversal_core.h"

/** @file
 * @brief Track one session's mailbox view, selection and delete confirmation.
 *
 * The event loop owns this state. Workers must authorize each request.
 * Navigation performs no I/O, editor updates or persistence.
 */

/** A selection can change while a different message awaits confirmation. */
typedef struct {
    uint32_t current;                  /**< Selected message ID. */
    uint32_t cursor;                   /**< Current listing position. */
    uint32_t delete_id;                /**< Message ID awaiting a delete decision. */
    int reading;                       /**< Whether message reading is active. */
    MailListMode filter;               /**< Mailbox view. */
    char query[MAIL_FILTER_BYTES + 1]; /**< Local copy of filter text. */
} MailNavigation;

/** A self-contained listing request with no borrowed pointers. */
typedef struct {
    MailListMode filter;               /**< Mailbox view. */
    uint32_t cursor;                   /**< Page position for this request. */
    char query[MAIL_FILTER_BYTES + 1]; /**< Local copy of filter text. */
} MailListing;

/**
 * @brief Select a view and starting point without changing the current message.
 * @param[in,out] s Session navigation state.
 * @param[in] filter Listing mode. The caller validates NEWS date syntax.
 * @param[in] query Required bounded line for SEARCH or NEWS. It may point into
 *     the current query. Other modes ignore this argument and keep the old text.
 * @param[in] cursor Starting position for this listing.
 * @return One on success, zero for an invalid mode or filter with state unchanged.
 */
int mail_navigation_filter(MailNavigation *s, MailListMode filter, const char *query,
                           uint32_t cursor);

/**
 * @brief Copy the active view for display or submission.
 * @param[in] s Session navigation state.
 * @return Listing by value. Only SEARCH and NEWS include the stored query.
 */
MailListing mail_navigation_listing(const MailNavigation *s);

/**
 * @brief Erase the query and reset just the listing mode and cursor.
 * @param[in,out] s Session state on authentication or logout.
 */
void mail_navigation_clear_filter(MailNavigation *s);

/**
 * @brief Remember the exact message awaiting a delete decision.
 * @param[in,out] s Session navigation state.
 * @param[in] id Target message ID, or zero to clear the target.
 */
void mail_navigation_confirm(MailNavigation *s, uint32_t id);

/**
 * @brief Consume the pending decision even if queueing later fails.
 * @param[in,out] s Session navigation state.
 * @param[in] yes Nonzero for an affirmative answer.
 * @return The remembered target on confirmation, zero on rejection or no target.
 */
uint32_t mail_navigation_confirmed(MailNavigation *s, int yes);

/** Mail operation reported by a checked completion. */
typedef enum {
    MAIL_EVENT_OTHER,
    MAIL_EVENT_LIST,
    MAIL_EVENT_FILES,
    MAIL_EVENT_READ,
    MAIL_EVENT_BEGIN,
    MAIL_EVENT_REPLY,
    MAIL_EVENT_RESUME,
    MAIL_EVENT_SAVE,
    MAIL_EVENT_SEND,
    MAIL_EVENT_ATTACH
} MailSessionEvent;

/**
 * @brief Observe a completion after session, slot and cancellation checks.
 * @param[in,out] s Session state. Cursor and confirmation remain independent.
 * @param[in] event Lists leave reading mode. A successful send also leaves it.
 * @param[in] id Nonzero result ID selects a message. Zero keeps the selection,
 *     including after deletion. No replacement message is chosen here.
 */
void mail_navigation_observe(MailNavigation *s, MailSessionEvent event, uint32_t id);

/**
 * @brief Apply continuation data only for the awaited mail operation.
 * @param[in,out] s Session navigation state.
 * @param[in] event Only LIST and FILES advance or clear the cursor.
 * @param[in] next Next position supplied by the worker, including zero at end.
 */
void mail_navigation_page(MailNavigation *s, MailSessionEvent event, uint32_t next);

/**
 * @brief Choose an initial scan position without consulting storage.
 * @param[in] descending Nonzero scans from newer to older messages.
 * @return The direction with cursor UINT32_MAX if descending, one otherwise.
 */
ReaderPosition mail_navigation_start(int descending);

/**
 * @brief Plan a reader move relative to the selected message.
 * @param[in] s Session providing the current ID.
 * @param[in] move Requested reader operation.
 * @param[in] descending Direction of the current scan.
 * @param[in] distance ID step for forward and backward moves.
 * @return Reader cursor and direction. Position zero signals no target.
 */
ReaderPosition mail_navigation_move(const MailNavigation *s, ReaderMove move, int descending,
                                    uint32_t distance);

/** Editor owns actual text/attachments and secure erasure. This value describes
 * which existing lifecycle transition is warranted by a validated reply. */
typedef enum {
    MAIL_DRAFT_KEEP,
    MAIL_DRAFT_OPEN,
    MAIL_DRAFT_SAVED,
    MAIL_DRAFT_SENT,
    MAIL_DRAFT_RETRY,
    MAIL_DRAFT_ATTACH
} MailDraftEffect;

/**
 * @brief Classify the editor transition for a validated worker reply.
 * @param[in] event Completed operation.
 * @param[in] recipient Nonzero for a resolved draft or attachment recipient.
 * @param[in] id Sent message ID, or zero to keep editing after a failed send.
 * @param[in] revision Saved draft revision, or zero if the save did not complete.
 * @return Editor action, or MAIL_DRAFT_KEEP for an unrelated or incomplete reply.
 */
MailDraftEffect mail_draft_effect(MailSessionEvent event, uint32_t recipient, uint32_t id,
                                  uint32_t revision);
#endif
