#ifndef LINER_SESSION_MMM_INTERNAL_H
#define LINER_SESSION_MMM_INTERNAL_H
#include "session_io.h"
#include "session_display.h"
#include "session_policy_core.h"
#include "form_flow_core.h"
#include "authentication_core.h"
#include "batch_core.h"
#include "editor_core.h"
#include "mmm_input.h"
#include "mail_query.h"
#include "vault_types.h"
#include "mmm_scan_cursor.h"
#include "notification_core.h"

typedef enum {
    MAIN_SCREEN,
    NOTES_SCREEN,
    BOARD_SCREEN,
    INDEX_SCREEN,
    OPEN_SCREEN,
    MAIL_SCREEN,
    FILER_SCREEN,
    CHAT_SCREEN,
    TERM_SCREEN,
    GAMES_SCREEN,
    NEW_SCREEN,
    MANAGE_SCREEN,
    TALK_SCREEN,
    MASH_OTHERS_SCREEN,
    KTBBS_ENTER_SCREEN,
    KTBBS_EXT_SCREEN,
    BIG_MODEL_EXT_SCREEN
} MmmScreen;
typedef enum {
    INPUT_NONE,
    INPUT_LOGIN,
    INPUT_PASSWORD,
    INPUT_BOARD_PASSWORD,
    INPUT_TITLE,
    INPUT_BODY,
    INPUT_EDITOR,
    INPUT_NOTE,
    INPUT_RESPONSE,
    INPUT_FIND,
    INPUT_FILE_PASSWORD,
    INPUT_KTBBS_CONFIRM
} MmmPrompt;
typedef enum {
    JOB_NONE,
    JOB_AUTH,
    JOB_BOARDS,
    JOB_NAMED,
    JOB_BOARD,
    JOB_UNLOCK,
    JOB_INDEX,
    JOB_BROWSE,
    JOB_READ,
    JOB_SEEN,
    JOB_PREPARE,
    JOB_POST,
    JOB_MAIL,
    JOB_FILES,
    JOB_FILE_UNLOCK,
    JOB_FILE_ADD,
    JOB_CHAT,
    JOB_PREF,
    JOB_PROFILE,
    JOB_GAME,
    JOB_TRANSFER,
    JOB_MAIL_BATCH,
    JOB_SEQUENCE,
    JOB_NEW_BEGIN,
    JOB_NEW_PAGE,
    JOB_NEW_READ,
    JOB_OFF,
    JOB_SCANLIST,
    JOB_SCANLIST_SAVE,
    JOB_LABEL,
    JOB_OPEN_WINDOW,
    JOB_OPEN_PAGE,
    JOB_OPEN_READ,
    JOB_NOTE_DRAFT,
    JOB_NOTE_DRAFT_SAVE,
    JOB_NOTE_DRAFT_STATUS,
    JOB_NOTE_DRAFT_DROP,
    JOB_NOTE_CHANGE,
    JOB_NOTE_DRAFT_DROPPED,
    JOB_STREAM_READ,
    JOB_STREAM_SEEN,
    JOB_MANAGE,
    JOB_PFILE_APPEND,
    JOB_PFILE_MAIL,
    JOB_SIGNATURE,
    JOB_SIGNATURE_EDIT,
    JOB_SIGNATURE_SAVE,
    JOB_CONFERENCE,
    JOB_KTBBS_FIND,
    JOB_KTBBS_STATUS,
    JOB_BIG_MODEL_PAGE,
    JOB_BIG_MODEL_WINDOW,
    JOB_BIG_MODEL_DESTINATIONS,
    JOB_BIG_MODEL_LIST,
    JOB_BIG_MODEL_LIST_SAVE,
    JOB_BIG_MODEL_PASSWORD,
    JOB_BIG_MODEL_MENU,
    JOB_WANI_MODE,
    JOB_WANI_CONFIG,
    JOB_WANI_RESOLVE,
    JOB_WANI_PAGE,
    JOB_WANI_WINDOW,
    JOB_WANI_SCAN,
    JOB_WANI_PERSONAL,
    JOB_WANI_PASSWORD,
    JOB_WANI_TOPIC,
    JOB_WANI_SIGNATURE,
    JOB_NET_PAGE,
    JOB_NET_HEADER,
    JOB_NET_BODY,
    JOB_NET_SEEN,
    JOB_NET_OPERATION,
    JOB_NET_PEERS,
    JOB_NET_TOPIC,
    JOB_NET_DRAFT,
    JOB_NET_FIND,
    JOB_NET_DRAFT_SAVE,
    JOB_VS_PAGE,
    JOB_VS_BODY,
    JOB_VS_MARK,
    JOB_VS_SETTING,
    JOB_VS_LOOKUP,
    JOB_VS_TOPIC,
    JOB_WWIV_SETTING,
    JOB_WWIV_SCAN_BOARDS,
    JOB_WWIV_TITLES,
    JOB_WWIV_NEXT,
    JOB_WWIV_BODY,
    JOB_WWIV_SEEN,
    JOB_WWIV_SYSOP_MAIL,
    JOB_WWIV_ACTIVITY,
    JOB_ERIKA_SETTINGS,
    JOB_ERIKA_INDEX,
    JOB_ERIKA_SCAN_BOARDS,
    JOB_ERIKA_SCAN_INDEX,
    JOB_ERIKA_APPEND_PAGE,
    JOB_ERIKA_BODY,
    JOB_ERIKA_SEEN,
    JOB_ERIKA_ACTIVITY,
    JOB_ERIKA_SYSOP_MAIL,
    JOB_PASSWORD_CHANGE
} MmmJob;

/** Only the active adapter owns these fields. Wipe both on every terminal step. */
typedef struct {
    char old_password[129], new_password[129];
} MmmPasswordChange;

typedef struct {
    int mode, cancel;
    MmmJob job;
    DisplayScreen failure;
    int new_prompt, confirm_prompt, done_prompt;
} MmmPasswordStep;
typedef enum {
    OPEN_BOARD_MENU,
    OPEN_INDEX,
    OPEN_BASE,
    OPEN_POST,
    OPEN_NEW,
    OPEN_NEW_OR_INDEX
} MmmBoardAction;
typedef enum {
    BROWSE_READ,
    BROWSE_INDEX,
    BROWSE_EXACT,
    BROWSE_RESPONSE,
    BROWSE_TITLES,
    BROWSE_FLAT_LIST,
    BROWSE_KTBBS_TITLE,
    BROWSE_FLAT_BODY
} MmmBrowse;

/* Request construction and result routing must agree on flat views,
 * independent of the order in which new reader modes are declared. */
static inline int mmm_flat_browse(MmmBrowse purpose) {
    return purpose == BROWSE_FLAT_LIST || purpose == BROWSE_KTBBS_TITLE ||
           purpose == BROWSE_FLAT_BODY;
}

/** Initial range for a new browse. Subsequent pages only replace the cursor. */
typedef struct {
    uint32_t root, start;
    int descending, unread;
} MmmBrowseRange;

typedef struct {
    Language language;
    MmmScreen screen;
    MmmPrompt input;
    MmmJob job;
    MmmBoardAction action;
    MmmBrowse browse;
    ApplicationForm application;
    char auth_op, login[33];
    uint32_t parent, ancestors[1024];
    unsigned depth;
    uint32_t board_target, lock, target, next, page_start, rows[8];
    unsigned row_count;
    int board_has_children, listed_groups;
    uint32_t note_parent;
    int topics;
    uint32_t root, article, reply_number, browse_root, number_seen, search_next;
    int descending, unread, search_responses;
    char search[81], board_title[81];
    uint32_t post_parent, insert_at, note_draft_revision, note_board;
    int numbered, undo, pfile_editing, signature_editing;
    /* Zero denotes a text document. A binary file may itself be empty. */
    size_t binary_size_plus_one;
    char pfile[MMM_PFILE_MAX + 1];
    unsigned first_digit;
    char title[81], undo_title[81], body[CONTENT_BODY + 1], undo_body[CONTENT_BODY + 1];
    uint32_t mail_to, mail_parent, mail_revision, service_next, file_text_id;
    MailAttachments attachments;
    MailListMode mail_mode;
    char mail_filter[MAIL_FILTER_BYTES + 1], profile_filter[81];
    unsigned profile_scope;
    uint32_t profile_group, profile_next;
    NotificationState notifications;
    int file_action, chatting;
    char file_path[MMM_FILE_PATH_MAX + 1];
    char requested_path[MMM_FILE_PATH_MAX + 1];
    char file_filter[MMM_FILE_FILTER_MAX + 1];
    uint32_t selected_file; /**< Last detail received by NET-COCK or VS. Zero means none. */
    BatchSelection files;
    int close_after_batch;
    int pager, editor;
    unsigned ui_aux;
    uint64_t login_at, new_since, new_until;
    int sequence_read, sequence_override;
    uint64_t session_since;
    int continuous, stream_paused, stream_all, stream_is_board;
    uint32_t stream_seen, stream_seen_board;
    unsigned stream_at;
    uint32_t stream_next;
    MmmScanCursor scan;
    uint32_t open_board;
    ConferenceAction conference_action;
    uint32_t conference_room, conference_scope, conference_next, conference_mark;
    int conference_automatic;
} MmmUi;

/** Return whether the MASH adapter owns this session. */
int mmm_is_mash(const Session *s);
/** Consume a main or others number, including an invalid selection. */
int mash_menu_number(Session *s, uint32_t n);
/** Try an authenticated MASH shortcut. Zero leaves the line for shared dispatch. */
int mash_service_line(Session *s, const char *text);
/** Resolve an open or readnews selection through the shared board request. */
void mmm_open_board(Session *s, MmmOpen command);
/** Apply a trimmed sequencer argument or request the current value. */
void mmm_sequencer_command(Session *s, const char *arg);
/** Test whether the board action first requests a new-article window. */
int mmm_open_new_only(const MmmUi *m);
/** Request a note index and remember the cursor only if accepted. */
void mmm_index_page(Session *s, uint32_t cursor);
/** Request a board by persistent ID, recording the target on submission. */
void mmm_ui_board(Session *s, uint32_t id);
/** Stop repeating the current search without discarding the previous query. */
static inline void mmm_stop_search(MmmUi *m) {
    m->search_next = 0;
    m->search_responses = 0;
}

/** Resume the active search with its original filters and a new cursor. */
void mmm_continue_browse(Session *s, uint32_t cursor);
/** Consume one completion for the active adapter. The result and view are borrowed.
 * Clear the previous job before any callback can submit its successor.
 */
void mmm_result(Session *s, const OperationResult *r, SessionResultView projection, uint64_t now,
                int cancelled);
/** Display the final transfer outcome and restore the prompt. Only non-personal
 * transfers consume a pending batch disconnect request. */
void mmm_transfer_finish(Session *s, int ok, unsigned id, uint64_t size, int recovery);

static inline int mmm_original_profile(const Session *s) {
    return s->ui_binding.active == session_ui_mmm();
}

MmmUi *mmm_state(Session *s);
const MmmUi *mmm_view(const Session *s);
const char *mmm_local(const Session *s, const char *en, const char *ja);
void mmm_prompt(Session *s);
void mmm_menu(Session *s, int requested);
OperationRequest *mmm_request(Session *s, char op);
/** Prepare a numbered operation for the selected board. The caller chooses
 * the operation-specific scope, fills any page fields and passes ownership
 * to mmm_submit. A NULL result already reported the allocation failure. */
OperationRequest *mmm_scoped_request(Session *s, char op, int action, uint32_t number, int scope);
typedef struct {
    uint32_t board;
    uint32_t article;
    uint32_t role_board; /* Selected board during temporary traversal, or zero for normal lookup. */
} MmmReadReceipt;
/** Build a mark for the displayed article. Pass the result (including NULL) to
 * mmm_submit. The caller controls when output is complete and whether to retry. */
OperationRequest *mmm_seen_request(Session *s, MmmReadReceipt receipt);
int mmm_submit(Session *s, OperationRequest *q, MmmJob job);
/**
 * @brief Borrow the current composition and its undo buffers for synchronous editing.
 * @param m Live state owned by the active MMM-family adapter.
 * @return A view into m. Do not retain it across a composition or UI change.
 */
EditorDocument mmm_editor_document(MmmUi *m);
/** Clear a borrowed working draft and undo data without changing the input prompt. */
void mmm_clear_composition(MmmUi *m);
/** End editing after cancellation or completion. Callers retain their own screen state. */
void mmm_finish_composition(MmmUi *m);
/** Copy a borrowed successful article draft result into the editor.
 * Return 1 after replacing the composition, or 0 with no changes if no draft exists.
 */
int mmm_restore_note_draft(MmmUi *m, const OperationResult *r);
/** Dispatch an MMM or MASH personal-file option. The argument is borrowed. */
void mmm_pfile_command(Session *s, const char *arg);
/** Borrow a binary file until the next mutation. NULL means text, not empty binary. */
const char *mmm_personal_source(const Session *s, size_t *size);
/** Replace on successful receipt only. The session supplies the transfer mode. */
int mmm_personal_receive(Session *s, const char *text, size_t size);
/** Replace the personal buffer from separate borrowed storage. Empty input clears it.
 * Reject oversized or missing nonempty data without modifying the buffer.
 * The transfer adapter owns the binary length tag.
 */
int mmm_pfile_replace(MmmUi *m, const char *data, size_t size);
/** Start editing a text personal file in a fresh composition, leaving the original intact. */
void mmm_pfile_edit(MmmUi *m);
void mmm_pfile_receive(Session *s, const char *bytes);
/** Return 1 for text, including an empty file. For binary data, notify once and return 0.
 * The length tag and the stored bytes remain unchanged.
 */
int mmm_pfile_require_text(Session *s);
void mmm_pfile_append(Session *s, const char *text, size_t size);
/**
 * Consume and wipe a mutable password-change line. Return the adapter's next
 * prompt after processing. Only the new and confirmation prompts retain
 * temporary values. Cancel, rejection and submission all return done_prompt
 * with both fields cleared. Only the worker may change the account.
 */
int mmm_password_step(Session *s, MmmPasswordChange *change, char *line, MmmPasswordStep step);
void mmm_bad_service_command(Session *s);
/** Request a session table page. Activity Core authorizes the requested scope. */
void mmm_activity_page(Session *s, uint32_t cursor, int all, MmmJob job);
/** Only an accepted request can advance the selection or consume a stream row. */
int mmm_simple_operation(Session *s, char op, int action, uint32_t number, MmmJob job);
/**
 * Dispatch an already parsed mail selection. The adapter owns confirmation;
 * the worker authorizes the operation. A handled command may still be busy.
 * @return Zero only when the adapter should try another command.
 */
int mmm_mail_numbered(Session *s, MmmMailAction action, uint32_t number);
/**
 * Ask the worker to resolve a new mail recipient. The name is borrowed for this call.
 * @return Zero for malformed input. A handled name does not imply acceptance or delivery.
 */
int mmm_mail_begin(Session *s, const char *recipient);
/** Request a mailbox position using the active dialect's cursor convention. */
void mmm_mail_sequence(Session *s, uint32_t cursor, int descending);
void mmm_mail_list(Session *s, MailListMode mode, uint32_t cursor);
/**
 * Continue the active mailbox listing using the last result cursor.
 * @return Zero only when there is no next page. A busy worker leaves the cursor intact.
 */
int mmm_mail_more(Session *s);
/** Start a fresh listing at the requested path, or the current path when empty. */
void mmm_ui_open_filer(Session *s, const char *path);
void mmm_file_enter(Session *s, const char *path);
/** Request the parent listing without changing the current directory. */
void mmm_file_parent(Session *s);
void mmm_profile(Session *s, const char *arg);
/** Check shared and profile-specific input state, independent of login and screen. */
int mmm_service_ready(const Session *s);
/** Consume an LN command, including invalid arguments. Zero leaves line untouched. */
int mmm_extension_command(Session *s, char *line);
/** Direct and LN signature commands use the same argument grammar. */
void mmm_signature_command(Session *s, const char *arg);
void mmm_extensions_hint(Session *);
int mmm_custom_main(Session *s);
/** Show the next field or review request without advancing the form. */
void mmm_application_prompt(Session *s, const ApplicationForm *form);
/** Use the input specification only when the active dialect declined its own prompt. */
void mmm_shared_prompt(Session *s, DisplayScreen prompt);
/** Show the dialect's body or edit prompt. Return zero for all other inputs,
 * including titles and confirmations, so the caller can choose its own fallback. */
int mmm_editor_prompt(Session *s);
/** Menu fallback for MMM and MASH, after dialect dispatch. */
void mmm_default_menu(Session *s);
/** Request the active menu before rendering the shared help hints. */
void mmm_shared_help(Session *s, const char *topic);
/** Resolve only the services with matching area prompts in VS and NET-COCK. */
DisplayScreen mmm_service_prompt(MmmScreen screen, DisplayScreen fallback);
void mmm_area_prompt(Session *s, MmmScreen screen);
int mmm_custom_submenu(Session *s, MmmScreen screen);
/** Render a shared service after dialect-specific panels and overrides.
 * Only callers with a standard file, chat or game menu may delegate it. */
void mmm_service_menu(Session *s);
int mmm_display_submenu(Session *s, DisplayScreen screen, const DisplayMenuView *view);
/** Emit selection receipts in queue order. Supply the heading's row count
 * or zero for unframed lists. A non-null summary requests sized rows and
 * receives totals for the selection, including completed downloads. */
void mmm_batch_rows(Session *s, DisplayScreen screen, size_t row_count,
                    DisplayTransferView *summary);
/** Address selected before the telegram text is entered. Never retarget
 * a draft by looking up a new generation when submitting it.
 */
typedef struct {
    unsigned long connection;
    uint64_t generation;
} MmmTelegramTarget;

/** Retain only the address, not the display name, login or profile. */
static inline MmmTelegramTarget mmm_telegram_target(const ChatPresenceRow *peer) {
    return (MmmTelegramTarget){peer->connection, peer->generation};
}

/** Keep named peers other than the local connection in display order. */
void mmm_filter_peers(ChatPresence *list, unsigned long self);
/** Collect the named, non-local rows. A rejected query returns zero with an empty list. */
int mmm_collect_peers(const Session *s, ChatPresence *list);
/** Borrow a row from the last display until the next refresh. Delivery rechecks the generation. */
const ChatPresenceRow *mmm_displayed_peer(const ChatPresence *list, unsigned long id, int telegram);
/** Refresh the session-owned connection list without numbering the rows. */
void mmm_list_peers(Session *s, ChatPresence *list);
/** Resolve a typed line once, when chosen. Listed peers use mmm_telegram_target instead. */
MmmTelegramTarget mmm_telegram_select(const Session *s, unsigned long connection);
/** Send to the selected generation, including zero for an unavailable line. */
void mmm_telegram_send(Session *s, MmmTelegramTarget target, const char *text);
/** Use only a receiving row in the borrowed snapshot, never the live replacement.
 * Return zero for invalid fields or an unlisted/refusing peer. One means handled,
 * including a busy session, and does not acknowledge delivery. */
int mmm_telegram_listed(Session *s, const ChatPresence *peers, const char *number,
                        const char *body);
/** Resolve a typed line at submission even without a previous list.
 * Return zero for invalid fields, one once handed to the send path regardless of delivery. */
int mmm_telegram_live(Session *s, const char *number, const char *body);
/* MASH ! is available outside the chat screen and checks feature availability. */
void mmm_mash_wire(Session *s, const char *argument);
void mmm_sysop_call(Session *, const char *);
/* Consumes the request. Only mute changes carry a login from the peer list. */
void mmm_submit_chat_preference(Session *s, OperationRequest *request, ChatPreferenceAction setting,
                                const ChatPresenceRow *peer);
void mmm_set_telegram_reception(Session *s, int enabled);
/** Parse one borrowed line in the shared MMM chat screen. */
void mmm_chat_line(Session *s, const char *text);
typedef enum { MMM_CHAT_CLEAR_FIRST, MMM_CHAT_NOTIFY_FIRST } MmmChatLeaveOrder;
/** Leave once. The caller owns the destination and its prompt. */
void mmm_chat_leave(Session *s, MmmChatLeaveOrder order);
typedef enum {
    MMM_CHAT_JOIN,
    MMM_CHAT_ONLINE,
    MMM_CHAT_EMPTY_CALL,
    MMM_CHAT_TALK_ON,
    MMM_CHAT_TALK_OFF
} MmmChatControl;
typedef enum { MMM_CHAT_SAY, MMM_CHAT_CALL } MmmChatMessage;

/** Controls have fixed payloads. Only telegrams carry a connection and generation. */
void mmm_chat_control(Session *s, MmmChatControl control);
/** Borrow one message for this call. Zero means invalid input. A handled command
 * can still be busy or unavailable; submission already reports those failures. */
int mmm_chat_message(Session *s, MmmChatMessage kind, const char *text);
void mmm_games(Session *s, uint32_t id);
void mmm_game_selection(Session *s, const char *argument);
/** Request the initial scan list for an authenticated session.
 * Return 1 and switch the stream mode only after the worker accepts the request.
 * The caller owns date parsing and any pending prompt.
 */
int mmm_start_new_scan(Session *s, int continuous);
/** Build a scan position update for mmm_submit. Zero can be an explicit reset.
 * The caller decides when to consume the scan window, even if submission fails.
 * NULL means allocation failed and the notice was already displayed. */
OperationRequest *mmm_sequence_request(Session *s, char op, int action, uint64_t until);
/** Ordered scans address a board by number. Filtered scans use a board and
 * article scope. The worker checks visibility in both modes. */
typedef enum { MMM_ORDERED_NEWS, MMM_FILTERED_NEWS } MmmNewsMode;
typedef struct {
    uint32_t board, cursor;
    ArticleScope scope;
    uint64_t since, until;
    int unread, skip_denied, descending;
} MmmNewsPage;

/** Allocate a news request for mmm_submit. NULL already reported allocation failure. */
OperationRequest *mmm_news_request(Session *s, MmmNewsMode mode, MmmNewsPage page);
void mmm_new_page(Session *s, uint32_t cursor);
void mmm_stream_pause(Session *s);
void mmm_stream_step(Session *s);
/** Apply a continuous reading key and prompt, without posting a receipt. */
void mmm_stream_input(Session *s, unsigned char ch, int ktbbs);
/** Handle a split line in the news menu. Return zero for an unknown command. */
int mmm_scan_command(Session *s, const char *name, const char *arg);
/** Consume a scan completion, borrowing the projected page only for this call.
 * Return zero for jobs owned by other handlers. The caller owns the prompt.
 */
int mmm_scan_result(Session *s, MmmJob job, const OperationResult *r, const OperationPage *page);
void mmm_off(Session *s, int skip);
/** Route a lowercased service name after the adapter has handled its own shortcuts.
 * The name and argument borrow the current input. The caller handles rejection.
 */
int mmm_named_service(Session *s, MmmScreen area, char *name, char *argument);
int mmm_service_line(Session *s, char *text);
void mmm_manage_result(Session *, const char *);
void mmm_ui_open_management(Session *s);
void mmm_manage_menu(Session *s);
void mmm_manage_panel(Session *);
DisplayScreen mmm_native_panel(const Session *s);
void mmm_extensions_panel(Session *);
void mmm_editor_panel(Session *);
void mmm_ui_choice_panel(Session *, const char *const *, unsigned);
/** Per-adapter continuation for TOPIC MORE, independent of the read marker. */
typedef struct {
    ConferenceAction action;
    uint32_t next;
} MmmTopicCursor;

/** Return one for a listing after saving its continuation, even on an empty page.
 * Post, delete and seen responses leave the previous listing intact and return zero. */
int mmm_topic_begin_page(Session *s, MmmTopicCursor *cursor, const ConferenceReply *reply,
                         DisplayScreen posted, DisplayScreen deleted);
typedef struct {
    DisplayScreen posted, deleted, row, empty;
    TopicRowPolicy policy;
} MmmTopicDisplay;

/**
 * @brief Render a TOPIC page and submit any read receipt before the borrow ends.
 * @param s Session receiving the result. Recheck liveness after rendering.
 * @param job Originating adapter's result route for the receipt.
 * @param cursor Session-owned continuation, updated before displaying rows.
 * @param page Borrowed for this call. Ignore absent or unrelated pages.
 * @param display Borrowed row policy and notices. DISPLAY_SCREEN_COUNT omits the empty notice.
 */
void mmm_topic_result(Session *s, MmmJob job, MmmTopicCursor *cursor, const OperationPage *page,
                      const MmmTopicDisplay *display);
/** Submit a TOPIC command. The job selects the originating UI's result handler. */
void mmm_topic_request(Session *s, MmmJob job, ConferenceAction action, uint32_t cursor,
                       const char *text);
int mmm_topic_command(Session *s, MmmJob job, const MmmTopicCursor *cursor, const char *key,
                      const char *argument);
void mmm_conference_enter(Session *, const char *);
int mmm_conference_line(Session *, char *);
void mmm_conference_result(Session *, const ConferenceReply *);
void mmm_conference_menu(Session *);
void mmm_conference_tick(Session *);
void mmm_mail_result(Session *s, const OperationResult *r, SessionResultView projection);
void mmm_mail_batch_result(Session *s, const OperationFeedback *feedback);
void mmm_file_result(Session *s, const OperationResult *r, const OperationPage *page, int add);
int mmm_chat_event(Session *s, const ChatEvent *e);
void mmm_chat_result(Session *s, const OperationResult *r, uint64_t now);
void mmm_settings_summary(Session *s);
void mmm_render_profile(Session *s, const OperationPage *page);
/** Keep only the IDs of this page. Optional numbered rows borrow the page
 * until rendering finishes. Pass NULL for streaming or a custom layout. */
void mmm_map_article_page(MmmUi *m, const ArticlePage *page, DisplayListRow *rows);
void mmm_render_news(Session *s, const ArticlePage *page);
/* Shared typed terminal actions. Each profile owns its input grammar. */
/** Submit a catalog page without changing menu slots. Flat scans use parent zero.
 * Returns one only if the request was accepted. Each UI handles its own scan state. */
int mmm_submit_board_page(Session *s, uint32_t parent, uint32_t cursor, int flat, MmmJob job);
/* Profile hints for board discovery and rendering. The catalog owns visibility. */
typedef struct {
    int flat, map, track_groups;
} MmmBoardListing;
MmmBoardListing mmm_board_listing(const Session *s);
void mmm_ui_boards(Session *, uint32_t);
void mmm_ui_shared_command(Session *, char *);
/**
 * @brief Handle UI, DRAFT, LOGOUT and TALK on screens that opt into all four.
 * @param s Session after the adapter's screen and prompt checks.
 * @param key Separate, ASCII-uppercase key from the adapter.
 * @param argument Case-preserving argument borrowed from line.
 * @param line Original writable input. A handler may split it in place.
 * @return One for a recognized key even on rejection, zero without changing input otherwise.
 */
int mmm_direct_extension(Session *s, const char *key, char *argument, char *line);
/** Render the usage entry for a parsed command with a help topic. */
void mmm_command_usage(Session *s, MmmCommand cmd);
/** Handle a parsed board or note command. Arguments are borrowed and may
 * be split in place. Return zero only for commands outside this group. */
int mmm_notes_command(Session *s, MmmInput input);
void mmm_ui_shared_logout(Session *);
/** Let the active dialect handle or translate a borrowed writable input line first. */
void mmm_editor_line(Session *s, char *text);
typedef enum { MMM_DRAFT_STANDARD, MMM_DRAFT_NET_COCK } MmmDraftMode;
/** Save the current mail or article after dialect validation. The invoking
 * command selects the completion route, including within the NET-COCK editor. */
void mmm_save_draft(Session *s, MmmDraftMode mode);
/** Handle a borrowed writable editor command after any dialect translation. */
void mmm_ui_editor(Session *s, char *text);
/** Open a row or scan target. Zero retains the shared "#0" name lookup. */
void mmm_ui_board_menu(Session *s, uint32_t id);
typedef enum { MMM_NET_DIRECTORY, MMM_WANI_DIRECTORY } MmmBoardDirectory;
/** Build a service lookup from a borrowed name. Only WANI scopes it to parent.
 * On success transfer the returned request to mmm_submit. On error the
 * diagnostic has already been sent and no request is outstanding here. */
OperationRequest *mmm_board_lookup_request(Session *s, const char *name,
                                           MmmBoardDirectory directory, uint32_t parent);
void mmm_ui_enter_board(Session *, const char *, MmmBoardAction);
void mmm_ui_read_article(Session *s, uint32_t id);
/**
 * @brief Parse a scanlist update and submit it to the dialect's own store.
 * @param[in,out] s Borrowed session. Only accepted requests replace its pending job.
 * @param[in,out] arg Mutable arguments, tokenized in place and never retained.
 * @param[in] job JOB_SCANLIST_SAVE for MMM/MASH or JOB_BIG_MODEL_LIST_SAVE.
 * @return Zero for invalid syntax or job. One if handled, including a reported failure.
 */
int mmm_save_scanlist(Session *s, char *arg, MmmJob job);
typedef enum { MMM_FIND_TEXT, MMM_FIND_AUTHOR } MmmFindField;
/** Submit a current-board FIND with a borrowed search term and inclusive cursor.
 * The dialect validates its input and keeps its page state unless accepted. */
int mmm_find_board_articles(Session *s, MmmFindField field, const char *term, uint32_t cursor,
                            MmmJob job);
/** Resolve an article ID across boards through the worker's access checks.
 * Only for global reads. Never retry a refused board or thread read here.
 * Return one when the worker accepts the request. */
int mmm_read_global_article(Session *s, uint32_t id, MmmJob job);
/** Submit a current-board read, constrained to a thread when root is nonzero.
 * Only a nonzero return permits the caller to change the accepted read context. */
int mmm_read_board_article(Session *s, uint32_t id, uint32_t root, MmmJob job);
/** Allocate a board-scoped read while preserving the selected board for role checks.
 * On success set number and transfer ownership to mmm_submit. NULL reports allocation failure. */
OperationRequest *mmm_scan_article_request(Session *s, uint32_t board);
/** Dispatch an index or article key. The adapter prompts after dispatch. */
void mmm_reader_key(Session *s, unsigned char ch);
/** Consume a note number or response suffix. Invalid input ends the prompt
 * without starting a new browse. The input line is borrowed. */
void mmm_reader_number(Session *s, const char *text);
/** Finish the search prompt with a borrowed title or response query. */
void mmm_reader_search(Session *s, const char *text);
/** Reset the local range before requesting its first page. A busy worker
 * retains its existing job even though the range has changed. */
void mmm_ui_browse(Session *s, MmmBrowse purpose, MmmBrowseRange range);
/** Build a browse request without changing the current reader or copying its search. */
OperationRequest *mmm_browse_request(Session *s, MmmBrowse purpose, MmmBrowseRange range);
/** Continue at the next note, optionally retaining the unread filter. */
void mmm_next_note(Session *s, int unread);
void mmm_ui_prepare_post(Session *, uint32_t);
/** Submit an article withdrawal after the calling UI has checked its confirmation. */
void mmm_withdraw_confirmed(Session *s, uint32_t id);
/** Start a login or registration with the supplied ID and the site's account policy. */
void mmm_ui_auth_start(Session *s, const char *name, AuthenticationMode mode);
/** For signed-out prompts supporting login without an ID, ask for it on the next line.
 * This applies to the command, not a subsequent empty reply or automatic registration. */
void mmm_login_command(Session *s, const char *argument);
void mmm_ui_choose_profile(Session *, char *);
void mmm_ui_note_draft_command(Session *, const char *);
void mmm_ui_open_setup(Session *);
/** Forget the listing path without changing the selected board or page. */
void mmm_reset_board_path(MmmUi *m);
/** Reset the path and request the first page using the current UI's listing mode. */
void mmm_ui_root_boards(Session *s);
/** Restore the previous listing parent (including root) without selecting a board.
 * Return zero with no changes for empty history. The caller decides what to show next. */
int mmm_pop_board_parent(MmmUi *m);
void mmm_ui_subboards(Session *, uint32_t);
int mmm_ui_mail_command(Session *, const char *, char *);
/** Resolve an optional NET-COCK or VS file number. Only an empty argument
 * uses the remembered ID. Return zero for an invalid or missing target. */
int mmm_file_target(const MmmUi *m, const char *argument, uint32_t *id);
/** Request details for a validated file ID. A batch addition waits for the
 * authorized details before modifying the queue. */
void mmm_ui_file_info(Session *s, uint32_t id, int add_to_batch);
int mmm_ui_filer_command(Session *s, const char *name, const char *arg);
/** Handle the common batch submenu edits only. C ignores its argument, D
 * requires a complete positive ID. Return 0 without changing the selection
 * for malformed input or another UI-specific command. */
int mmm_batch_prune(BatchSelection *files, const char *key, const char *argument);
/** Start a batch from a parsed Y/O choice. Only a started transfer can request logout. */
void mmm_ui_batch_choice(Session *s, int close_after);
int mmm_ui_term_command(Session *, char *, char *);
int mmm_ui_manage_command(Session *, const char *, char *);
/* Select a known protocol index from a shortcut, or parse a full command name. */
int mmm_ui_select_protocol(Session *s, unsigned protocol);
int mmm_ui_transfer_protocol(Session *s, const char *name);
/** Submit the current directory page. NULL selects an unfiltered listing.
 * An empty filter still encodes a query. Return true only after queue acceptance. */
int mmm_submit_file_page(Session *s, uint32_t cursor, const char *filter);
/** Select a valid YYYY-MM-DD filter without submitting it. Invalid dates
 * leave the previous selection intact. The caller owns the directory and prompt. */
int mmm_select_file_news(Session *s, const char *date);
void mmm_ui_file_page(Session *, uint32_t);
void mmm_ui_transfer(Session *s, TransferMode mode, uint32_t id, const char *text);
/** Save a borrowed filter and request the first profile page. A filter over 80
 * bytes returns zero without changing the search. A busy queue still leaves
 * the new selection in place. Pass the adapter's existing group when retained. */
int mmm_profile_start(Session *s, unsigned scope, const char *filter, uint32_t group);
/** Continue the saved search at a cursor supplied by the member service. */
void mmm_ui_profile_search(Session *s, uint32_t cursor);

typedef enum {
    KT_READY,
    KT_ARTICLE_BOARD,
    KT_FILE_BOARD,
    KT_LIST_START,
    KT_READ_START,
    KT_READ_ID,
    KT_REPLY_ID,
    KT_SEARCH_KIND,
    KT_SEARCH_TEXT,
    KT_NEWS_DATE,
    KT_MAIL_LIST,
    KT_MAIL_TO,
    KT_FILE_TEXT,
    KT_FILE_ID,
    KT_FILE_UPLOAD,
    KT_TELEGRAM_TO,
    KT_TELEGRAM_TEXT,
    KT_DELETE_ID,
    KT_DELETE_CONFIRM,
    KT_MAIL_DELETE_CONFIRM,
    KT_FILE_NEWS
} KtbbsQuestion;

/* Only KTBBS and BIG-Model own this copy of a projected article. */
typedef struct {
    char *body;
    size_t offset;
    uint32_t article, board;
} MmmArticlePage;

void mmm_clear_article_page(Session *s);
void mmm_next_article_page(Session *s);

typedef struct {
    MmmUi shared;
    KtbbsQuestion question;
    MmmBoardAction board_action;
    uint32_t selected_title, mail_id, delete_id;
    MmmTelegramTarget destination;
    uint32_t mail_rows[8];
    unsigned news_at, mail_count, mail_at;
    int reverse, title_mode, find_author, find_active, reply_after_board;
    int mail_advance, upload_protocol, expert;
    char find_text[81];
    unsigned file_board_count;
    char file_boards[VAULT_CHILD_PAGE_ENTRIES][VAULT_CATEGORY_BYTES + 1];
    MmmArticlePage page;
} KtbbsUi;

/** Borrow state only while the KTBBS adapter is active. */
static inline KtbbsUi *ktbbs_state(Session *s) {
    return s->ui_binding.state;
}

static inline const KtbbsUi *ktbbs_view(const Session *s) {
    return s->ui_binding.state;
}

static inline int ktbbs_active(const Session *s) {
    return s->ui_binding.active == session_ui_ktbbs();
}
/** True when no KTBBS-specific question blocks shared input. */
int ktbbs_ready(const Session *);
void ktbbs_line(Session *, char *);
/** True when the single-key reader owns the next byte. */
int ktbbs_keys(const Session *s);
/** Handle one reader key, giving body paging priority over article movement. */
void ktbbs_key(Session *s, unsigned char ch);
/** Consume the borrowed answer. Invalid input leaves the current question active. */
void ktbbs_reader_answer(Session *s, KtbbsQuestion question, const char *line);
/** Resume the active search or list using the last page cursor. */
void ktbbs_continue_index(Session *s);
int ktbbs_prompt(Session *);
void ktbbs_menu(Session *, int);
int ktbbs_editor_line(Session *, char **);
int ktbbs_board_ready(Session *);
/** Reset the Enter selection for a new scan or page. Other dialects have no such cursor. */
void ktbbs_reset_news_cursor(Session *s);
/** Record IDs before rendering the borrowed page or its first title. */
void ktbbs_render_articles(Session *s, const ArticlePage *page, int title_only);
/** Consume search and count results even when the projected page is missing. */
int ktbbs_catalog_result(Session *s, MmmJob job, const OperationPage *page);
void ktbbs_mail_page(Session *, const MailPage *);
void ktbbs_mail_read(Session *, uint32_t);
void ktbbs_remember_file_children(Session *, const VaultQueryChildren *);
void mmm_show_vault_files(Session *, const VaultQueryFiles *);
void ktbbs_help(Session *, const char *);
#endif
