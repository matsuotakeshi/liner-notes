#ifndef SESSION_H
#define SESSION_H
#include "app_limits.h"
#include "connector_core.h"
#include "display_resources.h"
#include <stddef.h>
#include <stdint.h>
#include "operation.h"
#include "session_core.h"
#include "session_ui.h"
#include "traversal_core.h"

/**
 * @file
 * @brief Per-connection session lifecycle, input and worker result delivery.
 *
 * The event loop owns the session. Callbacks run synchronously. They may
 * close the session, so check liveness before continuing with the same slot.
 * Never copy an initialized session or keep view pointers across dispatch.
 */

/** Transport callbacks. The transport owns queuing and backpressure. */
typedef struct {
    void *context; /**< Borrowed until disposal. */
    /** Copy all bytes synchronously. Zero signals failure, possibly after partial output. */
    int (*write)(void *context, const char *text, size_t size);
    unsigned (*online)(void *context); /**< Optional count of occupied slots. */
    int (*drained)(void *context);     /**< Optional empty-queue check. NULL means synchronous. */
} SessionIO;

/** Connection-wide presentation and framing state, shared across UI switches. */
typedef struct {
    SessionIO io;                                 /**< Copied callbacks and borrowed context. */
    unsigned columns;                             /**< Normalized terminal width in cells. */
    unsigned rows;                                /**< Normalized terminal height in rows. */
    char display_language[DISPLAY_LANGUAGE_SIZE]; /**< Effective resource language tag. */
    DisplayTheme display_theme;                   /**< Effective display theme. */
    int suppress_ansi;                            /**< Suppress terminal escape sequences. */
    /** Optional transport callback. Restoring a member encoding may abort the session. */
    void (*restore_charset)(void *context, TerminalEncoding saved);
    uint64_t session_limit_at; /**< Monotonic milliseconds, zero for no limit. */
    int door;                  /**< Door owns terminal input and output. */
    char upload_description[VAULT_DESCRIPTION_BYTES + 1]; /**< Pending upload description. */
    char upload_filename[VAULT_NAME_BYTES + 1];           /**< Pending upload name. */
    int upload_batch;                                     /**< Multi-file upload selection. */
    unsigned transfer_protocol;    /**< User's transfer protocol preference. */
    unsigned zmodem_protocol;      /**< Protocol for the current helper request. */
    int zmodem_available;          /**< Station supplied a helper. */
    int zmodem;                    /**< Active helper transfer, including terminal drain. */
    int zmodem_start;              /**< Waiting for start approval, not yet a binary stream. */
    int zmodem_receive;            /**< Operation mode including send and receive directions. */
    uint32_t zmodem_id;            /**< Operation-specific identifier. */
    char zmodem_text[513];         /**< Copied helper argument. */
    int binary;                    /**< Connector binary framing is active. */
    int binary_allowed;            /**< The transport permits a binary transition. */
    int binary_menu;               /**< Menu state saved before binary framing. */
    ConnectorReader binary_reader; /**< Partial frame and deadlines. */
    RegistrationReceipt connector_registration; /**< Registration outcome from the worker. */
    char connector_token[65];                   /**< Configured connector token. */
    char connector_view_nonce[33];              /**< Pending view binding. */
    char connector_update_nonce[33];            /**< Pending update binding. */
    CheckTraversal connector_check;             /**< Multi-request unread traversal. */
    int connector_check_request;                /**< Awaiting a traversal reply. */
    int connector_chat_view;                    /**< Pending chat view selector. */
    int connector_batch_update;                 /**< Pending batch update mode. */
    int connector_menu_mode;                    /**< Pending menu setting. */
    uint32_t connector_check_user;              /**< Traversal owner. */
    uint32_t connector_check_epoch; /**< Authentication generation of the traversal owner. */
    int connector_finish_editor;    /**< Resolve editor state on update completion. */
    int legacy_connector;           /**< Legacy wire mode. */
    int connector_literal;          /**< Interpret the next line as literal input. */
    ConnectorBlock connector_block; /**< Owned block until detachment, expiry or disposal. */
} SessionConnection;

/** One event-loop slot. Transport handles stay with the caller. */
struct Session {
    SessionUiBinding ui_binding;  /**< Owned adapter states and borrowed descriptors. */
    SessionCore core;             /**< Authentication and worker state. */
    SessionConnection connection; /**< Terminal and connector state. */
};

/**
 * @brief Select the transfer shutdown path.
 * @param[in] s Session borrowed for this call.
 * @return Nonzero for connector frames or an active helper. A pending start and a Door alone
 *     do not count.
 */
static inline int session_transfer_active(const Session *s) {
    return s->connection.binary || s->connection.zmodem;
}

/**
 * @brief Check whether the terminal must preserve output bytes.
 * @param[in] s Session borrowed for this call.
 * @return Nonzero for an active transfer or a Door.
 */
static inline int session_binary_output(const Session *s) {
    return session_transfer_active(s) || s->connection.door;
}

/**
 * @brief Check the connector binding for shared wire responses.
 * @param[in] s Session borrowed for this call.
 * @return Nonzero in legacy mode or with a connector token. A token alone does not switch the
 *     UI.
 */
static inline int session_uses_connector(const Session *s) {
    return s->connection.legacy_connector || *s->connection.connector_token;
}

/**
 * @brief Check whether to use interactive menu output.
 * @param[in] s Session borrowed for this call.
 * @return Nonzero for a menu-enabled view without either connector binding.
 */
static inline int session_ui_terminal_menu(const Session *s) {
    return session_ui_snapshot(s).menu && !session_uses_connector(s);
}

/**
 * @brief Initialize a session and enter the selected adapter.
 * @param[out] s Fresh or disposed storage. Dispose after every attempt.
 * @param[in] io Copied callbacks. A synchronous writer is required.
 * @param[in] id Session generation assigned by the caller.
 * @param[in] slot Runtime connection slot.
 * @param[in] boards Station board availability.
 * @param[in] members Station member mode.
 * @param[in] menu Initial menu setting.
 * @param[in] language Initial UI language.
 * @param[in] config Registry copied by value, or NULL for defaults. Referenced descriptors
 *     and resources must outlive the session.
 * @return Nonzero if active after entry. On failure no input may be dispatched.
 */
int session_init_ui(Session *s, SessionIO io, unsigned long id, int slot, int boards, int members,
                    int menu, Language language, const SessionUiConfig *config);

/**
 * @brief Initialize with the default registry.
 * @param[out] s Fresh or disposed storage. Dispose after every attempt.
 * @param[in] io Copied callbacks. A synchronous writer is required.
 * @param[in] id Session generation assigned by the caller.
 * @param[in] slot Runtime connection slot.
 * @param[in] boards Station board availability.
 * @param[in] members Station member mode.
 * @param[in] menu Initial menu setting.
 * @param[in] language Initial UI language.
 * @note Check core.active before dispatching input.
 */
void session_init(Session *s, SessionIO io, unsigned long id, int slot, int boards, int members,
                  int menu, Language language);

/**
 * @brief Normalize the reported terminal size.
 * @param[in,out] s Session with an initialized adapter.
 * @param[in] columns Reported width.
 * @param[in] rows Reported height.
 */
void session_dimensions(Session *s, unsigned columns, unsigned rows);

/**
 * @brief Stop processing without releasing the slot.
 * @param[in,out] s Session retaining its identity for disconnect bookkeeping.
 * @note The owner still calls session_dispose after final bookkeeping.
 */
void session_abort(Session *s);

/**
 * @brief Clear identity and reset member UI state.
 * @param[in,out] s Session with an initialized adapter.
 * @return Zero if a request is pending, leaving the identity intact. Nonzero means logout
 *     ran, even if restoring the terminal encoding closed the connection.
 */
int session_logout(Session *s);

/**
 * @brief Submit one operation using the session identity.
 * @param[in,out] s Session with an initialized adapter.
 * @param[in,out] q Caller-owned request. Binding may modify it even if queuing fails.
 * @return Submission status. Acceptance copies the request and marks the session pending.
 */
SessionOperationStatus session_submit(Session *s, OperationRequest *q);

/**
 * @brief Submit then wipe and free the request on every outcome.
 * @param[in,out] s Session with an initialized adapter.
 * @param[in,out] q Non-null heap request transferred to this call. Do not reuse it.
 * @return Submission status, not the worker outcome.
 */
SessionOperationStatus session_submit_owned(Session *s, OperationRequest *q);

/**
 * @brief Deliver an advisory message to the current adapter.
 * @param[in,out] s Session with an initialized adapter.
 * @param[in] id Message selector.
 * @param[in] number Message-specific number.
 * @param[in] body Message-specific text borrowed during dispatch.
 */
void session_notify(Session *s, MessageId id, uint32_t number, const char *body);

/**
 * @brief Route a TOPIC command.
 * @param[in,out] s Session with an initialized adapter.
 * @param[in] line NUL-terminated command borrowed for this call.
 * @return Nonzero if consumed, including invalid TOPIC arguments.
 */
int session_topic_command(Session *s, char *line);

/**
 * @brief Present a TOPIC conference response.
 * @param[in,out] s Session with an initialized adapter.
 * @param[in] r Worker result borrowed while rendering.
 * @return Zero for another operation, nonzero if handled.
 */
int session_topic_result(Session *s, const OperationResult *r);

/**
 * @brief Check eligibility before requesting TOPIC_SEEN.
 * @param[in] s Session borrowed for this call.
 * @param[in] page Unread listing after row and continuation processing.
 * @return Nonzero for a live session and a nonempty unread page.
 * @note Profiles with a separate latest-entry marker use their own position rule.
 */
int session_topic_can_mark(const Session *s, const ConferenceReply *page);

/**
 * @brief Render a transport notice without queuing it.
 * @param[in] s Session borrowed for this call.
 * @param[in] kind Notice selector.
 * @param[in] number Notice-specific value, such as percent complete.
 * @param[in] bytes Transferred byte count.
 * @param[in] total Expected byte count.
 * @param[out] out Caller buffer, usable only on success.
 * @param[in] size Capacity including the terminator.
 * @return Nonzero if the adapter supplied the notice.
 */
int session_notice(const Session *s, SessionNotice kind, unsigned number, uint64_t bytes,
                   uint64_t total, char *out, size_t size);

/**
 * @brief Release terminal ownership and resume the adapter only if live.
 * @param[in,out] s Session with an initialized adapter.
 */
void session_door_finish(Session *s);

/**
 * @brief Request an end to automatic reading in the active view.
 * @param[in,out] s Session with an initialized adapter.
 */
void session_scan_stop(Session *s);

/**
 * @brief Suspend automatic reading for the current interaction.
 * @param[in,out] s Session with an initialized adapter.
 */
void session_scan_pause(Session *s);

/**
 * @brief Invalidate board listings without changing pending reader state.
 * @param[in,out] s Session with an initialized adapter.
 */
void session_board_refresh(Session *s);

/**
 * @brief Invalidate access-log paging without cancelling worker requests.
 * @param[in,out] s Session with an initialized adapter.
 */
void session_access_refresh(Session *s);

/**
 * @brief Inspect the current reader.
 * @param[in] s Session borrowed for this call.
 * @return Nonzero if the adapter reports automatic reading.
 */
int session_auto_read(const Session *s);

/**
 * @brief Match a committed chat removal before discarding transport buffers.
 * @param[in] s Session borrowed for this call.
 * @param[in] user Member number.
 * @return Nonzero for the same live member with an active or pending chat.
 */
int session_chat_kick_target(const Session *s, uint32_t user);

/**
 * @brief Disconnect a matched chat participant and begin closing.
 * @param[in,out] s Matched session after the caller has discarded transport buffers.
 */
void session_chat_kick(Session *s);

/**
 * @brief Route a chat event under the current transport policy.
 * @param[in,out] context Session borrowed by the chat service.
 * @param[in] event Event borrowed for this call.
 * @return Zero if suppressed or rejected. Otherwise the adapter delivery result.
 */
int session_chat_event(void *context, const ChatEvent *event);

/**
 * @brief Revoke the login and pending work, then begin closing.
 * @param[in,out] s Session with an initialized adapter.
 * @note Binary streams and Doors abort without an interactive notice. The owner must still
 *     dispose the session.
 */
void session_revoke(Session *s);

/**
 * @brief Query the adapter signature for the current view.
 * @param[in] s Session borrowed for this call.
 * @return Adapter signature, or zero without state or when unused.
 */
uint64_t session_ui_signature(const Session *s);

/**
 * @brief Check or prepare a final preference save.
 * @param[in] s Session borrowed for this call.
 * @param[out] q Caller-owned request to fill, or NULL to query eligibility only.
 * @return Nonzero if eligible. Only use the request on success.
 * @note The runtime enqueues the request. Member Core still verifies the saved epoch.
 */
int session_disconnect_preferences(const Session *s, BoardRequest *q);

/**
 * @brief Release partial connector input and adapter states, then wipe the session.
 * @param[in,out] s Initialized, partially initialized or already disposed session.
 * @note Stop dispatch first. Borrowed view pointers become invalid. Transport handles remain
 *     caller-owned.
 */
void session_dispose(Session *s);

/**
 * @brief Check whether another input event can be accepted.
 * @param[in] s Session borrowed for this call.
 * @return Nonzero when live without a wake timer, pending operation, helper transfer or
 *     adapter input hold.
 */
int session_ready(const Session *s);

/**
 * @brief Check input echo policy.
 * @param[in] s Session borrowed for this call.
 * @return Nonzero for secret input, which the caller must not echo.
 */
int session_secret(const Session *s);

/** Policy for one byte. Recheck after dispatch even within a single read. */
typedef struct {
    int secret;    /**< Suppress echo and disable case conversion and key mode. */
    int uppercase; /**< Apply the current command case policy. */
    int keys;      /**< Deliver single keys rather than waiting for a line. */
} SessionTextInput;

/**
 * @brief Read one consistent set of terminal input flags.
 * @param[in] s Session borrowed for this call.
 * @param[in] line Borrowed partial input.
 * @param[in] size Byte length of the partial input.
 * @return Policy by value for the next byte.
 */
SessionTextInput session_text_input(const Session *s, const char *line, size_t size);

/**
 * @brief Query command case conversion for this prefix.
 * @param[in] s Session borrowed for this call.
 * @param[in] line Borrowed partial input.
 * @param[in] size Byte length of the partial input.
 * @return Nonzero when requested by the adapter outside secret input.
 */
int session_uppercase(const Session *s, const char *line, size_t size);

/**
 * @brief Dispatch one line without CR or LF.
 * @param[in,out] s Session with an initialized adapter.
 * @param[in] text Borrowed line copied to a temporary writable buffer.
 * @param[in] size Line length in bytes.
 * @param[in] now Monotonic time in milliseconds.
 * @return One if dispatched. Zero when not ready or after aborting for excessive length or
 *     embedded NUL.
 * @note Retain input only while waiting for readiness. A consumed command may close the
 *     session.
 */
int session_line(Session *s, const char *text, size_t size, uint64_t now);

/**
 * @brief Query single-key input mode.
 * @param[in] s Session borrowed for this call.
 * @return Nonzero when key input is enabled outside secret prompts.
 */
int session_keys(const Session *s);

/**
 * @brief Deliver a key only if ready and still in key mode.
 * @param[in,out] s Session with an initialized adapter.
 * @param[in] key Decoded key byte.
 * @param[in] now Monotonic time in milliseconds.
 */
void session_key(Session *s, unsigned char key, uint64_t now);

/**
 * @brief Offer an announcement to the active adapter.
 * @param[in,out] s Session with an initialized adapter.
 * @param[in] text NUL-terminated text borrowed for this call.
 */
void session_announce(Session *s, const char *text);

/**
 * @brief Advance framing deadlines without advancing the reader.
 * @param[in,out] s Session with an initialized adapter.
 * @param[in] now Monotonic time in milliseconds.
 * @note An expired block or frame aborts the session.
 */
void session_tick_deadlines(Session *s, uint64_t now);

/**
 * @brief Check deadlines before restoring the UI and ticking a live adapter.
 * @param[in,out] s Session with an initialized adapter.
 * @param[in] now Monotonic time in milliseconds.
 */
void session_tick(Session *s, uint64_t now);

/**
 * @brief Offer a downloaded vault batch item to the active adapter.
 * @param[in,out] s Session with an initialized adapter.
 * @param[in] file Confirmed file ID. Zero is ignored.
 * @note The runtime validates session, slot and transfer generation before dispatch.
 */
void session_transfer_receipt(Session *s, uint32_t file);

/** Identity captured by value at helper start. This is not an authorization. */
typedef struct {
    unsigned long session; /**< Connection generation. */
    uint32_t user;         /**< Member number. */
    uint32_t epoch;        /**< Member authentication generation. */
} SessionTransferOwner;

/**
 * @brief Capture the transfer identity before launching a helper.
 * @param[in] s Session borrowed for this call.
 * @return A snapshot by value to recheck before personal file access.
 */
SessionTransferOwner session_transfer_owner(const Session *s);

/**
 * @brief Check the owner and direction before borrowing a binary source.
 * @param[in] s Session borrowed for this call.
 * @param[in] owner Snapshot captured for this transfer.
 * @param[out] size Source length in bytes, zero on rejection.
 * @return Adapter storage for immediate copying, or NULL when unavailable. Do not retain or
 *     free the pointer.
 */
const char *session_personal_source(const Session *s, SessionTransferOwner owner, size_t *size);

/**
 * @brief Offer a completed personal file after draining the terminal.
 * @param[in,out] s Session with an initialized adapter.
 * @param[in] owner Snapshot captured for this transfer.
 * @param[in] text Payload borrowed until the callback returns.
 * @param[in] size Payload length in bytes.
 * @return Zero on an owner or direction mismatch or adapter rejection. Nonzero on acceptance.
 */
int session_personal_received(Session *s, SessionTransferOwner owner, const char *text,
                              size_t size);

/**
 * @brief Clear transfer flags and deliver the receipt to the active adapter.
 * @param[in,out] s Session with an initialized adapter.
 * @param[in] success Final status after any personal file delivery.
 * @param[in] id Receipt identifier or count for this operation.
 * @param[in] size Transferred byte count.
 * @param[in] recovery Transfer recovery reason.
 */
void session_zmodem_finish(Session *s, int success, unsigned id, uint64_t size, int recovery);

/**
 * @brief Offer a delivery event to the active view.
 * @param[in,out] s Session with an initialized adapter.
 * @param[in] recipient Member number of the recipient.
 */
void session_mail_arrived(Session *s, uint32_t recipient);

/**
 * @brief Apply a notification preference only if Session Core accepts it.
 * @param[in,out] s Session with an initialized adapter.
 * @param[in] user Member number.
 * @param[in] deny Nonzero to suppress new mail notices.
 * @param[in] revision Committed revision for this member.
 */
void session_mail_notify(Session *s, uint32_t user, int deny, uint32_t revision);

/**
 * @brief Apply the committed notification preference from a worker reply.
 * @param[in,out] s Session with an initialized adapter.
 * @param[in] result Borrowed reply. The requester need not own the preference.
 */
void session_mail_notify_result(Session *s, const OperationResult *result);

/**
 * @brief Feed one decoded byte to the active connector reader.
 * @param[in,out] s Session with an initialized adapter.
 * @param[in] byte Frame byte after transport decoding.
 * @param[in] now Monotonic time in milliseconds.
 * @return Negative to disconnect, zero to continue or positive to finish the input turn.
 */
int session_binary_byte(Session *s, unsigned char byte, uint64_t now);

/**
 * @brief Match a borrowed worker result before applying session and view effects.
 * @param[in,out] s Session with an initialized adapter.
 * @param[in] completion Worker-owned result valid through synchronous dispatch.
 * @param[in] now Monotonic time in milliseconds.
 * @note Stale replies are ignored. Revocation begins closing. Dispatch can change the active
 *     adapter.
 */
void session_result(Session *s, const BoardResult *completion, uint64_t now);

#endif
