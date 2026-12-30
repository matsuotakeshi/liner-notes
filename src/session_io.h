#ifndef SESSION_IO_H
#define SESSION_IO_H
#define LINER_VERSION_TEXT "Liner notes 0.78"
#include "session.h"
#include "board_features.h"
#include "notification_core.h"
#include "transfer_mode.h"

/** Worker route and borrowed text for a line-mode transfer. */
typedef struct {
    char op;
    const char *body;
} SessionTransferLine;

/** Recognize a vault verb or the legacy MFILE prefix. A zero op is unhandled.
 * The connector must still validate the mail verb. No authorization is implied.
 */
SessionTransferLine session_transfer_line(const char *line);
/** CONNECTOR TRANSFER accepts only mail-prefixed transfer verbs. */
SessionTransferLine session_transfer_mail_line(const char *line);
/** A completed file block needs a PUTBLOCK verb and its separator.
 * Set mail_only while editing. Both recognizers borrow the original line. */
SessionTransferLine session_transfer_block_line(const char *line, int mail_only);
/** Copy a recognized line into a fresh request, preserving session and transport fields. */
void session_transfer_assign(BoardRequest *request, SessionTransferLine line);

/** Copy one decoded L/R/W frame into a zeroed worker request.
 * The reader owns the payload. Discard the request on failure.
 * Session control frames and helper-only commands are not transfers.
 */
int session_transfer_frame_request(const ConnectorFrame *frame, BoardRequest *request);

/** Prepare a worker request from a borrowed transfer helper line.
 * Only the helper accepts ADMIN and FILE here. Never use this for connector input.
 * On success the caller owns the complete request. On failure discard it.
 */
int session_transfer_helper_request(const Session *s, int generation, const char *line,
                                    BoardRequest *request);

/**
 * @brief Select the worker request for an already parsed helper operation.
 * @param mode Transfer mode selected by the adapter.
 * @return The request category. Authorization remains with the worker.
 */
static inline int session_transfer_action(TransferMode mode) {
    if (zhost_personal_transfer(mode)) {
        return BOARD_BINARY_PERSONAL;
    }
    switch (mode) {
    case MAIL_UPLOAD:
    case MAIL_DOWNLOAD:
    case MAIL_RESUME:
    case MAIL_SEND_BATCH:
    case MAIL_UPLOAD_BATCH:
    case MAIL_RESUME_BATCH:
        return BOARD_BINARY_MAIL;
    default:
        return BOARD_BINARY_VAULT;
    }
}

/**
 * @brief Can this connection use a file transfer helper?
 * @param s Live session with the current transport negotiation.
 * @return Nonzero when both helper support and binary transport are available.
 * @note Does not check permissions or apply to raw frames and Door sessions.
 */
static inline int session_helper_transfer_available(const Session *s) {
    return s->connection.zmodem_available && s->connection.binary_allowed;
}

/**
 * @brief Check the local output queue before advancing an automatic display.
 * @param s Live session. A synchronous writer has no drain callback.
 * @return Nonzero when no bytes are queued. This is not a peer acknowledgement.
 * @note Query at the point of use because a preceding operation may queue output.
 */
static inline int session_output_drained(const Session *s) {
    const SessionIO *io = &s->connection.io;
    return !io->drained || io->drained(io->context);
}

/**
 * @brief Snapshot the session fields shared by mail and announcement delivery.
 * @param s Live session managed by the event loop.
 * @return Session state with both interactive flags clear. The adapter supplies
 *         those flags and any additional reasons to defer display.
 * @note Refresh after writing output because a failed write can close the session.
 */
static inline NotificationAudience session_notification_audience(const Session *s) {
    unsigned blocked =
        (s->connection.door ? NOTICE_DOOR : 0) | (s->connection.binary ? NOTICE_BINARY : 0) |
        (s->connection.zmodem ? NOTICE_TRANSFER : 0) | (s->core.pending ? NOTICE_PENDING : 0);
    return (NotificationAudience){.user = s->core.user,
                                  .blocked = blocked,
                                  .active = s->core.active,
                                  .closing = s->core.closing};
}

/* Apply already authorized chat results. The join registers the Session as
 * callback context until disconnect. Both calls borrow the result only for
 * this call. Sending returns Chat Core's status unchanged (now in ms). */
int session_chat_join_room(Session *s, const OperationResult *result);
int session_chat_send(const Session *s, const OperationResult *result, uint64_t now);

/* Authorized adapter output. Queue/write failure invalidates the Session.
 * No RTBBS state, interpretation of text, or permission grant occurs here. */
void session_impl_binary_frame(Session *, unsigned char, const void *, size_t);
void session_impl_queue_text(Session *, const char *);
/** Send the initial connection ID line once, even when terminal menus are disabled. */
void session_send_probe(Session *s);
/** Synchronous writer for borrowed text. Context is a Session; return 0 on disconnect. */
int session_queue_text_callback(void *context, const char *text);
void session_impl_prompt(Session *);
/** @brief Borrowed display strings. The adapter owns the meaning of each key. */
typedef struct {
    const char *key, *en, *ja;
} SessionMenuItem;

typedef struct {
    SessionMenuItem items[2];
} SessionPanelRow;

/** @brief Split a rendered terminal panel in place without interpreting its commands.
 * @param[in,out] text Writable NUL-terminated panel. Keep it alive while using parsed fields.
 * @param[in,out] rows Caller-owned array with unused rows zeroed for spacers and empty cells.
 * @param[in,out] count Existing row count, at most limit. Includes newly appended rows on success.
 * @param[in] limit Total capacity in rows, including any prefilled choices.
 * @param[in,out] title Pass a pointer to NULL to consume the first line as the title.
 * @retval 1 Title available. Parsed strings borrow storage in text.
 * @retval 0 Invalid panel or too many rows. Discard partial output and re-render before retrying.
 */
int session_menu_panel_rows(char *text, SessionPanelRow *rows, size_t *count, size_t limit,
                            char **title);

typedef struct {
    const char *en, *ja;
    const SessionMenuItem *items;
    size_t count;
} SessionMenuGroup;

/** @brief Wrap authorized text for the terminal, preserving empty lines.
 * @param[in,out] s Session providing terminal dimensions. A failed write aborts the session.
 * @param[in] text Borrowed NUL-terminated text, valid through this call.
 */
void session_menu_wrap(Session *s, const char *text);

/** @brief Render a localized heading followed by a horizontal rule.
 * @param[in,out] s Session providing language and dimensions. A failed write aborts the session.
 * @param[in] en Borrowed English heading.
 * @param[in] ja Borrowed Japanese heading.
 */
void session_menu_heading(Session *s, const char *en, const char *ja);

/** @brief Lay out authorized items in row order using terminal cell widths.
 * @param[in,out] s Session providing language and dimensions. A failed write aborts the session.
 * @param[in] max_columns Upper bound on columns. Zero suppresses all output.
 * @param[in] items Borrowed array of keys and labels, valid through this call.
 * @param[in] count Number of entries. Zero suppresses all output.
 */
void session_menu_items(Session *s, unsigned max_columns, const SessionMenuItem *items,
                        size_t count);

/** @brief Render a title and up to three groups side by side, wrapping on narrow terminals.
 * @param[in,out] s Session providing language and dimensions. A failed write aborts the session.
 * @param[in] en Borrowed English title.
 * @param[in] ja Borrowed Japanese title.
 * @param[in] groups Authorized groups in display order. Borrow all nested strings and arrays.
 * @param[in] count Number of groups. Zero still renders the title.
 */
void session_menu_groups(Session *s, const char *en, const char *ja, const SessionMenuGroup *groups,
                         size_t count);

void session_ui_list_choices_with(Session *,
                                  void (*display)(Session *, const char *const *, unsigned));
int session_ui_menu_choice_available(const Session *);
#define SESSION_MENU_ITEMS(s, columns, ...)                                                        \
    do {                                                                                           \
        const SessionMenuItem items[] = {__VA_ARGS__};                                             \
        session_menu_items((s), (columns), items, sizeof(items) / sizeof(items[0]));               \
    } while (0)
#endif
