#ifndef OPERATION_H
#define OPERATION_H
#include <stdint.h>
#include "app_limits.h"
#include "registration_receipt.h"
#include <stddef.h>
#include "chat_preferences.h"
#include "operation_pages.h"
#include "locale_tag.h"
#include "display_theme.h"
#include "terminal_encoding.h"
#define BOARD_MEMBER_LIFECYCLE '{'
#define BOARD_MAIL_TRANSFER '='
enum { BOARD_BINARY_VAULT, BOARD_BINARY_MAIL, BOARD_BINARY_PERSONAL };
#define BOARD_LINK '\x1e'
/* Internal only: signed SSH key proof verified by the transport, never decoded from text. */
#define BOARD_SSH_KEY '\x1d'
#define BOARD_NOTE_VIEW '\x1c'
#define BOARD_CONFERENCE '\x1b'
#define BOARD_SAVE_CHARSET '\x15'
#define BOARD_PREFERENCES 'V'
/* Legacy preference selectors in OperationRequest.number. The action field
 * remains independent, including for Web updates. */
enum {
    BOARD_PREF_QUERY = 0,
    BOARD_PREF_SAVE = 1,
    BOARD_PREF_LOAD = 2,
    BOARD_PREF_UI_QUERY = 3,
    BOARD_PREF_UI_SAVE = 4,
    BOARD_PREF_LANGUAGE_SAVE = 5,
    BOARD_PREF_SAVE_THEME = 6
};
/* OperationRequest.action for 'Z'. Profile field selectors from LOCATION through
 * CONTACT are consecutive. Keep the request numbers independent of UI command order. */
enum {
    EXTRA_WITHDRAW = 1,
    EXTRA_RETITLE = 2,
    EXTRA_FIND = 3,
    EXTRA_SCAN = 4,
    EXTRA_DIRECT = 5,
    EXTRA_BOARD_INFO = 6,
    EXTRA_PROFILE = 7,
    EXTRA_HANDLE = 8,
    EXTRA_BIO = 9,
    EXTRA_PROFILES = 10,
    EXTRA_NEWS = 11,
    EXTRA_LOCATION = 12,
    EXTRA_OCCUPATION = 13,
    EXTRA_INTERESTS = 14,
    EXTRA_WEBSITE = 15,
    EXTRA_CONTACT = 16,
    EXTRA_AUTHOR_PROFILE = 17
};
/* EXTRA_PROFILES scope is independent of the maximum assignable group number. */
enum { PROFILE_GROUP_SCOPE = 100 };
#define BOARD_TITLE 80
#include "content_limits.h"
#include "mail_attachments.h"
#define BOARD_BODY CONTENT_BODY
#define BOARD_REPLY (CONTENT_BODY + 8192)
typedef struct {
    unsigned long session, chat_target;
    uint64_t chat_generation;
    int slot;
    char op;
    int ssh_auth_request;
    TerminalEncoding charset;
    DisplayTheme display_theme;
    int notes_unread, action, scope, zcontrol, descending;
    int structured, append_signature;
    uint64_t since, until;
    uint32_t number;
    uint32_t cursor;
    unsigned ui_aux;
    uint32_t audit_article, audit_actor, mail_revision, mail_attachment;
    MailAttachments mail_attachments;
    uint32_t user;
    uint32_t user_epoch;
    uint32_t board_grants[1025], vault_grants[1025];
    uint32_t board;
    uint32_t
        role_board; /* With temporary traversal targets, report SIGOP for the selected board. */
    char username[33], password[129], new_password[129];
    char link_origin[65], link_article[65];
    char title[BOARD_TITLE + 1], body[BOARD_BODY + 1];
    MmmScanTargets mmm_scanlist;
    ConferenceRequest conference;
} OperationRequest;
typedef OperationRequest BoardRequest;
/* Operation effects are produced beside domain results, never decoded from text.
 * text remains the legacy display payload. Zero feedback means no successful effect. */
typedef struct {
    uint32_t downloaded_file;
    int failed, preferences_saved, checkpoint_saved, seen, ui_profile_saved, display_language_reply,
        charset_reply, display_theme_reply;
    DoorRequestError door_error;
    char article_access;
    uint32_t article_access_id;
    int audit_failed;
    DownloadOutcome download_report_error;
    int page_found;
    uint32_t page_next;
    int file_detail, file_board_info, file_menu, file_unlocked, file_copied;
    uint32_t copied_source, copied_destination;
    MemberRole reported_role;
    int changed_file_action;
    uint32_t changed_file_id;
    int batch_match, mail_batch, file_children, file_guide, file_updated, file_board_updated;
    int connection_control;
    uint32_t grant_board, grant_revision;
    unsigned count;
    uint32_t ids[BATCH_CAPACITY];
    unsigned child_count;
    uint32_t child_next;
    char children[VAULT_CHILD_SLOTS][VAULT_CATEGORY_BYTES + 1];
} OperationFeedback;
typedef OperationFeedback BoardFeedback;

/**
 * @brief Record pagination for a successful listing, including its final page.
 * @param feedback Borrowed operation effects. Preserve all unrelated fields.
 * @param next Continuation supplied by the producer. Zero ends the listing.
 */
static inline void operation_record_page(OperationFeedback *feedback, uint32_t next) {
    feedback->page_found = 1;
    feedback->page_next = next;
}

typedef struct {
    int kind, state; /* 1=article, 2=mail; article state uses ArticleViewState */
    uint32_t id, parent, board, sender, recipient, root;
    uint64_t at;
    size_t size;
    char author[33], recipient_name[33], title[81];
    unsigned file_count;
    MailFileInfo files[MAIL_ATTACH_MAX];
} OperationContent;
typedef OperationContent BoardContent;
/* content metadata describes the authorized payload in draft_body. */
typedef enum {
    MEMBER_DISPLAY_NONE,
    MEMBER_DISPLAY_RIGHTS,
    MEMBER_DISPLAY_APPLICATIONS,
    MEMBER_DISPLAY_SUSPENDED,
    MEMBER_DISPLAY_RESUMED,
    MEMBER_DISPLAY_REMOVED
} MemberDisplayResult;
typedef enum {
    SETTING_DISPLAY_NONE,
    SETTING_DISPLAY_APPLICATION,
    SETTING_DISPLAY_MEMBER_PROFILE,
    SETTING_DISPLAY_BOARD,
    SETTING_DISPLAY_SIGOP,
    SETTING_DISPLAY_SIGOP_GROUP,
    SETTING_DISPLAY_BOARD_GROUP
} SettingDisplayKind;
typedef struct {
    SettingDisplayKind kind;
    uint32_t target, related;
} SettingDisplayResult;
typedef struct {
    char ui_profile[32], display_language[LOCALE_TAG_SIZE];
    TerminalEncoding saved_charset;
    DisplayTheme saved_theme;
    int structured;
    OperationPage page;
    BoardContent content;
    BoardFeedback feedback;
    RegistrationReceipt registration;
    MemberDisplayResult member_display;
    MemberRights member_rights;
    unsigned member_removal;
    MailOutcome mail_outcome;
    uint32_t mail_deleted;
    int mail_detached;
    SettingDisplayResult setting_display;
    uint64_t since, until, previous_login;
    MailAttachments mail_attachments;
    unsigned long session;
    int slot;
    uint32_t selected, board;
    int auth, editing, ssh_auth_request;
    uint32_t user_epoch, account_user, account_epoch;
    unsigned long chat_target;
    uint64_t chat_generation;
    int zcontrol;
    int service_action;
    /* Only an authorized history action publishes this request to the runtime. */
    ActivityLogRequest userlog_request;
    uint32_t service_number, service_next;
    char service_text[513];
    int mail_notify_deny;
    uint32_t mail_notify_user, mail_notify_revision;
    int mail_action;
    uint32_t mail_id, mail_to, mail_parent, mail_next, mail_notice, mail_revision,
        mail_draft_notice, mail_delivery, mail_attachment;
    uint32_t account_user2, account_epoch2;
    uint32_t board_grant, board_revision;
    int board_refresh, access_refresh, sigop, board_has_children;
    int chat_admin;
    int chat_action;
    uint32_t chat_user, chat_kick_user;
    unsigned chat_kick_count;
    ChatPreferences chat_preferences;
    char chat_name[81], chat_login[33];
    int birthday;
    int revoked, password_changed, preferences, language, pager;
    int menu_mode;
    int all_accounts_changed;
    int member_level;
    unsigned ui_aux;
    int editor_preference;
    unsigned columns, rows;
    int direct, sequence, deferred, binary_enter;
    unsigned binary_size;
    uint32_t sequence_next;
    int draft_loaded;
    uint32_t saved_draft_notice, unread_articles_notice, unread_boards_notice;
    uint32_t draft_revision, draft_parent;
    char draft_title[81], draft_body[CONTENT_BODY + 1];
    char text[BOARD_REPLY];
} OperationResult;
typedef OperationResult BoardResult;
#endif
