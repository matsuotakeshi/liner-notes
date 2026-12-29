#ifndef LINER_SESSION_DISPLAY_H
#define LINER_SESSION_DISPLAY_H

#include "session_ui.h"
#include "terminal_encoding.h"
#include "ui.h"
#include "display_resources.h"

/* Configure once from Runtime before the event loop. */
int session_display_configure(const SessionUiConfig *, const char *, const char *);
void session_display_configure_stock(const char *program, int ansi);
int session_display_prefer_panel(const Session *, DisplayScreen menu, DisplayScreen panel);
int session_display_activity_page(Session *, const OperationPage *);
int session_display_emit(Session *, DisplayScreen);
void session_display_station(Session *, DisplayScreen, const char *legacy);
/** Show banner then welcome using optional site overrides. The adapter controls news. */
void session_display_welcome(Session *s, const char *banner, const char *welcome);
int session_display_rtbbs_reply(void *, MessageId, const UiReplyData *, char *, size_t);
void session_display_unavailable(Session *);
/** Render one borrowed field name. Review and line protocol prompts stay with the adapter. */
void session_display_application_field(Session *s, const char *field);
void session_display_registration(Session *, const RegistrationReceipt *);
void session_display_wrapped_menu(Session *, DisplayScreen, const DisplayMenuView *);
void session_display_menu_or_notice(Session *, DisplayScreen, const DisplayMenuView *);
/**
 * @brief Emit the active UI's version notice using the current display policy.
 * @param[in,out] s Active terminal session. The caller retains control of the prompt.
 */
void session_display_version(Session *s);
typedef enum { SCAN_ROWS_MENU, SCAN_ROWS_WRAPPED } ScanRowPolicy;
/**
 * @brief Render board IDs and titles in the supplied order, without moving the scan cursor.
 * @param[in,out] s Active terminal session.
 * @param[in] screen Row template selected by the adapter.
 * Only DISPLAY_PERSONAL_SCAN_ROW also receives the ordinal, label and scan mode.
 * @param[in] list Borrowed, authorized scan list with at most MMM_SCAN_MAX entries.
 * @param[in] policy Use ordinary menu suppression or wrap each row to terminal width.
 * An empty list emits nothing. The caller owns headings, empty notices and continuation.
 */
void session_display_scan_rows(Session *s, DisplayScreen screen, const MmmScanList *list,
                               ScanRowPolicy policy);
typedef enum { TOPIC_REQUIRE_ROWS, TOPIC_NOTICE_PER_ROW } TopicRowPolicy;
/** Display copied TOPIC entries in order. Required rows stop at the first
 * render failure and return zero. Per-row notices follow normal menu suppression
 * and continue on failure. Neither policy moves the member's read position. */
int session_display_topic_rows(Session *s, const ConferenceReply *page, DisplayScreen screen,
                               TopicRowPolicy policy);
int session_display_emit_menu(Session *, DisplayScreen, const DisplayMenuView *);
int session_display_emit_doors(Session *, const DoorListing *, int with_heading);
/* Optional per-row destination numbers. Zero leaves a visible row unnumbered. */
int session_display_emit_peers(Session *, const ChatPresenceRow *, size_t count,
                               const unsigned *numbers);
int session_display_emit_admin_connections(Session *, const ConnectionSummary *, size_t count);
void session_rtbbs_simple_notice(Session *, DisplayScreen, MessageId);
int session_display_announcement(const Session *, MessageId, uint32_t, const char *, char *,
                                 size_t);
int session_display_render_chat_event(Session *, const ChatEvent *, char *, size_t);
int session_display_render_charset_notice(const Session *, DisplayScreen, const char *codec, char *,
                                          size_t);
int session_display_terminal_notice(const Session *, SessionNotice, unsigned, uint64_t, uint64_t,
                                    char *, size_t);
int session_display_runtime_notice(const Session *, SessionNotice, char *, size_t);
int session_display_emit_transfer(Session *, DisplayScreen, const DisplayTransferView *);
int session_display_transfer_progress(const Session *, unsigned percent, uint64_t bytes,
                                      uint64_t total, char *, size_t);
/** Select a start notice for an accepted request. No transfer state changes.
 * Classic prompts include vault batch resume. The MMM family has separate
 * prompts for personal files, even when a non-ZMODEM protocol is selected. */
typedef enum { TRANSFER_PROMPTS_CLASSIC, TRANSFER_PROMPTS_MMM } TransferPromptSet;
DisplayScreen session_display_transfer_ready(TransferPromptSet prompts, int mode,
                                             unsigned protocol);
typedef struct {
    DisplayScreen screen;
    char text[1024];
} TransferStartNotice;

/**
 * @brief Prepare the notice while the connection still accepts terminal rendering.
 * @param s Borrowed session before the switch to binary I/O.
 * @param prompts UI family selecting the start notice.
 * @param[out] notice Caller-owned storage. The selected screen is always available.
 * @return 1 if text is ready to queue, 0 if the UI must use its fallback.
 */
int session_display_prepare_transfer(const Session *s, TransferPromptSet prompts,
                                     TransferStartNotice *notice);
DisplayScreen session_display_transfer_error(int recovery);

enum { DISPLAY_LIST_MAX = 8, DISPLAY_DIRECTORY_MAX = 15 };
typedef enum {
    DISPLAY_BOARD_ROWS,
    DISPLAY_ARTICLE_ROWS,
    DISPLAY_TREE_ROWS,
    DISPLAY_SCAN_ROWS,
    DISPLAY_MAIL_ROWS,
    DISPLAY_ATTACHMENT_ROWS,
    DISPLAY_FILE_ROWS,
    DISPLAY_DIRECTORY_ROWS,
    DISPLAY_VAULT_BOARD_ROWS,
    DISPLAY_VAULT_CATEGORY_ROWS,
    DISPLAY_VAULT_EVENT_ROWS,
    DISPLAY_BOARD_ACCESS_ROWS,
    DISPLAY_BOARD_HISTORY_ROWS,
    DISPLAY_ACTIVITY_LOG_ROWS,
    DISPLAY_ACTIVITY_TABLE_ROWS,
    DISPLAY_DOWNLOAD_HISTORY_ROWS,
    DISPLAY_DOWNLOAD_STATS_ROWS,
    DISPLAY_MEMBER_ROWS,
    DISPLAY_AUDIT_ROWS
} DisplayListKind;
int session_display_render_list(Session *, DisplayListKind, DisplayListView, const DisplayListRow *,
                                size_t, int ansi, char *, size_t);
int session_display_emit_list(Session *, DisplayListKind, DisplayListView, const DisplayListRow *,
                              size_t);
/** Render plain summaries without numbering or selecting them. The caller
 * supplies paging hints. Title-only views omit the separate author field. */
void session_display_article_page(Session *, const ArticlePage *, DisplayListView);
int session_display_emit_boards(Session *, const ArticleBoardsPage *, uint32_t parent, int map);
int session_display_render_menu(Session *, DisplayScreen, const DisplayMenuView *, int ansi, char *,
                                size_t);
/** Render a borrowed mailbox or attachment page, including its continuation.
 * The caller selects the folder, search context, footer and paging policy. */
int session_display_render_mail_list(Session *s, const OperationPage *page, DisplayListView view,
                                     int ansi, char *text, size_t capacity);
/** Render borrowed child rows now. The page supplies the continuation.
 * Callers choose the path, final footer and one-based numbering. */
int session_display_emit_vault_children(Session *s, const VaultQueryChildren *page,
                                        DisplayListView view, int numbered);
/* Borrow the authorized file page for this render only. The caller keeps
 * the search context and decides when to advance its own cursor. */
int session_display_render_vault_files(Session *s, const VaultQueryFiles *page,
                                       DisplayListView view, int ansi, char *text, size_t capacity);
int session_display_vault_detail(Session *, const VaultQueryDetail *, int ansi, char *, size_t);
int session_display_render(Session *, DisplayScreen, int ansi, char *, size_t);
int session_display_label(const Session *, DisplayScreen, char *, size_t);
int session_display_render_help(Session *, DisplayScreen, int have_legacy, int explicit_legacy,
                                int ansi, char *, size_t);
int session_display_default_language(const char *, Language *, int allow_fallback);
void session_display_init_language(Session *);
void session_display_init_theme(Session *);
void session_display_restore_theme(Session *, DisplayTheme);
int session_display_default_theme(const char *);
/* Only the upper and lower spellings of setting actions are reserved.
 * Each setting decides which actions it supports. */
typedef enum { SETTING_VALUE, SETTING_LIST, SETTING_SAVE, SETTING_RESET } DisplaySettingAction;
DisplaySettingAction session_display_action(const char *value);
/** Return 1 for a queued save. On immediate failure, emit the notice and
 * return 0 so the caller can restore the prompt in the active encoding. */
int session_display_charset_save(Session *, TerminalEncoding target, const DisplayMenuView *);
int session_display_theme_command(Session *, const char *);
int session_display_choose_language(Session *, const char *, Language *);
const char *session_display_language(const Session *, Language);
void session_display_language_list(Session *);
typedef enum {
    LANGUAGE_HANDLED,
    LANGUAGE_SELECTED,
    LANGUAGE_INVALID
} LanguageCommandResult;
/** NULL reports the current language. Empty text is an explicit argument.
 * LIST and SAVE handle their own output, including errors and queued saves.
 * Other results leave the selection notice and prompt to the caller. */
LanguageCommandResult session_display_language_command(Session *, const char *, Language *);
void session_display_restore_language(Session *, const char *, Language *);

#endif
