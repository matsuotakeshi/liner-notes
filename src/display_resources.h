#ifndef LINER_DISPLAY_RESOURCES_H
#define LINER_DISPLAY_RESOURCES_H

#include "display_template.h"
#include "locale_tag.h"
#include "display_theme.h"
#include "door_core.h"
#include "article_core.h"
#include "connection_core.h"
#include "vault_types.h"

typedef enum {
    DISPLAY_BANNER, DISPLAY_WELCOME, DISPLAY_SYSTEM_NEWS, DISPLAY_BIRTHDAY,
    DISPLAY_GOODBYE, DISPLAY_SYSINFO, DISPLAY_MAIN_MENU,
    DISPLAY_BOARD_LIST, DISPLAY_BOARD_MENU, DISPLAY_READER_MENU, DISPLAY_MAIL_MENU,
    DISPLAY_FILES_MENU, DISPLAY_CHAT_MENU, DISPLAY_SETTINGS_MENU, DISPLAY_PROFILE_MENU,
    DISPLAY_ADMIN_MENU, DISPLAY_SIGOP_MENU, DISPLAY_GAMES_MENU, DISPLAY_NEWS_MENU,
    DISPLAY_TALK_MENU, DISPLAY_CHAT_PROMPT, DISPLAY_CHAT_EXIT,
    DISPLAY_TALK_SELECT, DISPLAY_TALK_BLOCKED, DISPLAY_TALK_PROMPT, DISPLAY_TALK_OPEN, DISPLAY_TALK_END, DISPLAY_TALK_OUTSIDE_END,
    DISPLAY_EDITOR_HELP, DISPLAY_EDITOR_CONFIRM, DISPLAY_EDITOR_PROMPT,
    DISPLAY_MANAGEMENT_MENU, DISPLAY_SCAN_CONTINUE, DISPLAY_VS_POINTER, DISPLAY_VS_POINTER_DATE,
    DISPLAY_READER_PROMPT, DISPLAY_READ_START_PROMPT, DISPLAY_VS_NEWS_PROMPT, DISPLAY_EDITOR_CONFIRM_PROMPT,
    DISPLAY_EDIT_ARTICLE_HEADER,
    DISPLAY_EDIT_ARTICLE_OWNER,
    DISPLAY_EDIT_ARTICLE_TITLE,
    DISPLAY_WITHDRAW_CONFIRM,
    DISPLAY_EXIT_CONFIRM,
    DISPLAY_DIALOG_NEWS_DATE,
    DISPLAY_DIALOG_AUTHOR,
    DISPLAY_DIALOG_HANDLE,
    DISPLAY_DIALOG_PROFILE,
    DISPLAY_DIALOG_MEMO,
    DISPLAY_DIALOG_EDITOR_MODE,
    DISPLAY_DIALOG_MENU_MODE,
    DISPLAY_DIALOG_PAGE_ROWS,
    DISPLAY_DELETE_CONFIRM,
    DISPLAY_DIALOG_CHAT_ROOM,
    DISPLAY_DIALOG_TELEGRAM_TEXT,
    DISPLAY_DIALOG_MAIL_TO,
    DISPLAY_EDITOR_CANCEL_PROMPT,
    DISPLAY_EDITOR_BODY_PROMPT,
    DISPLAY_EDITOR_TITLE_CONFIRM,
    DISPLAY_NEWS_COMPLETE,
    DISPLAY_DIALOG_NEWS_CONTINUE,
    DISPLAY_READER_MORE,
    DISPLAY_ADMIN_BOARD_DELETE,
    DISPLAY_ADMIN_BOARD_CASCADE,
    DISPLAY_ADMIN_MEMBER_REJECT,
    DISPLAY_ADMIN_APPLICATION_DELETE,
    DISPLAY_ADMIN_MEMBER_DELETE,
    DISPLAY_MEMBER_RETIRE_CONFIRM,
    DISPLAY_KT_ARTICLE_BOARD,
    DISPLAY_KT_FILE_BOARD,
    DISPLAY_KT_LIST_START,
    DISPLAY_KT_READ_START,
    DISPLAY_KT_READ_ID,
    DISPLAY_KT_REPLY_ID,
    DISPLAY_KT_SEARCH_KIND,
    DISPLAY_KT_SEARCH_TEXT,
    DISPLAY_KT_MAIL_LIST,
    DISPLAY_KT_FILE_TEXT,
    DISPLAY_KT_FILE_ID,
    DISPLAY_KT_FILE_UPLOAD,
    DISPLAY_KT_TELEGRAM_TO,
    DISPLAY_KT_DELETE_ID,
    DISPLAY_KT_MAIL_DELETE_CONFIRM,
    DISPLAY_KT_FILE_NEWS,
    DISPLAY_AUTH_PASSWORD_PROMPT,
    DISPLAY_AUTH_PASSWORD_ENTER,
    DISPLAY_AUTH_PASSWORD_CURRENT,
    DISPLAY_AUTH_PASSWORD_NEW,
    DISPLAY_AUTH_PASSWORD_CONFIRM,
    DISPLAY_AUTH_BOARD_PASSWORD,
    DISPLAY_AUTH_FAILED,
    DISPLAY_AUTH_PASSWORD_LENGTH,
    DISPLAY_AUTH_PASSWORD_MISMATCH,
    DISPLAY_AUTH_PASSWORD_UNCHANGED,
    DISPLAY_AUTH_PASSWORD_CHANGE_FAILED,
    DISPLAY_AUTH_PASSWORD_CHANGED,
    DISPLAY_OPERATION_CANCELLED,
    DISPLAY_BOARD_OPTIONS_SAVED,
    DISPLAY_BOARD_PASSWORD_SAVED,
    DISPLAY_BOARD_INFO_SAVED,
    DISPLAY_BOARD_DELETED,
    DISPLAY_BOARD_TREE_DELETED,
    DISPLAY_AUTH_APPLICATION_CONFIRM,
    DISPLAY_AUTH_APPLICATION_REVIEW,
    DISPLAY_FILE_BATCH_MENU, DISPLAY_GAME_ROW, DISPLAY_GAME_EMPTY,
    DISPLAY_GAME_PROMPT, DISPLAY_ARTICLE_INDEX_MENU,
    DISPLAY_BOARD_LIST_HEADING, DISPLAY_BOARD_LIST_ROW, DISPLAY_BOARD_LIST_FOOTER,
    DISPLAY_ARTICLE_LIST_HEADING, DISPLAY_ARTICLE_LIST_ROW, DISPLAY_ARTICLE_LIST_FOOTER,
    DISPLAY_TREE_HEADING, DISPLAY_TREE_ROW, DISPLAY_TREE_FOOTER,
    DISPLAY_SCAN_HEADING, DISPLAY_SCAN_ROW, DISPLAY_SCAN_FOOTER,
    DISPLAY_APPEND_HEADING, DISPLAY_APPEND_END, DISPLAY_APPEND_PROMPT,
    DISPLAY_MAIL_LIST_HEADING, DISPLAY_MAIL_LIST_ROW, DISPLAY_MAIL_MESSAGE_HEADING,
    DISPLAY_MAIL_FILES_HEADING, DISPLAY_MAIL_FILES_ROW, DISPLAY_MAIL_FILES_FOOTER,
    DISPLAY_FILES_HEADING, DISPLAY_FILES_ROW, DISPLAY_FILES_FOOTER,
    DISPLAY_DIRECTORIES_HEADING, DISPLAY_DIRECTORIES_ROW, DISPLAY_DIRECTORIES_FOOTER,
    DISPLAY_READER_HEADING, DISPLAY_READER_END,
    DISPLAY_MAIL_LIST_FOOTER, DISPLAY_MAIL_MESSAGE_ATTACHMENT, DISPLAY_MAIL_MESSAGE_END, DISPLAY_FILE_DETAIL,
    DISPLAY_MAIL_SCAN_END,
    DISPLAY_VAULT_BOARDS_HEADING, DISPLAY_VAULT_BOARDS_ROW, DISPLAY_VAULT_BOARDS_FOOTER,
    DISPLAY_VAULT_CATEGORIES_HEADING, DISPLAY_VAULT_CATEGORIES_ROW, DISPLAY_VAULT_CATEGORIES_FOOTER,
    DISPLAY_VAULT_AUDIT_HEADING, DISPLAY_VAULT_AUDIT_ROW, DISPLAY_VAULT_AUDIT_FOOTER,
    DISPLAY_PEERS_HEADING, DISPLAY_PEER_ROW, DISPLAY_PEERS_FOOTER,
    DISPLAY_ONLINE_HEADING, DISPLAY_ONLINE_ROW, DISPLAY_ONLINE_END,
    DISPLAY_TELEGRAM_MENU, DISPLAY_CHAT_ROOM_MENU,
    DISPLAY_ADMIN_CONNECTIONS_HEADING, DISPLAY_ADMIN_CONNECTION_ROW, DISPLAY_ADMIN_CONNECTIONS_FOOTER,
    DISPLAY_FILE_ACTION, DISPLAY_FILE_DESCRIPTION, DISPLAY_FILE_DELETE,
    DISPLAY_BATCH_FILE_ID, DISPLAY_BATCH_MATCH, DISPLAY_BATCH_CLEAR, DISPLAY_BATCH_COPY,
    DISPLAY_FILE_BOARD_GUIDE_EDIT,
    DISPLAY_HELP_ADMIN_CONNECTIONS, DISPLAY_HELP_ADMIN_FILES,
    DISPLAY_HELP_ADMIN_MEMBERS, DISPLAY_HELP_ADMIN_BOARDS, DISPLAY_HELP_ADMIN_STORAGE, DISPLAY_HELP_SIGOP,
    DISPLAY_WANI_TRAVERSAL_HELP, DISPLAY_WANI_TOPIC_HELP, DISPLAY_WANI_TOPIC_HEADING,
    DISPLAY_WANI_TOPIC_ROW, DISPLAY_WANI_TOPIC_MORE, DISPLAY_WANI_TOPIC_EMPTY,
    DISPLAY_WANI_TOPIC_POSTED, DISPLAY_WANI_TOPIC_DELETED,
    DISPLAY_WANI_TOPIC_TEXT, DISPLAY_WANI_TOPIC_NUMBER,
    DISPLAY_VS_NEWS_MENU, DISPLAY_VS_NEWS_ORDER,
    DISPLAY_DISCONNECT_CONFIRM, DISPLAY_SHUTDOWN_CONFIRM, DISPLAY_ADMIN_CONTROL_RESULT,
    DISPLAY_VAULT_PROMPT, DISPLAY_VAULT_DATE, DISPLAY_VAULT_DOWNLOAD, DISPLAY_VAULT_UPLOAD,
    DISPLAY_TRANSFER_PROTOCOL, DISPLAY_TRANSFER_FILENAME, DISPLAY_TRANSFER_SIZE,
    DISPLAY_TRANSFER_READY, DISPLAY_TRANSFER_ZMODEM_READY,
    DISPLAY_TRANSFER_BATCH_SEND_READY, DISPLAY_TRANSFER_BATCH_RECEIVE_READY,
    DISPLAY_VAULT_SETTINGS, DISPLAY_VAULT_OPTIONS, DISPLAY_VAULT_UPDATED,
    DISPLAY_VAULT_PASSWORD, DISPLAY_VAULT_NEW_PASSWORD,
    DISPLAY_BATCH_STATUS, DISPLAY_BATCH_STATUS_ROW,
    DISPLAY_TRANSFER_PROGRESS,
    DISPLAY_TRANSFER_RECEIVED,
    DISPLAY_TRANSFER_SENT,
    DISPLAY_TRANSFER_BATCH_SENT,
    DISPLAY_TRANSFER_BATCH_UPLOADED,
    DISPLAY_TRANSFER_MAIL_UPLOAD,
    DISPLAY_TRANSFER_MAIL_BATCH,
    DISPLAY_TRANSFER_COMPLETE,
    DISPLAY_TRANSFER_PROTOCOL_OK,
    DISPLAY_TRANSFER_PROTOCOL_FAILED,
    DISPLAY_TRANSFER_FAILED,
    DISPLAY_TRANSFER_RECOVERY,
    DISPLAY_TRANSFER_RESUME_NO_PENDING,
    DISPLAY_TRANSFER_RESUME_MISMATCH,
    DISPLAY_TRANSFER_RESUME_RECEIVER,
    DISPLAY_TRANSFER_TIMEOUT,
    DISPLAY_TRANSFER_PERSONAL_READY,
    DISPLAY_TRANSFER_PERSONAL_SIZE, DISPLAY_TRANSFER_PERSONAL_PROTOCOL, DISPLAY_TRANSFER_NO_ATTACHMENTS,
    DISPLAY_TRANSFER_PERSONAL_RECEIVED,
    DISPLAY_TRANSFER_PERSONAL_FAILED,
    DISPLAY_TRANSFER_UNAVAILABLE,
    DISPLAY_TRANSFER_RESUME_PROTOCOL,
    DISPLAY_TRANSFER_SINGLE_ONLY,
    DISPLAY_TRANSFER_BATCH_ERROR,
    DISPLAY_TRANSFER_BATCH_COMPLETE,
    DISPLAY_HELP_INDEX,
    DISPLAY_LANGUAGE_CHANGED, DISPLAY_LANGUAGE_ERROR, DISPLAY_LANGUAGE_LIST,
    DISPLAY_LANGUAGE_SAVED, DISPLAY_LANGUAGE_SAVE_ERROR, DISPLAY_LANGUAGE_LOGIN,
    DISPLAY_THEME_SELECTED, DISPLAY_THEME_LIST, DISPLAY_THEME_ERROR,
    DISPLAY_THEME_SAVED, DISPLAY_THEME_RESET, DISPLAY_THEME_SAVE_ERROR,
    DISPLAY_ERROR_COMMAND, DISPLAY_ERROR_LOGIN, DISPLAY_ERROR_ADMIN, DISPLAY_ERROR_FEATURE,
    DISPLAY_SCREEN_COUNT
} DisplayScreen;

enum { DISPLAY_LANGUAGE_SIZE=LOCALE_TAG_SIZE, DISPLAY_LANGUAGE_MAX=32 };
typedef struct DisplayResources DisplayResources;
int display_theme_parse(const char *name,DisplayTheme *);
const char *display_theme_name(DisplayTheme theme);

/* Only presentation fields derived from an authorized Core page. All pointers
 * are borrowed until rendering completes. */
typedef struct {
    const ArticleBoardRow *board;
    const ArticleSummary *article;
    const char *author, *date, *group, *indent;
    const char *title, *number_text, *clock, *full_author;
    const char *recipient, *description, *category, *protocol, *sha256;
    const char *action_label, *before, *after;
    uint32_t id, size, parent, file_count;
    uint64_t downloads;
    unsigned number, replies, depth;
    int unread, own, truncated, append, active, ascii;
    int writable, category_changed, protocol_changed, transfer_done, copy_done;
} DisplayListRow;

typedef struct {
    uint32_t parent, next;
    const char *column_padding, *sender_padding, *path, *query;
    unsigned unread_count;
    int mail_sent, search, scoped, news;
    unsigned scan_position, scan_total;
    int map, unread_only, titles_only, flat, continuation, show_footer;
    int compact, details, scan, scan_all, scan_subtree;
} DisplayListView;

typedef struct {
    const char *title;
    int children, more, parent, flat, body, pages, touring, related, all_boards;
    int news_start, news_response, news_previous, news_base;
    uint32_t scope_board;
} DisplayReadingView;

/* Public display fields from Chat Core's presence snapshot or listing event. */
typedef struct {
    unsigned long connection;
    unsigned number;
    const char *login, *name, *memo;
    int accepts_telegram, in_chat;
} DisplayPeerView;

typedef struct {
    const char *protocol;
    unsigned number,percent;
    uint64_t bytes,total;
} DisplayTransferView;

/* Presentation state supplied only by the adapter displaying the screen. */
typedef struct {
    const char *file_path;
    const DoorSummary *door;
    DisplayReadingView reading;
    DisplayListView list;
    const DisplayListRow *row;
    const DisplayPeerView *peer;
    const ConnectionSummary *admin_connection;
    const VaultBoard *vault_board;
    const DisplayTransferView *transfer;
    const char *language_list,*saved_language;
    uint32_t admin_target;
    char admin_action;
    int vault_board_extended;
    size_t row_count;
    int mail_reading, mail_sent, peer_choices;
    unsigned long talk_target;
    int editor_draft, editor_import, editor_attachments;
} DisplayMenuView;

typedef struct {
    const char *ui, *language, *user;
    unsigned long connection;
    int member, admin, sigop, mail, chat, vault, binary_transfer;
    DisplayMenuView menu;
    DisplayTheme theme;
    DisplayCapabilities caps;
} DisplayContext;

/* Read both trees into a new catalog. Existing catalogs remain usable on error.
 * Only known UI/language/screen combinations are read. NULL means no tree. */
int display_resources_load(DisplayResources **,const char *standard,const char *local,
                           const char *const *uis,size_t ui_count);
void display_resources_free(DisplayResources *);
/* Normalize an explicitly selectable tag. Japanese and English are always supported. */
int display_language_tag(const char *,char [DISPLAY_LANGUAGE_SIZE]);
int display_language_select(const DisplayResources *,const char *,char [DISPLAY_LANGUAGE_SIZE]);
size_t display_language_list(const DisplayResources *,const char *[DISPLAY_LANGUAGE_MAX]);

/* Return 1 for a complete render, 0 if the chosen resource is absent or cannot
 * be rendered. Callers can then use their existing in-program/legacy display. */
int display_resources_render(const DisplayResources *,DisplayScreen,const DisplayContext *,
                             char *,size_t);

#endif
