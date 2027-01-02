#ifndef SESSION_IO_H
#define SESSION_IO_H
/** Version label shared by session presentations. */
#define LINER_VERSION_TEXT "Liner notes 0.78"
#include "session.h"
#include "board_features.h"
#include "notification_core.h"
#include "transfer_mode.h"

/** @file
 * @brief Session-side transfer routing, authorized output and interactive menus.
 * Recognition selects a worker route and never grants access to data.
 */

/** Worker route and borrowed text for a line-mode transfer. */
typedef struct {
    char op;          /**< Worker operation or zero when unhandled. */
    const char *body; /**< View into the input line, NULL for an unhandled line. */
} SessionTransferLine;

/** @brief Recognize a vault verb or the legacy MFILE prefix.
 * @param line Borrowed NUL-terminated command.
 * @return A view into line or an empty route. Mail verbs require further validation.
 */
SessionTransferLine session_transfer_line(const char *line);

/** @brief Select a mail-prefixed transfer verb for CONNECTOR TRANSFER.
 * @param line Borrowed NUL-terminated command.
 * @return A view starting after the mail prefix, or an empty route.
 */
SessionTransferLine session_transfer_mail_line(const char *line);

/** @brief Recognize a completed PUTBLOCK line with its separator.
 * @param line Borrowed NUL-terminated command.
 * @param mail_only Nonzero to exclude vault blocks while editing.
 * @return A view into line or an empty route. The worker checks the arguments.
 */
SessionTransferLine session_transfer_block_line(const char *line, int mail_only);

/** @brief Set just the operation and body of a worker request.
 * @param request Caller-owned destination with session and transport fields preserved.
 * @param line Recognized route. Supply a body that fits including the terminator.
 */
void session_transfer_assign(BoardRequest *request, SessionTransferLine line);

/** @brief Copy a decoded L/R/W frame before the reader invalidates its payload.
 * @param frame Borrowed frame from the connector reader.
 * @param request Caller-owned zeroed destination. Discard partial output on failure.
 * @return Nonzero for a prepared transfer, zero for unsupported or invalid input.
 */
int session_transfer_frame_request(const ConnectorFrame *frame, BoardRequest *request);

/** @brief Prepare a worker request with the current identity and transfer scope.
 * @param s Borrowed session that owns the helper.
 * @param generation Current transfer generation for matching the eventual reply.
 * @param line Borrowed helper command. Never pass connector input here because
 * the helper also accepts ADMIN and FILE queries.
 * @param request Caller-owned destination. Discard partial output on failure.
 * @return Nonzero for a prepared request, zero for a rejected command.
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

/** @brief Apply an authorized chat join and register the session as callback context.
 * @param s Live session kept valid through chat disconnect.
 * @param result Authorized identity and preferences borrowed for this call.
 * @return One on joining the room, zero if registration failed.
 */
int session_chat_join_room(Session *s, const OperationResult *result);

/** @brief Send an authorized private or public message without changing its audience.
 * @param s Borrowed sending session.
 * @param result Borrowed action, text and any private recipient identity and generation.
 * @param now Current time in milliseconds.
 * @return Chat Core status unchanged, or zero for an unrecognized action.
 */
int session_chat_send(const Session *s, const OperationResult *result, uint64_t now);

/** @brief Write a binary connector frame without interpreting the payload.
 * @param s Live session. Encoding or write failure aborts it.
 * @param kind Frame tag, or zero to omit the tag.
 * @param data Borrowed bytes, required if size is nonzero.
 * @param size Number of payload bytes excluding the tag.
 */
void session_impl_binary_frame(Session *s, unsigned char kind, const void *data, size_t size);

/** @brief Write authorized text if the session is active.
 * @param s Live session. Write failure aborts it.
 * @param text NUL-terminated text borrowed for this call.
 */
void session_impl_queue_text(Session *s, const char *text);

/** @brief Emit the connection ID line, independent of terminal menus.
 * @param s Session whose adapter requests the initial probe.
 */
void session_send_probe(Session *s);

/** @brief Forward text to the session writer synchronously.
 * @param context Borrowed Session pointer.
 * @param text Borrowed NUL-terminated text.
 * @return Nonzero if the session remains active after the call.
 */
int session_queue_text_callback(void *context, const char *text);

/** @brief Delegate prompting to the active UI.
 * @param s Live session with an attached adapter.
 */
void session_impl_prompt(Session *s);

/** @brief Borrowed display strings. The adapter owns the meaning of each key. */
typedef struct {
    const char *key; /**< Command label. */
    const char *en;  /**< English description. */
    const char *ja;  /**< Japanese description. */
} SessionMenuItem;

/** Two cells from a panel, with zeroed entries for unused cells. */
typedef struct {
    SessionMenuItem items[2]; /**< Left and right entries in display order. */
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

/** One localized group of authorized menu items. */
typedef struct {
    const char *en;               /**< English group heading. */
    const char *ja;               /**< Japanese group heading. */
    const SessionMenuItem *items; /**< Borrowed display entries. */
    size_t count;                 /**< Number of entries in items. */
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

/** @brief Render the interactive header and currently selectable UI choices.
 * @param s Live session providing the current adapter and selection policy.
 * @param display Optional synchronous renderer called only for a nonempty list.
 * The names array is borrowed for the call. NULL selects standard rows and guide.
 */
void session_ui_list_choices_with(Session *s,
                                  void (*display)(Session *, const char *const *, unsigned));

/** @brief Check whether a switch hint is useful at this point in the session.
 * @param s Borrowed session. Selection must recheck the policy and readiness.
 * @return Nonzero when at least one other adapter is currently selectable.
 */
int session_ui_menu_choice_available(const Session *s);
/** Render a temporary array of menu items synchronously. */
#define SESSION_MENU_ITEMS(s, columns, ...)                                                        \
    do {                                                                                           \
        const SessionMenuItem items[] = {__VA_ARGS__};                                             \
        session_menu_items((s), (columns), items, sizeof(items) / sizeof(items[0]));               \
    } while (0)
#endif
