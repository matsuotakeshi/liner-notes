#ifndef SESSION_INTERNAL_H
#define SESSION_INTERNAL_H
/* Private adapter collaboration only. Runtime/worker/transport use session.h.
 * All handlers run synchronously on one Session event loop. A handled result
 * stops routing; it is NOT an authorization decision. Worker ACLs remain final.
 * Completion handlers must only be called after session_result validates identity.
 * Borrowed input/result pointers may not be retained. submit copies requests.
 */
#include "session.h"
#include "session_io.h"
#include "session_state.h"
/* Only the selected RTBBS adapter (and focused white-box tests) uses this cast. */
static inline SessionRtbbsState *rtbbs(Session *s) {
    return (SessionRtbbsState *)s->ui_binding.state;
}
static inline const SessionRtbbsState *rtbbs_const(const Session *s) {
    return (const SessionRtbbsState *)s->ui_binding.state;
}
#include "editor_core.h"
#include "chat.h"

/* RTBBS implementation callbacks; shared entry points dispatch through session_ui. */
/**
 * @brief Route one RTBBS result after the shared receiver has applied Core effects.
 * @param s Session owning the live presentation state.
 * @param completion Worker result borrowed for this call.
 * @param view Borrowed view including the receiver's disposition and optional page.
 * @param now Session tick forwarded to the active interaction.
 * @param cancelled Request a scan stop notice for a result still eligible for display.
 */
void session_rtbbs_result(Session *, const OperationResult *, SessionResultView, uint64_t, int);
void session_rtbbs_tick(Session *, uint64_t);
void session_rtbbs_emit(Session *, const char *);
int session_rtbbs_catalog_display(Session *, const OperationPage *);
int session_rtbbs_board_access_display(Session *, const BoardAccessPage *);
int session_rtbbs_board_history_display(Session *, const CatalogHistory *);
int session_rtbbs_download_display(Session *, const OperationPage *);
int session_rtbbs_display_available(const Session *);
void session_rtbbs_count_notice(Session *, MessageId, uint32_t, uint32_t);
void session_rtbbs_mail_prompt(Session *);
int session_rtbbs_member_display(Session *, const OperationResult *, SessionResultView);
void session_rtbbs_file_prompt(Session *, int input);
/**
 * @brief Emit a batch summary or a full status list using the same ID formatting.
 * @param s RTBBS session with the corresponding selection already installed.
 * @param selected Original selection or MATCH receipt, including the reported count.
 * @param detailed Include per-file download and copy receipts when nonzero.
 * @return 0 for an unformattable ID list, 1 after handling the display or unavailable notice.
 */
int session_rtbbs_batch_display(Session *s, const BatchIds *selected, int detailed);
/**
 * @brief Route protocol selection, selected transfers, mail aliases and attachment lists.
 * @param s Session owning the configured protocol and transfer state.
 * @param line Borrowed command. Direct Z starts and mail batch starts are handled later.
 * @return 1 if handled, including a refused transfer, or 0 to continue dispatch.
 */
int session_rtbbs_extended_transfer(Session *s, const char *line);
/** The default preserves the adapter setting. GAME uses its own list selection rule. */
typedef enum { RTBBS_DEFAULT_REPLY, RTBBS_DISPLAY_REPLY, RTBBS_GAME_REPLY } RtbbsReplyMode;
void session_rtbbs_submit_reply(Session *, BoardRequest *, RtbbsReplyMode);
void session_rtbbs_submit_display(Session *, BoardRequest *);
void session_rtbbs_queue_display(Session *, const char *, int paginate);
int session_rtbbs_vault_display(Session *, const OperationPage *);
void session_rtbbs_prompt(Session *);
void session_rtbbs_menu(Session *, int);
void session_rtbbs_help(Session *, const char *);
void session_rtbbs_help_inline(Session *, const char *, int raw_end);
int session_rtbbs_uppercase(const Session *, const char *, size_t);
void session_rtbbs_door_finish(Session *);
void session_rtbbs_chat_kick(Session *s);
int session_rtbbs_binary_byte(Session *s, unsigned char byte, uint64_t now);
void session_rtbbs_scan_pause(Session *s);
void session_rtbbs_scan_stop(Session *s);
void session_rtbbs_board_refresh(Session *s);
void session_rtbbs_access_refresh(Session *s);
void session_rtbbs_announce(Session *s, const char *text);
void session_rtbbs_mail_arrived(Session *s, uint32_t recipient);
void session_rtbbs_mail_notify(Session *s, uint32_t user, int deny, uint32_t revision);
int session_rtbbs_disconnect_preferences(const Session *s, BoardRequest *out);
uint64_t session_rtbbs_ui_signature(const Session *s);
void session_rtbbs_transfer_receipt(Session *s, uint32_t id);
void session_rtbbs_zmodem_finish(Session *s, int success, unsigned id, uint64_t size, int recovery);
void session_rtbbs_cleanup(Session *, int, int);
void session_rtbbs_prepare_request(Session *, OperationRequest *);

enum {
    CI_NONE,
    CI_DATE,
    CI_AUTHOR,
    CI_HANDLE,
    CI_PROFILE,
    CI_PROFILE_SEARCH,
    CI_MEMO,
    CI_WITHDRAW,
    CI_HEADER,
    CI_TITLE,
    CI_OWNER,
    CI_EDITOR,
    CI_MENUMODE,
    CI_ROWS,
    CI_FILEINFO,
    CI_DOWNLOAD,
    CI_UPLOAD,
    CI_EXIT,
    CI_PROTOCOL,
    CI_FILENAME,
    CI_FILESIZE,
    CI_BATCH,
    CI_BATCH_ADD,
    CI_BATCH_REMOVE,
    CI_BATCH_MATCH,
    CI_PROF_FIELD,
    CI_PROF_VALUE,
    CI_SEARCH_FIELD,
    CI_SEARCH_VALUE,
    CI_BATCH_CLEAR,
    CI_SEND_PROTOCOL,
    CI_FILE_ACTION,
    CI_FILE_DESC,
    CI_FILE_DELETE,
    CI_PROF_TARGET,
    CI_PROF_NEXT,
    CI_BATCH_COPY
};
enum { CM_MAIN, CM_BOARD, CM_SETTINGS, CM_PROFILE, CM_ADMIN };

int session_impl_application_input(Session *s, char *line);
int session_impl_password_input(Session *s, char *line);
int session_impl_password_reset_command(Session *s, char *line);
int session_impl_password_change_command(Session *s, char *line);
int session_impl_account_command(Session *s, char *line);
int session_impl_authentication_result(Session *s, const BoardResult *completion, uint64_t now);
void session_impl_load_article_draft(Session *, const OperationResult *);
void session_impl_load_mail_draft(Session *, const OperationResult *);
int session_impl_password_prompt_result(Session *s, const BoardResult *completion, uint64_t now);
int session_impl_account_flags_result(Session *s, const BoardResult *completion, uint64_t now);
/**
 * @brief Handle editor memo, shortcut and buffer input before password routing.
 * @param s Session owning the active draft and prompt state.
 * @param input Pointer to a borrowed NUL-terminated line. May point into scratch on return.
 * @param scratch Caller storage of INPUT_LINE_MAX + 2 bytes, valid through editor dispatch.
 * @return 1 if consumed, 0 to continue dispatch using the resulting line.
 */
int session_impl_editor_preinput(Session *s, char **input, char *scratch);
/**
 * @brief Route an RTBBS editor command or text to the current draft.
 * @param s Session owning the document, undo data and pending operation.
 * @param line Borrowed NUL-terminated input, unchanged on return.
 * @return 0 outside the editor, 1 for all handled input including rejected operations.
 *         A handled input does not imply that the worker has committed a change.
 */
int session_impl_editor_input(Session *s, char *line);
int session_impl_editor_mode_command(Session *s, char *line);
int session_impl_draft_command(Session *s, char *line);
int session_impl_buffer_result(Session *s, const BoardResult *completion, uint64_t now);
int session_impl_board_editor_result(Session *s, const BoardResult *completion, uint64_t now);
/** Start or retry at line one. Preserve pending prompts, contents and undo. */
void session_editor_activate(SessionEditor *editor);
/** Select LINE or BETA at line one for a terminal or Web setting. Unknown
 * names leave the editor unchanged. This does not open or discard a draft. */
int session_editor_set_mode(SessionEditor *editor, const char *name);
/** End editing and dismiss upload and confirmation prompts. The caller owns
 * cursor resets, draft cleanup, revision handling and undo lifetime. */
void session_editor_deactivate(SessionEditor *editor);
void session_impl_undo_clear(Session *s);
EditorOutcome session_impl_edit_apply(Session *s, EditorOperation op, uint32_t first, uint32_t last,
                                      const char *text);
unsigned session_impl_editor_count(const Session *s);
int session_impl_board_options(Session *s, char *line);
int session_impl_board_structure_command(Session *s, char *line);
int session_impl_board_unlock_result(Session *s, const BoardResult *completion, uint64_t now);
/**
 * @brief Route RTBBS conversation commands outside the chat input loop.
 * @param s Session owning the conversation, target and connection generation.
 * @param line Borrowed NUL-terminated input. No pointer is retained.
 * @return Nonzero for consumed lines, including rejected commands.
 */
int session_impl_conversation_command(Session *s, char *line);
int session_impl_status_result(Session *s, const BoardResult *completion, uint64_t now);
/**
 * @brief Consume an awaited RTBBS chat completion once.
 * @param s Session owning the validated operation and conversation.
 * @param completion Borrowed result valid during this call.
 * @param now Current session time in milliseconds.
 * @return Nonzero if the session was awaiting a chat result.
 */
int session_impl_chat_result(Session *s, const BoardResult *completion, uint64_t now);
/** Snapshot RTBBS input and transport state for one notification decision.
 * Call again after output. Mail, announcements and chat use different deferral masks. */
NotificationAudience session_rtbbs_notification_audience(const Session *s);
/** Return zero on rejection or disconnect. Ignored room traffic counts as handled. */
int session_impl_chat_event(void *context, const ChatEvent *e);
/** Submit a borrowed connection memo. Return zero only for invalid text.
 * Queue refusal is handled by the regular submit path, without retry. */
int session_impl_chat_memo(Session *s, const char *text);
/** Consume a recognized editor chat shortcut, including invalid arguments.
 * Return zero for ordinary text and unrelated editor commands. */
int session_impl_editor_chat(Session *s, const char *line);
/**
 * @brief Handle one memo, room or private conversation line.
 * @param s Session owning the conversation, target and connection generation.
 * @param line Borrowed NUL-terminated input. No pointer is retained.
 */
void session_impl_chat_input(Session *s, char *line);
int session_impl_member_rights_command(Session *s, char *line);
int session_impl_member_directory_command(Session *s, char *line);
int session_impl_preference_command(Session *s, char *line);
/** Parse the exact terminal/Web label. Return -1 for an unknown spelling. */
int session_menu_mode_parse(const char *label);
/** Borrow the canonical label for the settings summary, defaulting to STANDARD. */
const char *session_menu_mode_name(int mode);
/** Set only the mode selector and value on an initialized request. */
void session_menu_mode_request(OperationRequest *q, int mode);
int session_impl_menu_settings_command(Session *s, char *line);
PreferenceValues session_impl_session_preferences(const Session *s);
void session_impl_preferences_request(const Session *s, BoardRequest *q);
/**
 * @brief Parse an article search and optional continuation cursor.
 * @param s Session owning the interaction and current selection.
 * @param line Borrowed NUL-terminated input. No pointer is retained.
 * @return Nonzero if consumed, including invalid arguments to a recognized command.
 */
int session_impl_search_command(Session *s, char *line);
/**
 * @brief Route an audit query to the worker for authorization.
 * @param s Session owning the interaction and current selection.
 * @param line Borrowed NUL-terminated input. No pointer is retained.
 * @return Nonzero if consumed, including invalid arguments to a recognized command.
 */
int session_impl_audit_request(Session *s, char *line);
/**
 * @brief Route RTBBS reading, navigation and composition input.
 * @param s Session owning the interaction and current selection.
 * @param line Borrowed NUL-terminated input. No pointer is retained.
 * @return Nonzero if consumed, including invalid arguments to a recognized command.
 */
int session_impl_article_command(Session *s, char *line);
int session_impl_traversal_result(Session *s, const BoardResult *completion, uint64_t now);
int session_impl_profile_walk_result(Session *s, const BoardResult *completion, uint64_t now);
int session_impl_report_result(Session *s, const BoardResult *completion, uint64_t now);
int session_impl_article_result(Session *, const BoardResult *, SessionResultView);
int session_rtbbs_mail_scan_display(Session *, SessionResultView);
/** Read the suffix of a signed reader key. Prompt once on invalid input. */
int session_rtbbs_relative_distance(Session *s, const char *digits, uint32_t *distance);
/** Compute the next position without modifying the current article or mail scan. */
ReaderPosition session_rtbbs_reader_position(const Session *s, const BoardRequest *scan,
                                             ReaderMove move, uint32_t distance);
/** Submit a fresh scan and retain the prepared request while pending. */
void session_rtbbs_start_scan(Session *s, BoardRequest *request);
/** Submit a scan without changing reader state, including a continuation in place. */
void session_rtbbs_submit_scan(Session *, BoardRequest *);
void session_rtbbs_scan_end(Session *);
void session_impl_check_page(Session *s);
void session_impl_profile_continue(Session *s);
/**
 * @brief Handle batch, direct transfer or RAW file input in the RTBBS command chain.
 * @param s Session owning the selection, transfer settings and pending operation.
 * @param line Borrowed NUL-terminated input, unchanged on return.
 * @return 1 for a handled command including a rejection, 0 to continue dispatch.
 */
int session_impl_transfer_command(Session *s, char *line);
/**
 * @brief Handle mail batch uploads at their later position in the command chain.
 * @param s Session receiving the validated transfer settings.
 * @param line Borrowed NUL-terminated input, unchanged on return.
 * @return 1 for a handled command including a rejection, 0 for other input.
 */
int session_impl_mail_batch_command(Session *s, char *line);
/**
 * @brief Consume the attachment list and prepare its binary continuation.
 * @param[in,out] s Session armed before submission. The result dispatcher clears
 *                  a rejected start and restores input when no request is pending.
 * @param[in] completion Borrowed result. Attachment IDs are copied as text.
 * @param[in] now Current tick, unused here.
 * @return Nonzero for a mail batch result, even when no request was accepted.
 */
int session_impl_mail_batch_result(Session *s, const BoardResult *completion, uint64_t now);
int session_impl_transfer_result(Session *s, const BoardResult *completion, uint64_t now);
/**
 * @brief Handle RTBBS vault queries and changes at their place in the command chain.
 * @param s Session receiving the request or syntax error.
 * @param line Borrowed NUL-terminated command, unchanged on return.
 * @return 1 for a recognized command including rejection, 0 to continue dispatch.
 */
int session_impl_vault_command(Session *s, char *line);
/**
 * @brief Update the visible directory choices and cursor.
 * @param s Session owning the RTBBS interaction.
 * @param completion Borrowed worker result, valid for this call.
 * @param now Session tick, unused by this handler.
 * @return 1 for a directory listing, 0 for other results.
 */
int session_impl_vault_children_result(Session *s, const BoardResult *completion, uint64_t now);
enum { WEB_BATCH_NONE, WEB_BATCH_MATCH, WEB_BATCH_COPY };

/**
 * @brief Handle the current batch copy receipt and request the next item on success.
 * @param s Session owning the RTBBS interaction.
 * @param completion Borrowed worker result, valid for this call.
 * @param now Session tick, unused by this handler.
 * @return 1 during a batch copy, 0 otherwise.
 */
int session_impl_batch_copy_result(Session *s, const BoardResult *completion, uint64_t now);
/**
 * @brief Handle file receipts, match results and board guide editor transitions.
 * @param s Session owning the RTBBS interaction.
 * @param completion Borrowed worker result, valid for this call.
 * @param now Session tick, unused by this handler.
 * @return 1 if handled, 0 to continue dispatch even if the editor was reset.
 */
int session_impl_vault_edit_result(Session *s, const BoardResult *completion, uint64_t now);
int session_impl_door_command(Session *s, char *line);
/**
 * @brief Dispatch one normalized RTBBS line according to the current interaction.
 * @param s Session owning the active adapter. UI selection can replace its state.
 * @param line Borrowed writable NUL-terminated input, valid only for this call.
 */
void session_impl_command(Session *s, char *line);
void session_rtbbs_command(Session *s, char *line);
/**
 * @brief Submit a required preference save before leaving RTBBS.
 * @param s Session owning the current preferences and pending operation.
 * @param action PREF_EXIT_LOGOUT or PREF_EXIT_QUIT.
 * @return 1 if the caller must stop here, even when submission failed.
 *         Only a successful save resumes the action. Zero permits immediate exit.
 */
int session_rtbbs_defer_exit(Session *s, PreferenceExit action);
/**
 * @brief Apply a validated Gather or SYSOP mail response once.
 * @param s Session owning the interaction and draft.
 * @param completion Borrowed result valid for this call.
 * @param now Current session time in milliseconds.
 * @return Nonzero when a pending interaction consumed this result.
 */
int session_impl_message_result(Session *s, const BoardResult *completion, uint64_t now);
/**
 * @brief Route a service command without executing administrative actions locally.
 * @param s Session owning the interaction and draft.
 * @param line Borrowed command, valid only for this call.
 * @return Nonzero if consumed, including invalid arguments and confirmation prompts.
 */
int session_impl_service_command(Session *s, char *line);
int session_impl_conference_command(Session *, char *);
int session_impl_conference_result(Session *, const OperationResult *);
const char *session_impl_conference_error(ConferenceStatus);
/**
 * @brief Apply a Gather answer through the existing message flow.
 * @param s Session owning the interaction and draft.
 * @param line Borrowed input separate from the session draft. No reference is retained.
 */
void session_impl_gather_input(Session *s, const char *line);
/**
 * @brief Apply a validated mail completion to the waiting RTBBS interaction.
 * @param s Session owning the mail navigation and editor.
 * @param completion Borrowed completion, valid during this call.
 * @param result Borrowed display view of the same completion.
 * @return Nonzero if a pending mail interaction consumed the result.
 */
int session_impl_mail_result(Session *s, const BoardResult *completion, SessionResultView result);
MailSessionEvent session_impl_mail_event(int action);
/**
 * @brief Set mail operation and display scope, then submit through the session.
 * @param s Session owning the pending operation.
 * @param q Writable request borrowed for this call. The worker checks authorization.
 */
void session_impl_mail_submit(Session *s, BoardRequest *q);
/**
 * @brief Route a line through the active RTBBS mail interaction.
 * @param s Session owning the interaction.
 * @param line Borrowed NUL-terminated command or answer. No pointer is retained.
 * @return Nonzero for consumed lines, including rejected commands and prompts.
 */
int session_impl_mail_command(Session *s, char *line);
void session_impl_web_view(Session *, const char *);
int session_impl_web_idle(Session *, int editing, int chatting);
void session_impl_web_update(Session *, char *);
int session_impl_web_update_result(Session *, const OperationResult *, SessionResultView);
const char *session_impl_chat_delivery(Session *, const OperationResult *, uint64_t, MessageId *);
int session_impl_web_view_result(Session *, const OperationResult *, SessionResultView);
int session_impl_binary_result(Session *s, const BoardResult *completion, uint64_t now);
void session_impl_normalize_command(Session *s, char *line, size_t size);
/**
 * @brief Dispatch one connector line before the terminal command parser.
 * @param s Session owning the negotiated marker, pending block and editor state.
 * @param line Mutable, NUL-terminated input borrowed during the call. Link parsing may split it.
 * @param size Byte count excluding the terminator.
 * @return 1 if consumed (including errors and disconnects), 0 for normal terminal input.
 */
int session_impl_connector_line(Session *s, char *line, size_t size);
void session_impl_binary_frame(Session *s, unsigned char kind, const void *data, size_t size);
void session_impl_queue_text(Session *s, const char *text);
void session_impl_page_clear(Session *s);
void session_impl_page_next(Session *s);
void session_rtbbs_page_prompt(Session *s);
void session_impl_emit(Session *s, const char *text);
void session_impl_show_menu(Session *s, int explicit_request);
void session_impl_show_help(Session *s, const char *topic);
int session_impl_number_arg(const char *p, uint32_t *number, const char **rest);
/**
 * @brief Read the positive continuation number preceding a list filter.
 * @param text Borrowed command argument or NULL if absent.
 * @param maximum Inclusive upper bound for this operation, within the content cursor range.
 * @param[out] cursor Set only when the number and separator are valid.
 * @return Borrowed suffix after one space, possibly empty, or NULL on a cursor error.
 * The caller checks the suffix so a bad filter retains its own error response.
 */
const char *session_impl_page_filter(const char *text, uint32_t maximum, uint32_t *cursor);
int session_impl_audit_number(const char *p, uint32_t *out);
int session_impl_audit_arguments(const char *args, BoardRequest *q);
void session_impl_audit_command(const Ui *ui, uint32_t cursor, char *out, size_t size);
int session_impl_safe_text(const char *p);
/**
 * @brief Read a literal ASC or DESC without deciding whether a filter is required.
 * @param arg Borrowed, NUL-terminated argument starting at the direction.
 * @param[out] descending One for DESC, zero for ASC.
 * @param[out] filter Borrowed suffix after one space, possibly empty. NULL for a bare direction.
 * @return One on match, zero with both outputs unchanged otherwise.
 */
int session_impl_scan_direction(const char *arg, int *descending, const char **filter);
/**
 * @brief Decode the required scope, author and title for FIND or SCAN.
 * @param arg Borrowed text beginning with the scope. The caller checks transport controls.
 * @param[out] q Request being prepared. A valid scope may be set before a later error.
 * @return One on success, zero if the caller must discard the request.
 */
int session_impl_find_arguments(const char *arg, BoardRequest *q);
/**
 * @brief Route RTBBS extended commands in their original priority order.
 * @param s Session owning navigation, transfer and pending request state.
 * @param line Borrowed NUL-terminated input, unchanged on return.
 * @return 1 for a handled command including a rejection, 0 to continue dispatch.
 */
int session_impl_extended_command(Session *s, char *line);
/**
 * @brief Consume a pending RTBBS dialogue, including cancellation and retry.
 * @param s Session owning the dialogue and its navigation state.
 * @param line Borrowed NUL-terminated answer, unchanged on return.
 * @return 1 when a dialogue was active, 0 otherwise.
 */
int session_impl_classic_input(Session *s, const char *line);
/**
 * @brief Handle an RTBBS dialogue or a command in the current screen.
 * @param s Session owning the screen, reader and pending request state.
 * @param line Borrowed NUL-terminated input, unchanged on return.
 * @return 1 if consumed, 0 to continue dispatch even after a screen change.
 */
int session_impl_classic_commands(Session *s, const char *line);
void session_impl_selection_reset(Session *s);
void session_impl_submit(Session *s, BoardRequest *q);
#endif
