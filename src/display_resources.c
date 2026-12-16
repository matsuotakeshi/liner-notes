#define _POSIX_C_SOURCE 200809L
#include "display_resources.h"
#include "terminal_pager.h"
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "net_cock_input.h"
static const struct {
    NetCommand command;
    const char *name;
} net_number_fields[] = {
    {NC_UREAD, "NET_UREAD"},   {NC_BREAD, "NET_BREAD"},   {NC_MREAD, "NET_MREAD"},
    {NC_MODE, "NET_MODE"},     {NC_ADMIN, "NET_ADMIN"},   {NC_CHAT, "NET_CHAT"},
    {NC_JOIN, "NET_JOIN"},     {NC_REPORT, "NET_REPORT"}, {NC_OFF, "NET_OFF"},
    {NC_UWRITE, "NET_UWRITE"}, {NC_IDLIST, "NET_IDLIST"}, {NC_USTAT, "NET_USTAT"},
    {NC_PASS, "NET_PASS"},     {NC_BWRITE, "NET_BWRITE"}, {NC_BATCH, "NET_BATCH"},
    {NC_BSET, "NET_BSET"},     {NC_RALL, "NET_RALL"},     {NC_RNALL, "NET_RNALL"},
    {NC_PMOVE, "NET_PMOVE"},   {NC_EXCOM, "NET_EXCOM"},   {NC_MWRITE, "NET_MWRITE"},
    {NC_MCHECK, "NET_MCHECK"}, {NC_MBSET, "NET_MBSET"},   {NC_LLIST, "NET_LLIST"},
    {NC_TSET, "NET_TSET"},     {NC_CSET, "NET_CSET"},     {NC_ACCESS, "NET_ACCESS"},
    {NC_NEWMEM, "NET_NEWMEM"},
};
enum {
    NET_FIELD_START = 251,
    FIELD_COUNT = NET_FIELD_START + sizeof(net_number_fields) / sizeof(net_number_fields[0]),
    MAX_UIS = 16,
    MAX_CATALOG_BYTES = 1024 * 1024
};

typedef struct {
    char *source;
    size_t length;
} DisplayResource;

typedef struct {
    char code[DISPLAY_LANGUAGE_SIZE];
    int selectable;
} DisplayLanguage;

struct DisplayResources {
    DisplayPalette palettes[DISPLAY_THEME_COUNT];
    size_t ui_count, bytes, language_count;
    const char *uis[MAX_UIS];
    DisplayLanguage languages[DISPLAY_LANGUAGE_MAX];
    DisplayResource *site;
};

static const char *const files[DISPLAY_SCREEN_COUNT] = {
    [DISPLAY_UI_HINT] = "menus/ui-hint.txt",
    [DISPLAY_UI_CHOICES_HEADER] = "menus/ui-selection.txt",
    [DISPLAY_UI_CHOICE_ROW] = "lists/ui-choice.txt",
    [DISPLAY_UI_CHOICE_GUIDE] = "menus/ui-choice-guide.txt",
    [DISPLAY_LN_HINT] = "menus/ln-hint.txt",
    [DISPLAY_LN_GENERAL] = "menus/ln-services.txt",
    [DISPLAY_LN_MAIL] = "menus/ln-mail.txt",
    [DISPLAY_LN_VAULT] = "menus/ln-files.txt",
    [DISPLAY_REGISTER_ID_PROMPT] = "menus/register-id-prompt.txt",
    [DISPLAY_TELEGRAM_PROMPT] = "menus/telegram-prompt.txt",
    [DISPLAY_REGISTRATION_HINT] = "menus/registration-hint.txt",
    [DISPLAY_UI_HELP_DETAILS] = "help/ui-commands.txt",
    [DISPLAY_PROTOCOL_PROMPT] = "menus/protocol-prompt.txt",
    [DISPLAY_FILE_ID_PROMPT] = "menus/file-id-prompt.txt",
    [DISPLAY_PROTOCOL_CHOICES] = "menus/protocol-choices.txt",
    [DISPLAY_XMODEM_UPLOAD_HINT] = "menus/xmodem-upload-hint.txt",
    [DISPLAY_SHARED_LOGIN_PROMPT] = "prompts/login.txt",
    [DISPLAY_REGISTER_FIELD] = "prompts/registration-field.txt",
    [DISPLAY_REGISTER_REVIEW] = "prompts/registration-review.txt",
    [DISPLAY_SHARED_ID] = "prompts/id.txt",
    [DISPLAY_SHARED_BOARD_PASSWORD] = "prompts/board-password.txt",
    [DISPLAY_SHARED_FILE_PASSWORD] = "prompts/file-password.txt",
    [DISPLAY_SHARED_TITLE] = "prompts/title.txt",
    [DISPLAY_SHARED_BODY] = "prompts/body.txt",
    [DISPLAY_SHARED_EDITOR] = "prompts/editor.txt",
    [DISPLAY_SHARED_NOTE] = "prompts/note.txt",
    [DISPLAY_SHARED_RESPONSE] = "prompts/response.txt",
    [DISPLAY_SHARED_FIND] = "prompts/find.txt",
    [DISPLAY_SHARED_TOPICS] = "prompts/topics.txt",
    [DISPLAY_SHARED_MAIN] = "prompts/main.txt",
    [DISPLAY_SHARED_BOARDS] = "prompts/boards.txt",
    [DISPLAY_SHARED_INDEX] = "prompts/index.txt",
    [DISPLAY_SHARED_READ] = "prompts/read.txt",
    [DISPLAY_SHARED_MAIL] = "prompts/mail.txt",
    [DISPLAY_SHARED_FILES] = "prompts/files.txt",
    [DISPLAY_SHARED_CHAT] = "prompts/chat.txt",
    [DISPLAY_SHARED_SETTINGS] = "prompts/settings.txt",
    [DISPLAY_SHARED_GAMES] = "prompts/games.txt",
    [DISPLAY_SHARED_NEWS] = "prompts/news.txt",
    [DISPLAY_SHARED_MANAGE] = "prompts/manage.txt",
    [DISPLAY_GATHER_PROMPT] = "menus/gather-prompt.txt",
    [DISPLAY_GATHER_MORE] = "menus/gather-more.txt",
    [DISPLAY_PANEL_MAIL] = "panels/mail.txt",
    [DISPLAY_PANEL_MAIL_COMPACT] = "panels/mail-compact.txt",
    [DISPLAY_PANEL_FILES] = "panels/files.txt",
    [DISPLAY_PANEL_FILES_COMPACT] = "panels/files-compact.txt",
    [DISPLAY_PANEL_BOARDS] = "panels/boards.txt",
    [DISPLAY_PANEL_BOARD] = "panels/board.txt",
    [DISPLAY_PANEL_SETTINGS] = "panels/settings.txt",
    [DISPLAY_PANEL_CHAT] = "panels/chat.txt",
    [DISPLAY_PANEL_GAMES] = "panels/games.txt",
    [DISPLAY_PANEL_EDITOR] = "panels/editor.txt",
    [DISPLAY_PANEL_LN_MAIL] = "panels/ln-mail.txt",
    [DISPLAY_PANEL_LN_FILES] = "panels/ln-files.txt",
    [DISPLAY_PANEL_LN_MAIN] = "panels/ln-main.txt",
    [DISPLAY_PANEL_MANAGEMENT] = "panels/management.txt",
    [DISPLAY_MMM_SELECTOR_KEY] = "panels/selector-key.txt",
    [DISPLAY_RTBBS_HELP_UNKNOWN] = "help/unknown.txt",
    [DISPLAY_PANEL_SELECTOR] = "panels/selector.txt",
    [DISPLAY_PANEL_MAIN] = "panels/main.txt",
    [DISPLAY_MMM_SETTINGS_HELP] = "help/settings-commands.txt",
    [DISPLAY_PANEL_KT_MAIN] = "panels/kt-main.txt",
    [DISPLAY_PANEL_KT_BOARD] = "panels/kt-board.txt",
    [DISPLAY_PANEL_KT_FILE] = "panels/kt-file.txt",
    [DISPLAY_PANEL_KT_CHAT] = "panels/kt-chat.txt",
    [DISPLAY_PANEL_BIG_MAIN] = "panels/big-main.txt",
    [DISPLAY_PANEL_BIG_SETTINGS] = "panels/big-settings.txt",
    [DISPLAY_BIG_MAIN_GUIDE] = "menus/big-main-guide.txt",
    [DISPLAY_BIG_SETTINGS_GUIDE] = "menus/big-settings-guide.txt",
    [DISPLAY_WWIV_TIME_LEFT] = "notices/time-left.txt",
    [DISPLAY_DIALOG_PASSWORD_CHANGED] = "notices/service-password-changed.txt",
    [DISPLAY_DIALOG_PASSWORD_NOT_CHANGED] = "notices/password-not-changed.txt",
    [DISPLAY_DIALOG_MAIL_ARRIVAL] = "notices/mail-arrival.txt",
    [DISPLAY_DIALOG_CHAT_CLOSED] = "notices/chat-closed.txt",
    [DISPLAY_DIALOG_SESSION_REVOKED] = "notices/session-revoked.txt",
    [DISPLAY_DIALOG_MAIL_UNAVAILABLE] = "notices/service-mail-unavailable.txt",
    [DISPLAY_DIALOG_APPLICATION_RECEIVED] = "notices/application-received.txt",
    [DISPLAY_DIALOG_UI_SAVED] = "notices/ui-saved.txt",
    [DISPLAY_DIALOG_OPERATION_UNAVAILABLE] = "notices/operation-unavailable.txt",
    [DISPLAY_DIALOG_AUTH_DENIED] = "notices/auth-denied.txt",
    [DISPLAY_DIALOG_LOG_OUT_FIRST] = "notices/log-out-first.txt",
    [DISPLAY_DIALOG_MASH_NAVIGATION] = "notices/mash-navigation.txt",
    [DISPLAY_DIALOG_ADMIN_REQUIRED] = "notices/admin-required.txt",
    [DISPLAY_DIALOG_INVALID_APPLICATION_FIELD] = "notices/invalid-application-field.txt",
    [DISPLAY_DIALOG_PASSWORD_LENGTH] = "notices/service-password-length.txt",
    [DISPLAY_DIALOG_INVALID_BOARD] = "notices/invalid-board.txt",
    [DISPLAY_DIALOG_REQUEST_UNAVAILABLE] = "notices/request-unavailable.txt",
    [DISPLAY_DIALOG_TRY_AGAIN] = "notices/try-again.txt",
    [DISPLAY_DIALOG_SERVICE_COMMANDS] = "notices/service-commands.txt",
    [DISPLAY_DIALOG_MASH_MANUAL] = "notices/mash-manual.txt",
    [DISPLAY_DIALOG_CONFERENCE_ACK] = "notices/conference-ack.txt",
    [DISPLAY_DIALOG_EMPTY_CONFERENCE] = "notices/empty-conference.txt",
    [DISPLAY_DIALOG_MORE_CONFERENCE_LINES] = "notices/more-conference-lines.txt",
    [DISPLAY_DIALOG_MORE_ROOMS] = "notices/more-rooms.txt",
    [DISPLAY_DIALOG_BIG_CONNECTIONS] = "notices/big-connections.txt",
    [DISPLAY_DIALOG_WANI_MAIL_HEADING] = "notices/wani-mail-heading.txt",
    [DISPLAY_DIALOG_PERSONAL_PROTOCOL] = "notices/personal-protocol.txt",
    [DISPLAY_DIALOG_PERSONAL_XMODEM_SIZE] = "notices/personal-xmodem-size.txt",
    [DISPLAY_DIALOG_SINGLE_FILE_PROTOCOL] = "notices/single-file-protocol.txt",
    [DISPLAY_DIALOG_RESUME_PROTOCOL] = "notices/resume-protocol.txt",
    [DISPLAY_DIALOG_INVALID_ARGUMENT] = "notices/invalid-argument.txt",
    [DISPLAY_DIALOG_VS_NEWS_COMPLETE] = "notices/vs-news-complete.txt",
    [DISPLAY_DIALOG_VS_SIGN_IN] = "notices/vs-sign-in.txt",
    [DISPLAY_DIALOG_WWIV_NEWS_COMPLETE] = "notices/wwiv-news-complete.txt",
    [DISPLAY_MASH_COMMAND_LIST] = "menus/command-list.txt",
    [DISPLAY_PROFILE_FIELD_INPUT] = "menus/profile-field-input.txt",
    [DISPLAY_PROFILE_VALUE_INPUT] = "menus/profile-value-input.txt",
    [DISPLAY_PROFILE_TARGET_INPUT] = "menus/profile-target-input.txt",
    [DISPLAY_PROFILE_NEXT_INPUT] = "menus/profile-next-input.txt",
    [DISPLAY_PROFILE_FIELD_ROW] = "lists/profile-field.txt",
    [DISPLAY_HEADING_ERIKA_K_ACCESS_LOG] = "headings/erika-k-access-log.txt",
    [DISPLAY_HEADING_NET_COCK_NET_COCK_PROGRAM_BOARD] =
        "headings/net-cock-net-cock-program-board.txt",
    [DISPLAY_HEADING_NET_COCK_INBOX] = "headings/net-cock-inbox.txt",
    [DISPLAY_HEADING_NET_COCK_SENT_MAIL] = "headings/net-cock-sent-mail.txt",
    [DISPLAY_HEADING_WWIV_WWIV_TODAY_S_CONNECTIONS] = "headings/wwiv-wwiv-today-s-connections.txt",
    [DISPLAY_RUNTIME_VERSION] = "notices/runtime-version.txt",
    [DISPLAY_WWIV_BATCH_ROW] = "lists/pds-batch-row.txt",
    [DISPLAY_WWIV_BATCH_TOTAL] = "lists/pds-batch-total.txt",
    [DISPLAY_RT_INPUT_LOCATION] = "prompts/rt-location.txt",
    [DISPLAY_RT_INPUT_SEARCH] = "prompts/rt-search.txt",
    [DISPLAY_RT_INPUT_NAME] = "prompts/rt-name.txt",
    [DISPLAY_RT_INPUT_POST] = "prompts/rt-post.txt",
    [DISPLAY_RT_INPUT_REPLY] = "prompts/rt-reply.txt",
    [DISPLAY_RT_SELECT_BOARD_TEXT] = "lists/actions-select-board.txt",
    [DISPLAY_RT_MEMBER_SELECT_TEXT] = "lists/actions-member-select.txt",
    [DISPLAY_RT_AUDIT_SELECT_TEXT] = "lists/actions-audit-select.txt",
    [DISPLAY_RT_FILE_SELECT_TEXT] = "lists/actions-file-select.txt",
    [DISPLAY_RT_READ_ARTICLE_TEXT] = "lists/actions-read-article.txt",
    [DISPLAY_RT_EDIT_TEXT] = "editor/body-guide.txt",
    [DISPLAY_RT_DRAFT_HINT_TEXT] = "editor/draft-guide.txt",
    [DISPLAY_RT_ROLE_ADMIN_TEXT] = "guides/role-admin.txt",
    [DISPLAY_RT_AUDIT_NAV_TEXT] = "lists/audit-navigation.txt",
    [DISPLAY_RT_DRAFT_TITLE_TEXT] = "editor/draft-list-title.txt",
    [DISPLAY_RT_LOGGED_IN_TEXT] = "notices/signed-in.txt",
    [DISPLAY_RT_BOARD_SELECTED_TEXT] = "notices/selected-board.txt",
    [DISPLAY_RT_REPORT_NEXT_TEXT] = "lists/more-results.txt",
    [DISPLAY_RT_NEXT_PAGE_TEXT] = "lists/more-actions.txt",
    [DISPLAY_RT_WITHDRAW_CONFIRM_TEXT] = "reader/confirm-withdrawal.txt",
    [DISPLAY_RT_ARTICLE_TEXT] = "reader/article-heading.txt",
    [DISPLAY_RT_ARTICLE_END_TEXT] = "reader/article-actions.txt",
    [DISPLAY_RT_PREVIEW_TEXT] = "reader/preview-heading.txt",
    [DISPLAY_RT_NOTE_ROW_TEXT] = "lists/base-note-row.txt",
    [DISPLAY_RT_PREVIEW_END_TEXT] = "reader/preview-actions.txt",
    [DISPLAY_PROFILE_MEMBER_ROW] = "lists/member-profile-row.txt",
    [DISPLAY_PROFILE_MEMBER_HEADING] = "headings/member-profile.txt",
    [DISPLAY_PROFILE_MEMBER_FIELD] = "lists/member-profile-value.txt",
    [DISPLAY_TOPIC_ACTIONS] = "guides/topic-command.txt",
    [DISPLAY_TOPIC_POST_NOTICE] = "notices/topic-saved.txt",
    [DISPLAY_TOPIC_DELETE_NOTICE] = "notices/topic-removed.txt",
    [DISPLAY_TOPIC_ENTRY] = "lists/topic-entry.txt",
    [DISPLAY_TOPIC_NEXT] = "guides/topic-next.txt",
    [DISPLAY_TOPIC_NEXT_ALL] = "guides/topic-next-history.txt",
    [DISPLAY_RT_CHECK_MANUAL] = "guides/check-manual.txt",
    [DISPLAY_RT_CHECK_AUTOMATIC] = "guides/check-automatic.txt",
    [DISPLAY_RT_DOOR_RETURN] = "notices/door-return.txt",
    [DISPLAY_RT_VAUDIT_HINT] = "guides/file-history.txt",
    [DISPLAY_RT_VBOARDS_HINT] = "guides/file-boards.txt",
    [DISPLAY_RT_VCATEGORIES_HINT] = "guides/file-categories.txt",
    [DISPLAY_NOTE_CONTENT_HEADING] = "reader/note-header.txt",
    [DISPLAY_NOTE_PARENT_HINT] = "reader/parent-hint.txt",
    [DISPLAY_PERSONAL_SCAN_ROW] = "lists/scan-board-entry.txt",
    [DISPLAY_SCAN_SEQUENCE_NOTICE] = "notices/scan-sequence.txt",
    [DISPLAY_SCAN_BOARD_TARGET] = "lists/scan-target.txt",
    [DISPLAY_ARTICLE_BODY_HEADER] = "reader/article-header.txt",
    [DISPLAY_VS_SCAN_START] = "notices/scan-start.txt",
    [DISPLAY_ERIKA_INCOMING_TELEGRAM] = "notices/incoming-telegram.txt",
    [DISPLAY_WIRE_IN] = "chat/wire-in.txt",
    [DISPLAY_WIRE_OUT] = "chat/wire-out.txt",
    [DISPLAY_SYSOP_CALL] = "chat/sysop-call.txt",
    [DISPLAY_CHAT_SPEECH] = "chat/speech.txt",
    [DISPLAY_CHAT_JOINED] = "chat/joined.txt",
    [DISPLAY_CHAT_LEFT] = "chat/left.txt",
    [DISPLAY_VS_SCAN_TARGET_ROW] = "lists/news-target.txt",
    [DISPLAY_VS_ORDER_SAVED] = "notices/news-order-saved.txt",
    [DISPLAY_VS_POINTER_VALUE] = "notices/news-pointer.txt",
    [DISPLAY_VS_BATCH_FILE] = "lists/batch-file.txt",
    [DISPLAY_RT_SETTINGS_SUMMARY] = "menus/settings-summary.txt",
    [DISPLAY_ERIKA_PREVIOUS_ACCESS] = "notices/previous-access.txt",
    [DISPLAY_PERSONAL_FILE_USAGE] = "notices/personal-file-usage.txt",
    [DISPLAY_ERIKA_BOARD_SELECTED] = "notices/board-selected.txt",
    [DISPLAY_ERIKA_SCAN_ROW] = "lists/scan-order-row.txt",
    [DISPLAY_MMM_SIGNED_IN] = "notices/signed-in.txt",
    [DISPLAY_MMM_POST_SAVED] = "notices/post-saved.txt",
    [DISPLAY_MMM_MAIL_SUGGESTED_TITLE] = "notices/mail-suggested-title.txt",
    [DISPLAY_MMM_PROTOCOL_SELECTED] = "notices/protocol-selected.txt",
    [DISPLAY_MMM_TERMINAL_SIZE] = "menus/terminal-summary.txt",
    [DISPLAY_KT_ARTICLE_COUNT] = "notices/visible-articles.txt",
    [DISPLAY_RT_CHAT_RECEIVE] = "chat/private-reception.txt",
    [DISPLAY_RT_CHAT_MUTED] = "chat/muted.txt",
    [DISPLAY_RT_CHAT_SETTINGS_END] = "chat/settings-end.txt",
    [DISPLAY_RT_CALL_RESULT] = "chat/call-result.txt",
    [DISPLAY_RT_KICK_RESULT] = "chat/removal-result.txt",
    [DISPLAY_RT_CHAT_MEMO_PROMPT] = "chat/memo-prompt.txt",
    [DISPLAY_RT_EDITOR_EXISTING_LINE] = "editor/existing-line.txt",
    [DISPLAY_BANNER] = "banner.txt",
    [DISPLAY_WELCOME] = "welcome.txt",
    [DISPLAY_SYSTEM_NEWS] = "systemnews.txt",
    [DISPLAY_BIRTHDAY] = "birthday.txt",
    [DISPLAY_GOODBYE] = "goodbye.txt",
    [DISPLAY_SYSINFO] = "sysinfo.txt",
    [DISPLAY_GREETING_00] = "greeting-00.txt",
    [DISPLAY_GREETING_01] = "greeting-01.txt",
    [DISPLAY_GREETING_02] = "greeting-02.txt",
    [DISPLAY_GREETING_03] = "greeting-03.txt",
    [DISPLAY_GREETING_04] = "greeting-04.txt",
    [DISPLAY_GREETING_05] = "greeting-05.txt",
    [DISPLAY_GREETING_06] = "greeting-06.txt",
    [DISPLAY_GREETING_07] = "greeting-07.txt",
    [DISPLAY_GREETING_08] = "greeting-08.txt",
    [DISPLAY_GREETING_09] = "greeting-09.txt",
    [DISPLAY_GREETING_10] = "greeting-10.txt",
    [DISPLAY_GREETING_11] = "greeting-11.txt",
    [DISPLAY_GREETING_12] = "greeting-12.txt",
    [DISPLAY_GREETING_13] = "greeting-13.txt",
    [DISPLAY_GREETING_14] = "greeting-14.txt",
    [DISPLAY_GREETING_15] = "greeting-15.txt",
    [DISPLAY_GREETING_16] = "greeting-16.txt",
    [DISPLAY_GREETING_17] = "greeting-17.txt",
    [DISPLAY_GREETING_18] = "greeting-18.txt",
    [DISPLAY_GREETING_19] = "greeting-19.txt",
    [DISPLAY_GREETING_20] = "greeting-20.txt",
    [DISPLAY_GREETING_21] = "greeting-21.txt",
    [DISPLAY_GREETING_22] = "greeting-22.txt",
    [DISPLAY_GREETING_23] = "greeting-23.txt",
    [DISPLAY_MAIN_MENU] = "menus/main.txt",
    [DISPLAY_BOARD_LIST] = "menus/boards.txt",
    [DISPLAY_BOARD_MENU] = "menus/board.txt",
    [DISPLAY_READER_MENU] = "menus/reader.txt",
    [DISPLAY_MAIL_MENU] = "menus/mail.txt",
    [DISPLAY_FILES_MENU] = "menus/files.txt",
    [DISPLAY_CHAT_MENU] = "menus/chat.txt",
    [DISPLAY_CHAT_PROMPT] = "menus/chat-prompt.txt",
    [DISPLAY_NET_BOARDS_CATEGORY] = "menus/category-boards.txt",
    [DISPLAY_NET_MAIL_CATEGORY] = "menus/category-mail.txt",
    [DISPLAY_NET_CHAT_CATEGORY] = "menus/category-chat.txt",
    [DISPLAY_NET_REGISTRATION_CATEGORY] = "menus/category-registration.txt",
    [DISPLAY_NET_LOGIN_DETAIL] = "notices/login-detail.txt",
    [DISPLAY_WANI_INDEX_END] = "reader/index-end.txt",
    [DISPLAY_WANI_TRAVERSAL_END] = "reader/traversal-end.txt",
    [DISPLAY_WANI_CHANGE_USAGE] = "reader/change-usage.txt",
    [DISPLAY_WANI_REPLY_TITLE] = "reader/reply-title.txt",
    [DISPLAY_WANI_DIRECTORY_PROMPT] = "menus/directory-prompt.txt",
    [DISPLAY_MANAGE_RESULT] = "reports/management-line.txt",
    [DISPLAY_WANI_MANAGE_DENIED] = "notices/management-denied.txt",
    [DISPLAY_WANI_MANAGE_FAILED] = "notices/management-failed.txt",
    [DISPLAY_NET_EMPTY_PEERS] = "notices/net-empty-peers.txt",
    [DISPLAY_NET_LINE_HELP] = "notices/net-line-help.txt",
    [DISPLAY_NET_TOPIC_USAGE] = "notices/net-topic-usage.txt",
    [DISPLAY_NET_MODE_USAGE] = "notices/net-mode-usage.txt",
    [DISPLAY_NET_NOTIFY_USAGE] = "notices/net-notify-usage.txt",
    [DISPLAY_NET_JOIN_HINT] = "notices/net-join-hint.txt",
    [DISPLAY_NET_UNAVAILABLE] = "notices/net-unavailable.txt",
    [DISPLAY_NET_MODE_SAVED] = "notices/net-mode-saved.txt",
    [DISPLAY_NET_WITHDRAWN] = "notices/net-withdrawn.txt",
    [DISPLAY_NET_SETTING_SAVED] = "notices/net-setting-saved.txt",
    [DISPLAY_NET_TOPIC_POSTED] = "notices/net-topic-posted.txt",
    [DISPLAY_NET_TOPIC_DELETED] = "notices/net-topic-deleted.txt",
    [DISPLAY_NET_TOPIC_EMPTY] = "notices/net-topic-empty.txt",
    [DISPLAY_NET_DRAFT_EMPTY] = "notices/net-draft-empty.txt",
    [DISPLAY_NET_DRAFT_SAVED] = "notices/net-draft-saved.txt",
    [DISPLAY_ID_PROMPT] = "menus/id-prompt.txt",
    [DISPLAY_WANI_SIGNATURE_INSERT_FAILED] = "notices/signature-insert-failed.txt",
    [DISPLAY_WANI_SIGNATURE_INSERTED] = "notices/signature-inserted.txt",
    [DISPLAY_WANI_SIGNATURE_LIMIT] = "notices/signature-limit.txt",
    [DISPLAY_WANI_SIGNATURE_SAVED] = "notices/signature-saved.txt",
    [DISPLAY_WANI_SIGNATURE_AUTO] = "notices/signature-auto.txt",
    [DISPLAY_WANI_SIGNATURE_MANUAL] = "notices/signature-manual.txt",
    [DISPLAY_NET_TOPIC_ROW] = "lists/topic-row.txt",
    [DISPLAY_RT_MEMBERS_HEADING] = "reports/members-heading.txt",
    [DISPLAY_RT_MEMBER_ROW] = "reports/member-row.txt",
    [DISPLAY_RT_MEMBERS_FOOTER] = "reports/members-footer.txt",
    [DISPLAY_RT_ROLE_GUEST] = "reports/role-guest.txt",
    [DISPLAY_RT_ROLE_MEMBER] = "reports/role-member.txt",
    [DISPLAY_RT_ROLE_ADMIN] = "reports/role-admin.txt",
    [DISPLAY_RT_LOGIN_ADMIN] = "menus/login-admin.txt",
    [DISPLAY_RT_MENU_SIGOP_HINT] = "menus/sigop-hint.txt",
    [DISPLAY_RT_AUDIT_HEADING] = "reports/audit-heading.txt",
    [DISPLAY_RT_AUDIT_ROW] = "reports/audit-row.txt",
    [DISPLAY_RT_AUDIT_FOOTER] = "reports/audit-footer.txt",
    [DISPLAY_RTBBS_FILE_COPIED] = "notices/file-copied.txt",
    [DISPLAY_RTBBS_BOARD_ACCESS_HEADING] = "reports/board-access-heading.txt",
    [DISPLAY_RTBBS_BOARD_ACCESS_ROW] = "reports/board-access-row.txt",
    [DISPLAY_BOARD_AREA_PROMPT] = "menus/board-prompt.txt",
    [DISPLAY_ARTICLE_INDEX_PROMPT] = "menus/article-index-prompt.txt",
    [DISPLAY_SETTINGS_PROMPT] = "menus/settings-prompt.txt",
    [DISPLAY_TRAVERSAL_PROMPT] = "menus/traversal-prompt.txt",
    [DISPLAY_KT_ENTER_PROMPT] = "menus/enter-prompt.txt",
    [DISPLAY_EXTENSIONS_PROMPT] = "menus/extensions-prompt.txt",
    [DISPLAY_KT_ENTER_MENU] = "menus/enter.txt",
    [DISPLAY_EXTENSIONS_MENU] = "menus/extensions.txt",
    [DISPLAY_KT_TITLE_CHOICE] = "notices/title-choice.txt",
    [DISPLAY_KT_TRANSFER_DIRECTION] = "menus/transfer-direction.txt",
    [DISPLAY_KT_DATE_FORMAT] = "notices/news-date-format.txt",
    [DISPLAY_KT_FILE_DATE_REQUIRED] = "notices/file-date-required.txt",
    [DISPLAY_KT_MAIL_END] = "notices/mail-end.txt",
    [DISPLAY_KT_ARTICLE_END] = "notices/article-list-end.txt",
    [DISPLAY_KT_FIRST_ARTICLE] = "notices/first-article.txt",
    [DISPLAY_KT_MAIL_SCOPE_HELP] = "notices/mail-scope.txt",
    [DISPLAY_BIG_TELEGRAM_RECIPIENT] = "menus/telegram-destination.txt",
    [DISPLAY_BIG_TELEGRAM_LIMIT] = "notices/telegram-length.txt",
    [DISPLAY_BIG_SCAN_DEFAULT] = "lists/scan-default.txt",
    [DISPLAY_BIG_SCAN_EMPTY] = "lists/scan-empty.txt",
    [DISPLAY_BIG_READ_FIRST] = "notices/first-visible-article.txt",
    [DISPLAY_BIG_READ_LAST] = "notices/last-visible-article.txt",
    [DISPLAY_BIG_LIST_END] = "notices/list-end.txt",
    [DISPLAY_DOWNLOAD_HISTORY_HEADING] = "reports/download-history-heading.txt",
    [DISPLAY_DOWNLOAD_HISTORY_ROW] = "reports/download-history-row.txt",
    [DISPLAY_DOWNLOAD_STATS_HEADING] = "reports/download-stats-heading.txt",
    [DISPLAY_DOWNLOAD_STATS_ROW] = "reports/download-stats-row.txt",
    [DISPLAY_DOWNLOAD_FOOTER] = "reports/download-footer.txt",
    [DISPLAY_SIGN_IN_MENU] = "menus/sign-in.txt",
    [DISPLAY_ACTIVITY_LOG_HEADING] = "reports/userlog-heading.txt",
    [DISPLAY_ACTIVITY_LOG_ROW] = "reports/userlog-row.txt",
    [DISPLAY_ACTIVITY_TABLE_HEADING] = "reports/usertable-heading.txt",
    [DISPLAY_ACTIVITY_TABLE_ROW] = "reports/usertable-row.txt",
    [DISPLAY_ACTIVITY_FOOTER] = "reports/connection-footer.txt",
    [DISPLAY_ACTIVITY_STATS] = "reports/userstats.txt",
    [DISPLAY_NET_SCAN_BOARD] = "reader/news-board.txt",
    [DISPLAY_NET_SCAN_END] = "notices/news-end.txt",
    [DISPLAY_NET_READ_END] = "notices/read-end.txt",
    [DISPLAY_NET_READ_UNAVAILABLE] = "notices/read-unavailable.txt",
    [DISPLAY_NET_CHILD_BOARDS] = "menus/child-boards.txt",
    [DISPLAY_NET_SUBSCRIBE_PROMPT] = "menus/subscription-prompt.txt",
    [DISPLAY_NET_SUBSCRIBE_HEADING] = "lists/subscriptions-heading.txt",
    [DISPLAY_NET_SUBSCRIBE_CURRENT] = "lists/subscription-current.txt",
    [DISPLAY_EDITOR_TITLE_PROMPT] = "menus/editor-title-prompt.txt",
    [DISPLAY_BOARD_SELECT_PROMPT] = "menus/board-select-prompt.txt",
    [DISPLAY_MANAGE_PROMPT] = "menus/manage-prompt.txt",
    [DISPLAY_COMMAND_PROMPT] = "menus/command-prompt.txt",
    [DISPLAY_MAIN_PROMPT] = "menus/main-prompt.txt",
    [DISPLAY_NET_EXTENSIONS] = "menus/extensions.txt",
    [DISPLAY_NET_SUBSCRIBE_END] = "notices/subscription-end.txt",
    [DISPLAY_WANI_SEQUENCE_POSITION] = "reader/sequence-position.txt",
    [DISPLAY_SUBSCRIPTION_ROW] = "lists/subscription-row.txt",
    [DISPLAY_WANI_SETTING_SAVED] = "notices/setting-saved.txt",
    [DISPLAY_WANI_PERSONAL_SIZE] = "notices/personal-file-size.txt",
    [DISPLAY_WANI_PERSONAL_REPLACED] = "notices/personal-file-replaced.txt",
    [DISPLAY_WANI_PERSONAL_LIMIT] = "notices/personal-file-limit.txt",
    [DISPLAY_WANI_PERSONAL_INSERT_ERROR] = "notices/personal-file-insert-error.txt",
    [DISPLAY_BOARD_HISTORY_HEADING] = "reports/board-history-heading.txt",
    [DISPLAY_BOARD_HISTORY_ROW] = "reports/board-history-row.txt",
    [DISPLAY_BOARD_HISTORY_FOOTER] = "reports/board-history-footer.txt",
    [DISPLAY_EDITOR_MODE_LINE] = "notices/editor-mode-line.txt",
    [DISPLAY_EDITOR_MODE_BETA] = "notices/editor-mode-beta.txt",
    [DISPLAY_CHARSET_HELP] = "menus/charset-help.txt",
    [DISPLAY_CHARSET_LIST] = "menus/charset-list.txt",
    [DISPLAY_BOARD_ENTER_HEADING] = "menus/board-enter-heading.txt",
    [DISPLAY_NET_PREVIEW_HEADING] = "menus/write-preview-heading.txt",
    [DISPLAY_EDITOR_NEXT_LINE] = "prompts/editor-next-line.txt",
    [DISPLAY_EDITOR_NUMBERING] = "notices/editor-numbering.txt",
    [DISPLAY_EDITOR_MEMO_PROMPT] = "menus/editor-memo-prompt.txt",
    [DISPLAY_EDITOR_RETRY_CONFIRM] = "menus/editor-retry-confirm.txt",
    [DISPLAY_CHAT_EXIT] = "notices/chat-exit.txt",
    [DISPLAY_SETTINGS_MENU] = "menus/settings.txt",
    [DISPLAY_TALK_SELECT] = "menus/private-talk-select.txt",
    [DISPLAY_TALK_BLOCKED] = "menus/private-talk-blocked.txt",
    [DISPLAY_TALK_PROMPT] = "menus/private-talk-prompt.txt",
    [DISPLAY_TALK_OPEN] = "notices/private-talk-open.txt",
    [DISPLAY_TALK_END] = "notices/private-talk-end.txt",
    [DISPLAY_TALK_OUTSIDE_END] = "notices/private-talk-return.txt",
    [DISPLAY_EDITOR_HELP] = "menus/editor.txt",
    [DISPLAY_EDITOR_CONFIRM] = "menus/editor-confirm.txt",
    [DISPLAY_EDITOR_PROMPT] = "menus/editor-prompt.txt",
    [DISPLAY_MANAGEMENT_MENU] = "menus/management.txt",
    [DISPLAY_SCAN_CONTINUE] = "menus/scan-continue.txt",
    [DISPLAY_VS_POINTER] = "menus/news-pointer.txt",
    [DISPLAY_VS_POINTER_DATE] = "menus/news-pointer-date.txt",
    [DISPLAY_READER_PROMPT] = "menus/reader-prompt.txt",
    [DISPLAY_READ_START_PROMPT] = "menus/read-start-prompt.txt",
    [DISPLAY_VS_NEWS_PROMPT] = "menus/news-prompt.txt",
    [DISPLAY_EDITOR_CONFIRM_PROMPT] = "menus/editor-confirm-prompt.txt",
    [DISPLAY_EDIT_ARTICLE_HEADER] = "menus/article-edit.txt",
    [DISPLAY_EDIT_ARTICLE_OWNER] = "menus/article-owner.txt",
    [DISPLAY_EDIT_ARTICLE_TITLE] = "menus/article-title.txt",
    [DISPLAY_WITHDRAW_CONFIRM] = "menus/article-withdraw.txt",
    [DISPLAY_EXIT_CONFIRM] = "menus/exit-confirm.txt",
    [DISPLAY_DIALOG_NEWS_DATE] = "menus/news-date.txt",
    [DISPLAY_DIALOG_AUTHOR] = "menus/author-search.txt",
    [DISPLAY_DIALOG_HANDLE] = "menus/handle-prompt.txt",
    [DISPLAY_DIALOG_PROFILE] = "menus/profile-prompt.txt",
    [DISPLAY_DIALOG_MEMO] = "menus/memo-prompt.txt",
    [DISPLAY_DIALOG_EDITOR_MODE] = "menus/editor-mode.txt",
    [DISPLAY_DIALOG_MENU_MODE] = "menus/menu-mode.txt",
    [DISPLAY_DIALOG_PAGE_ROWS] = "menus/page-rows.txt",
    [DISPLAY_DELETE_CONFIRM] = "menus/delete-confirm.txt",
    [DISPLAY_DIALOG_CHAT_ROOM] = "menus/chat-room-prompt.txt",
    [DISPLAY_DIALOG_TELEGRAM_TEXT] = "menus/telegram-text.txt",
    [DISPLAY_DIALOG_MAIL_TO] = "menus/mail-to.txt",
    [DISPLAY_EDITOR_CANCEL_PROMPT] = "menus/editor-cancel-prompt.txt",
    [DISPLAY_EDITOR_BODY_PROMPT] = "menus/editor-body-prompt.txt",
    [DISPLAY_EDITOR_TITLE_CONFIRM] = "menus/editor-title-confirm.txt",
    [DISPLAY_NEWS_COMPLETE] = "notices/news-complete.txt",
    [DISPLAY_DIALOG_NEWS_CONTINUE] = "menus/news-continue.txt",
    [DISPLAY_READER_MORE] = "menus/article-more.txt",
    [DISPLAY_ADMIN_BOARD_DELETE] = "menus/admin-board-delete.txt",
    [DISPLAY_ADMIN_BOARD_CASCADE] = "menus/admin-board-cascade.txt",
    [DISPLAY_ADMIN_MEMBER_REJECT] = "menus/admin-member-reject.txt",
    [DISPLAY_ADMIN_APPLICATION_DELETE] = "menus/admin-application-delete.txt",
    [DISPLAY_ADMIN_MEMBER_DELETE] = "menus/admin-member-delete.txt",
    [DISPLAY_MEMBER_RETIRE_CONFIRM] = "menus/member-retire-confirm.txt",
    [DISPLAY_KT_ARTICLE_BOARD] = "menus/article-board.txt",
    [DISPLAY_KT_FILE_BOARD] = "menus/file-board.txt",
    [DISPLAY_KT_LIST_START] = "menus/list-start.txt",
    [DISPLAY_KT_READ_START] = "menus/read-start.txt",
    [DISPLAY_KT_READ_ID] = "menus/article-id.txt",
    [DISPLAY_KT_REPLY_ID] = "menus/reply-id.txt",
    [DISPLAY_KT_SEARCH_KIND] = "menus/search-kind.txt",
    [DISPLAY_KT_SEARCH_TEXT] = "menus/search-text.txt",
    [DISPLAY_KT_MAIL_LIST] = "menus/mail-list.txt",
    [DISPLAY_KT_FILE_TEXT] = "menus/file-search.txt",
    [DISPLAY_KT_FILE_ID] = "menus/file-download.txt",
    [DISPLAY_KT_FILE_UPLOAD] = "menus/file-upload.txt",
    [DISPLAY_KT_TELEGRAM_TO] = "menus/telegram-recipient.txt",
    [DISPLAY_KT_DELETE_ID] = "menus/withdraw-id.txt",
    [DISPLAY_KT_MAIL_DELETE_CONFIRM] = "menus/mail-delete-confirm.txt",
    [DISPLAY_KT_FILE_NEWS] = "menus/file-news.txt",
    [DISPLAY_AUTH_PASSWORD_PROMPT] = "menus/password-prompt.txt",
    [DISPLAY_AUTH_PASSWORD_ENTER] = "notices/password-enter.txt",
    [DISPLAY_AUTH_PASSWORD_CURRENT] = "notices/password-current.txt",
    [DISPLAY_AUTH_PASSWORD_NEW] = "notices/password-new.txt",
    [DISPLAY_AUTH_PASSWORD_CONFIRM] = "notices/password-confirm.txt",
    [DISPLAY_AUTH_BOARD_PASSWORD] = "notices/password-board.txt",
    [DISPLAY_AUTH_FAILED] = "notices/auth-failed.txt",
    [DISPLAY_AUTH_PASSWORD_LENGTH] = "notices/password-length.txt",
    [DISPLAY_AUTH_PASSWORD_MISMATCH] = "notices/password-mismatch.txt",
    [DISPLAY_AUTH_PASSWORD_UNCHANGED] = "notices/password-unchanged.txt",
    [DISPLAY_AUTH_PASSWORD_CHANGE_FAILED] = "notices/password-change-failed.txt",
    [DISPLAY_AUTH_PASSWORD_RETRY] = "notices/password-retry.txt",
    [DISPLAY_AUTH_PASSWORD_CHANGED] = "notices/password-changed.txt",
    [DISPLAY_OPERATION_CANCELLED] = "notices/input-cancelled.txt",
    [DISPLAY_BOARD_OPTIONS_SAVED] = "notices/board-options-saved.txt",
    [DISPLAY_BOARD_PASSWORD_SAVED] = "notices/board-password-saved.txt",
    [DISPLAY_BOARD_INFO_SAVED] = "notices/board-info-saved.txt",
    [DISPLAY_BOARD_DELETED] = "notices/board-deleted.txt",
    [DISPLAY_BOARD_TREE_DELETED] = "notices/board-tree-deleted.txt",
    [DISPLAY_AUTH_APPLICATION_CONFIRM] = "menus/application-confirm.txt",
    [DISPLAY_AUTH_APPLICATION_REVIEW] = "menus/application-review.txt",
    [DISPLAY_PROFILE_MENU] = "menus/profile.txt",
    [DISPLAY_ADMIN_MENU] = "menus/admin.txt",
    [DISPLAY_SIGOP_MENU] = "menus/sigop.txt",
    [DISPLAY_GAMES_MENU] = "menus/games.txt",
    [DISPLAY_NEWS_MENU] = "menus/news.txt",
    [DISPLAY_TALK_MENU] = "menus/talk.txt",
    [DISPLAY_HELP_READ] = "help/read.txt",
    [DISPLAY_HELP_UNREAD] = "help/unread.txt",
    [DISPLAY_HELP_POST] = "help/post.txt",
    [DISPLAY_HELP_DRAFT] = "help/draft.txt",
    [DISPLAY_HELP_SETTINGS] = "help/settings.txt",
    [DISPLAY_HELP_ACCOUNT] = "help/account.txt",
    [DISPLAY_HELP_ADMIN] = "help/admin.txt",
    [DISPLAY_HELP_CONTENT] = "help/content.txt",
    [DISPLAY_HELP_PROFILE] = "help/profile.txt",
    [DISPLAY_HELP_FILES] = "help/files.txt",
    [DISPLAY_HELP_CHAT] = "help/chat.txt",
    [DISPLAY_HELP_MAIL] = "help/mail.txt",
    [DISPLAY_HELP_GATHER] = "help/gather.txt",
    [DISPLAY_HELP_LINECONF] = "help/lineconf.txt",
    [DISPLAY_HELP_EDITOR] = "help/editor.txt",
    [DISPLAY_NET_COMMAND_HELP] = "help/command-mode.txt",
    [DISPLAY_VS_DIRECT_MENU] = "menus/direct-write.txt",
    [DISPLAY_VS_DIRECT_HELP] = "help/direct-write.txt",
    [DISPLAY_VS_BOARD_PREFS] = "menus/board-preferences.txt",
    [DISPLAY_VS_FILE_FINDER] = "menus/file-finder.txt",
    [DISPLAY_CONFERENCE_ROOM_ROW] = "lists/conference-room-row.txt",
    [DISPLAY_CONFERENCE_LINE_ROW] = "lists/conference-line-row.txt",
    [DISPLAY_CONFERENCE_ROOMS_MORE] = "lists/conference-rooms-more.txt",
    [DISPLAY_CONFERENCE_LINES_MORE] = "lists/conference-lines-more.txt",
    [DISPLAY_CONFERENCE_EMPTY] = "lists/conference-empty.txt",
    [DISPLAY_CONFERENCE_MARK_HINT] = "notices/conference-mark.txt",
    [DISPLAY_CONFERENCE_POSTED] = "notices/conference-posted.txt",
    [DISPLAY_CONFERENCE_SEEN] = "notices/conference-position.txt",
    [DISPLAY_MASH_ONLINE_MENU] = "menus/online.txt",
    [DISPLAY_VS_DIRECT_PROMPT] = "menus/direct-write-prompt.txt",
    [DISPLAY_VS_POST_BOARD_PROMPT] = "menus/direct-board-prompt.txt",
    [DISPLAY_VS_POST_PARENT_PROMPT] = "menus/direct-reply-prompt.txt",
    [DISPLAY_VS_USER_PROMPT] = "menus/user-prompt.txt",
    [DISPLAY_VS_PREFERENCES_PROMPT] = "menus/board-preferences-prompt.txt",
    [DISPLAY_VS_POINTER_PROMPT] = "menus/news-pointer-prompt.txt",
    [DISPLAY_VS_POINTER_DATE_PROMPT] = "menus/news-pointer-date-prompt.txt",
    [DISPLAY_VS_FINDER_PROMPT] = "menus/file-finder-prompt.txt",
    [DISPLAY_FILE_BATCH_PROMPT] = "menus/file-batch-prompt.txt",
    [DISPLAY_EDITOR_CLEAR_BUFFER] = "menus/editor-clear-buffer.txt",
    [DISPLAY_EDITOR_RECEIVE_QUIET] = "notices/editor-receive-idle.txt",
    [DISPLAY_EDITOR_RECEIVE_EDIT] = "notices/editor-receive-edit.txt",
    [DISPLAY_EDITOR_SEARCH_PROMPT] = "menus/editor-search-prompt.txt",
    [DISPLAY_EDITOR_SEARCH_MATCHES] = "notices/editor-search-matches.txt",
    [DISPLAY_CONFERENCE_INPUT_LIMIT] = "notices/conference-input-limit.txt",
    [DISPLAY_CONFERENCE_SCAN_WAIT] = "notices/conference-scan-wait.txt",
    [DISPLAY_CONFERENCE_SCAN_RUNNING] = "notices/conference-scan-running.txt",
    [DISPLAY_CONFERENCE_ACCESS_DENIED] = "notices/conference-access-denied.txt",
    [DISPLAY_CONFERENCE_NOT_FOUND] = "notices/conference-not-found.txt",
    [DISPLAY_CONFERENCE_INVALID_INPUT] = "notices/conference-invalid-input.txt",
    [DISPLAY_CONFERENCE_STORAGE_ERROR] = "notices/conference-storage-error.txt",
    [DISPLAY_EDITOR_RECEIVE_COMPLETE] = "notices/editor-receive-complete.txt",
    [DISPLAY_EDITOR_CLEAR_CHOICE] = "menus/editor-clear-choice.txt",
    [DISPLAY_CONFERENCE_PROMPT] = "menus/talk-prompt.txt",
    [DISPLAY_MASH_ONLINE_PROMPT] = "menus/online-prompt.txt",
    [DISPLAY_MAIL_PROMPT] = "menus/mail-prompt.txt",
    [DISPLAY_RTBBS_MAIL_TO] = "menus/mail-recipient.txt",
    [DISPLAY_RTBBS_MAIL_SUBJECT] = "menus/mail-subject.txt",
    [DISPLAY_RTBBS_MAIL_DELETE] = "menus/mail-delete-confirm.txt",
    [DISPLAY_RTBBS_MAIL_DATE] = "menus/mail-date.txt",
    [DISPLAY_RTBBS_MAIL_CLOSED] = "notices/mail-closed.txt",
    [DISPLAY_RTBBS_MAIL_COMPOSE] = "notices/mail-compose.txt",
    [DISPLAY_RTBBS_MAIL_SENT] = "notices/mail-sent.txt",
    [DISPLAY_RTBBS_MAIL_DELETED] = "notices/mail-deleted.txt",
    [DISPLAY_RTBBS_MAIL_DRAFT_SAVED] = "notices/mail-draft-saved.txt",
    [DISPLAY_RTBBS_MAIL_DRAFT_DELETED] = "notices/mail-draft-deleted.txt",
    [DISPLAY_RTBBS_MAIL_NOTIFY] = "notices/mail-notify.txt",
    [DISPLAY_RTBBS_MAIL_UNAVAILABLE] = "notices/mail-unavailable.txt",
    [DISPLAY_RTBBS_MAIL_STORAGE] = "notices/mail-storage.txt",
    [DISPLAY_RTBBS_MEMBER_RIGHTS] = "notices/member-rights.txt",
    [DISPLAY_RTBBS_MEMBER_SUSPENDED] = "notices/member-suspended.txt",
    [DISPLAY_RTBBS_MEMBER_RESUMED] = "notices/member-resumed.txt",
    [DISPLAY_RTBBS_MEMBER_REMOVED] = "notices/member-removed.txt",
    [DISPLAY_RTBBS_RIGHTS_SYNTAX] = "notices/member-rights-syntax.txt",
    [DISPLAY_RTBBS_APPLICATIONS_HEADING] = "lists/applications-heading.txt",
    [DISPLAY_RTBBS_APPLICATIONS_ROW] = "lists/application-row.txt",
    [DISPLAY_RTBBS_APPLICATIONS_FOOTER] = "lists/applications-footer.txt",
    [DISPLAY_RTBBS_MAIL_DRAFT_DETAIL] = "reader/mail-draft-detail.txt",
    [DISPLAY_RTBBS_MAIL_DRAFT_ATTACHMENT] = "reader/mail-draft-attachment.txt",
    [DISPLAY_RTBBS_MAIL_ATTACHMENT_MISSING] = "reader/mail-attachment-missing.txt",
    [DISPLAY_RTBBS_MAIL_ATTACHED] = "notices/mail-attached.txt",
    [DISPLAY_RTBBS_MAIL_DETACHED] = "notices/mail-detached.txt",
    [DISPLAY_RTBBS_MAIL_ATTACHMENT_DROPPED] = "notices/mail-attachment-dropped.txt",
    [DISPLAY_RTBBS_APPLICATION_DETAIL] = "reader/application-heading.txt",
    [DISPLAY_RTBBS_APPLICATION_FIELD] = "reader/application-field.txt",
    [DISPLAY_RTBBS_APPLICATION_END] = "reader/application-end.txt",
    [DISPLAY_RTBBS_APPLICATION_UPDATED] = "notices/application-updated.txt",
    [DISPLAY_RTBBS_ADMIN_PROFILE_SAVED] = "notices/admin-profile-saved.txt",
    [DISPLAY_RTBBS_BOARD_OPTIONS] = "reader/board-options.txt",
    [DISPLAY_RTBBS_BOARD_INFO] = "reader/board-settings.txt",
    [DISPLAY_RTBBS_BOARD_UPDATED] = "notices/board-updated.txt",
    [DISPLAY_RTBBS_SIGOP_SET] = "notices/sigop-updated.txt",
    [DISPLAY_RTBBS_SIGOP_GROUP] = "notices/sigop-group-saved.txt",
    [DISPLAY_RTBBS_BOARD_GROUP] = "notices/board-group-moved.txt",
    [DISPLAY_HELP_INDEX] = "help/index.txt",
    [DISPLAY_FILE_BATCH_MENU] = "menus/file-batch.txt",
    [DISPLAY_GAME_ROW] = "menus/game-row.txt",
    [DISPLAY_GAME_EMPTY] = "menus/game-empty.txt",
    [DISPLAY_GAME_PROMPT] = "menus/game-prompt.txt",
    [DISPLAY_ARTICLE_INDEX_MENU] = "menus/article-index.txt",
    [DISPLAY_BOARD_LIST_HEADING] = "lists/boards-heading.txt",
    [DISPLAY_BOARD_LIST_ROW] = "lists/board-row.txt",
    [DISPLAY_BOARD_LIST_FOOTER] = "lists/boards-footer.txt",
    [DISPLAY_ARTICLE_LIST_HEADING] = "lists/articles-heading.txt",
    [DISPLAY_ARTICLE_LIST_ROW] = "lists/article-row.txt",
    [DISPLAY_ARTICLE_LIST_FOOTER] = "lists/articles-footer.txt",
    [DISPLAY_TREE_HEADING] = "lists/tree-heading.txt",
    [DISPLAY_TREE_ROW] = "lists/tree-row.txt",
    [DISPLAY_TREE_FOOTER] = "lists/tree-footer.txt",
    [DISPLAY_SCAN_HEADING] = "lists/scan-heading.txt",
    [DISPLAY_SCAN_ROW] = "lists/scan-row.txt",
    [DISPLAY_SCAN_FOOTER] = "lists/scan-footer.txt",
    [DISPLAY_APPEND_HEADING] = "reader/append-heading.txt",
    [DISPLAY_APPEND_END] = "reader/append-end.txt",
    [DISPLAY_APPEND_PROMPT] = "reader/append-prompt.txt",
    [DISPLAY_MAIL_LIST_HEADING] = "lists/mail-heading.txt",
    [DISPLAY_MAIL_LIST_ROW] = "lists/mail-row.txt",
    [DISPLAY_MAIL_MESSAGE_HEADING] = "reader/mail-heading.txt",
    [DISPLAY_MAIL_FILES_HEADING] = "lists/attachments-heading.txt",
    [DISPLAY_MAIL_FILES_ROW] = "lists/attachment-row.txt",
    [DISPLAY_MAIL_FILES_FOOTER] = "lists/attachments-footer.txt",
    [DISPLAY_FILES_HEADING] = "lists/files-heading.txt",
    [DISPLAY_FILES_ROW] = "lists/file-row.txt",
    [DISPLAY_FILES_FOOTER] = "lists/files-footer.txt",
    [DISPLAY_DIRECTORIES_HEADING] = "lists/directories-heading.txt",
    [DISPLAY_DIRECTORIES_ROW] = "lists/directory-row.txt",
    [DISPLAY_DIRECTORIES_FOOTER] = "lists/directories-footer.txt",
    [DISPLAY_READER_HEADING] = "reader/article-heading.txt",
    [DISPLAY_READER_END] = "reader/article-end.txt",
    [DISPLAY_MAIL_LIST_FOOTER] = "lists/mail-footer.txt",
    [DISPLAY_MAIL_MESSAGE_ATTACHMENT] = "reader/mail-attachment.txt",
    [DISPLAY_MAIL_MESSAGE_END] = "reader/mail-end.txt",
    [DISPLAY_FILE_DETAIL] = "files/detail.txt",
    [DISPLAY_MAIL_SCAN_END] = "reader/mail-scan-end.txt",
    [DISPLAY_VAULT_BOARDS_HEADING] = "lists/file-boards-heading.txt",
    [DISPLAY_VAULT_BOARDS_ROW] = "lists/file-boards-row.txt",
    [DISPLAY_VAULT_BOARDS_FOOTER] = "lists/file-boards-footer.txt",
    [DISPLAY_VAULT_CATEGORIES_HEADING] = "lists/file-categories-heading.txt",
    [DISPLAY_VAULT_CATEGORIES_ROW] = "lists/file-categories-row.txt",
    [DISPLAY_VAULT_CATEGORIES_FOOTER] = "lists/file-categories-footer.txt",
    [DISPLAY_VAULT_AUDIT_HEADING] = "lists/file-audit-heading.txt",
    [DISPLAY_VAULT_AUDIT_ROW] = "lists/file-audit-row.txt",
    [DISPLAY_VAULT_AUDIT_FOOTER] = "lists/file-audit-footer.txt",
    [DISPLAY_ADMIN_CONNECTIONS_HEADING] = "lists/admin-connections-heading.txt",
    [DISPLAY_ADMIN_CONNECTION_ROW] = "lists/admin-connection-row.txt",
    [DISPLAY_ADMIN_CONNECTIONS_FOOTER] = "lists/admin-connections-footer.txt",
    [DISPLAY_FILE_ACTION] = "menus/file-action.txt",
    [DISPLAY_FILE_DESCRIPTION] = "menus/file-description.txt",
    [DISPLAY_FILE_DELETE] = "menus/file-delete.txt",
    [DISPLAY_BATCH_FILE_ID] = "menus/batch-file-id.txt",
    [DISPLAY_BATCH_MATCH] = "menus/batch-match.txt",
    [DISPLAY_BATCH_CLEAR] = "menus/batch-clear.txt",
    [DISPLAY_BATCH_COPY] = "menus/batch-copy.txt",
    [DISPLAY_FILE_BOARD_GUIDE_EDIT] = "menus/file-board-guide-edit.txt",
    [DISPLAY_HELP_ADMIN_CONNECTIONS] = "help/admin-connections.txt",
    [DISPLAY_HELP_ADMIN_FILES] = "help/admin-files.txt",
    [DISPLAY_HELP_ADMIN_MEMBERS] = "help/admin-members.txt",
    [DISPLAY_HELP_ADMIN_BOARDS] = "help/admin-boards.txt",
    [DISPLAY_HELP_ADMIN_STORAGE] = "help/admin-storage.txt",
    [DISPLAY_HELP_SIGOP] = "help/sigop.txt",
    [DISPLAY_WANI_TRAVERSAL_HELP] = "help/traversal.txt",
    [DISPLAY_WANI_TOPIC_HELP] = "help/topic.txt",
    [DISPLAY_WANI_TOPIC_HEADING] = "lists/topic-heading.txt",
    [DISPLAY_WANI_TOPIC_ROW] = "lists/topic-row.txt",
    [DISPLAY_WANI_TOPIC_MORE] = "lists/topic-more.txt",
    [DISPLAY_WANI_TOPIC_EMPTY] = "lists/topic-empty.txt",
    [DISPLAY_WANI_TOPIC_POSTED] = "notices/topic-posted.txt",
    [DISPLAY_WANI_TOPIC_DELETED] = "notices/topic-deleted.txt",
    [DISPLAY_WANI_TOPIC_TEXT] = "menus/topic-text.txt",
    [DISPLAY_WANI_TOPIC_NUMBER] = "menus/topic-number.txt",
    [DISPLAY_VS_NEWS_MENU] = "menus/news-reader.txt",
    [DISPLAY_VS_NEWS_ORDER] = "menus/news-order.txt",
    [DISPLAY_DISCONNECT_CONFIRM] = "menus/admin-disconnect-confirm.txt",
    [DISPLAY_SHUTDOWN_CONFIRM] = "menus/admin-shutdown-confirm.txt",
    [DISPLAY_ADMIN_CONTROL_RESULT] = "menus/admin-control-result.txt",
    [DISPLAY_VAULT_PROMPT] = "menus/vault-prompt.txt",
    [DISPLAY_VAULT_DATE] = "menus/vault-date.txt",
    [DISPLAY_VAULT_DOWNLOAD] = "menus/vault-download.txt",
    [DISPLAY_VAULT_UPLOAD] = "menus/vault-upload.txt",
    [DISPLAY_TRANSFER_PROTOCOL] = "menus/transfer-protocol.txt",
    [DISPLAY_TRANSFER_FILENAME] = "menus/transfer-filename.txt",
    [DISPLAY_TRANSFER_SIZE] = "menus/transfer-size.txt",
    [DISPLAY_TRANSFER_READY] = "menus/transfer-ready.txt",
    [DISPLAY_TRANSFER_ZMODEM_READY] = "menus/transfer-zmodem-ready.txt",
    [DISPLAY_TRANSFER_BATCH_SEND_READY] = "menus/transfer-batch-send-ready.txt",
    [DISPLAY_TRANSFER_BATCH_RECEIVE_READY] = "menus/transfer-batch-receive-ready.txt",
    [DISPLAY_VAULT_SETTINGS] = "menus/vault-board-settings.txt",
    [DISPLAY_VAULT_OPTIONS] = "menus/vault-board-options.txt",
    [DISPLAY_VAULT_UPDATED] = "menus/vault-board-updated.txt",
    [DISPLAY_VAULT_PASSWORD] = "menus/vault-password.txt",
    [DISPLAY_VAULT_NEW_PASSWORD] = "menus/vault-new-password.txt",
    [DISPLAY_BATCH_STATUS] = "lists/batch-status.txt",
    [DISPLAY_BATCH_STATUS_ROW] = "lists/batch-status-row.txt",
    [DISPLAY_SESSION_DOOR] = "notices/door-start.txt",
    [DISPLAY_SESSION_TIME_WARNING] = "notices/time-warning.txt",
    [DISPLAY_SESSION_TIME_GRACE] = "notices/time-grace.txt",
    [DISPLAY_SESSION_IDLE_WARNING] = "notices/idle-warning.txt",
    [DISPLAY_SESSION_IDLE_CLOSED] = "notices/idle-closed.txt",
    [DISPLAY_TRANSFER_PROGRESS] = "notices/transfer-progress.txt",
    [DISPLAY_TRANSFER_RECEIVED] = "notices/transfer-received.txt",
    [DISPLAY_TRANSFER_SENT] = "notices/transfer-sent.txt",
    [DISPLAY_TRANSFER_BATCH_SENT] = "notices/transfer-batch-sent.txt",
    [DISPLAY_TRANSFER_BATCH_UPLOADED] = "notices/transfer-batch-uploaded.txt",
    [DISPLAY_TRANSFER_MAIL_UPLOAD] = "notices/transfer-mail-upload.txt",
    [DISPLAY_TRANSFER_MAIL_BATCH] = "notices/transfer-mail-batch.txt",
    [DISPLAY_TRANSFER_COMPLETE] = "notices/transfer-complete.txt",
    [DISPLAY_TRANSFER_PROTOCOL_OK] = "notices/transfer-protocol-ok.txt",
    [DISPLAY_TRANSFER_PROTOCOL_FAILED] = "notices/transfer-protocol-failed.txt",
    [DISPLAY_TRANSFER_FAILED] = "notices/transfer-failed.txt",
    [DISPLAY_TRANSFER_RECOVERY] = "notices/transfer-recovery.txt",
    [DISPLAY_TRANSFER_RESUME_NO_PENDING] = "notices/transfer-resume-no-pending.txt",
    [DISPLAY_TRANSFER_RESUME_MISMATCH] = "notices/transfer-resume-mismatch.txt",
    [DISPLAY_TRANSFER_RESUME_RECEIVER] = "notices/transfer-resume-receiver.txt",
    [DISPLAY_TRANSFER_TIMEOUT] = "notices/transfer-timeout.txt",
    [DISPLAY_TRANSFER_PERSONAL_READY] = "notices/transfer-personal-ready.txt",
    [DISPLAY_TRANSFER_PERSONAL_SIZE] = "notices/transfer-personal-size.txt",
    [DISPLAY_TRANSFER_PERSONAL_PROTOCOL] = "notices/transfer-personal-protocol.txt",
    [DISPLAY_TRANSFER_NO_ATTACHMENTS] = "notices/transfer-no-attachments.txt",
    [DISPLAY_TRANSFER_PERSONAL_RECEIVED] = "notices/transfer-personal-received.txt",
    [DISPLAY_TRANSFER_PERSONAL_FAILED] = "notices/transfer-personal-failed.txt",
    [DISPLAY_TRANSFER_UNAVAILABLE] = "notices/transfer-unavailable.txt",
    [DISPLAY_TRANSFER_RESUME_PROTOCOL] = "notices/transfer-resume-protocol.txt",
    [DISPLAY_TRANSFER_SINGLE_ONLY] = "notices/transfer-single-only.txt",
    [DISPLAY_TRANSFER_BATCH_ERROR] = "notices/transfer-batch-error.txt",
    [DISPLAY_TRANSFER_BATCH_COMPLETE] = "notices/transfer-batch-complete.txt",
    [DISPLAY_PEERS_HEADING] = "lists/peers-heading.txt",
    [DISPLAY_PEER_ROW] = "lists/peer-row.txt",
    [DISPLAY_PEERS_FOOTER] = "lists/peers-footer.txt",
    [DISPLAY_ONLINE_HEADING] = "lists/online-heading.txt",
    [DISPLAY_ONLINE_ROW] = "lists/online-row.txt",
    [DISPLAY_ONLINE_END] = "lists/online-end.txt",
    [DISPLAY_TELEGRAM_MENU] = "menus/telegram.txt",
    [DISPLAY_CHAT_ROOM_MENU] = "menus/chat-room.txt"};

static const char *const message_names[] = {
    "LANGUAGE_CHANGED",    "LANGUAGE_ERROR", "LANGUAGE_LIST",  "LANGUAGE_SAVED",
    "LANGUAGE_SAVE_ERROR", "LANGUAGE_LOGIN", "THEME_SELECTED", "THEME_LIST",
    "THEME_ERROR",         "THEME_SAVED",    "THEME_RESET",    "THEME_SAVE_ERROR",
    "ERROR_COMMAND",       "ERROR_LOGIN",    "ERROR_ADMIN",    "ERROR_FEATURE",
#define DISPLAY_GUIDE(name) "GUIDE_" #name,
#include "display_guides.def"
#undef DISPLAY_GUIDE
};
_Static_assert(DISPLAY_SCREEN_COUNT - DISPLAY_LANGUAGE_CHANGED ==
                   sizeof(message_names) / sizeof(*message_names),
               "Message IDs must match their display screens");
static const char *const theme_names[] = {[DISPLAY_THEME_DEFAULT] = "default",
                                          [DISPLAY_THEME_CONTRAST] = "contrast",
                                          [DISPLAY_THEME_MONOCHROME] = "monochrome"};

const char *display_theme_name(DisplayTheme theme) {
    return theme_names[display_theme_valid(theme) ? theme : DISPLAY_THEME_DEFAULT];
}

int display_theme_parse(const char *name, DisplayTheme *theme) {
    for (unsigned i = DISPLAY_THEME_DEFAULT; i < DISPLAY_THEME_COUNT; i++) {
        const char *a = name, *b = theme_names[i];
        while (*a && tolower((unsigned char)*a) == *b) {
            a++;
            b++;
        }
        if (!*a && !*b) {
            *theme = (DisplayTheme)i;
            return 1;
        }
    }
    return 0;
}

static DisplayResource *slot(const DisplayResources *catalog, size_t layer, size_t ui, size_t lang,
                             DisplayScreen screen) {
    size_t index = (layer * (catalog->ui_count + 1) + ui) * catalog->language_count + lang;
    return &catalog->site[index * DISPLAY_SCREEN_COUNT + (size_t)screen];
}

static int ui_name(const char *name) {
    size_t n = strlen(name);
    return n && n <= 31 && strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789-") == n;
}

static void fields(const DisplayContext *view, DisplayValue values[FIELD_COUNT]) {
    values[0] = (DisplayValue){"BBS_NAME", DISPLAY_TEXT, {.text = "Liner Notes BBS"}};
    values[1] = (DisplayValue){"USER_NAME", DISPLAY_TEXT, {.text = view->user}};
    values[2] = (DisplayValue){"CONNECTION_NO", DISPLAY_NUMBER, {.number = view->connection}};
    values[3] = (DisplayValue){"IS_MEMBER", DISPLAY_FLAG, {.flag = view->member}};
    values[4] = (DisplayValue){"IS_ADMIN", DISPLAY_FLAG, {.flag = view->admin}};
    values[5] = (DisplayValue){"IS_SIGOP", DISPLAY_FLAG, {.flag = view->sigop}};
    values[6] = (DisplayValue){"HAS_MAIL", DISPLAY_FLAG, {.flag = view->mail}};
    values[7] = (DisplayValue){"HAS_CHAT", DISPLAY_FLAG, {.flag = view->chat}};
    values[8] = (DisplayValue){"HAS_VAULT", DISPLAY_FLAG, {.flag = view->vault}};
    values[9] = (DisplayValue){"LANGUAGE", DISPLAY_TEXT, {.text = view->language}};
    values[10] =
        (DisplayValue){"HAS_BINARY_TRANSFER", DISPLAY_FLAG, {.flag = view->binary_transfer}};
    values[11] = (DisplayValue){"MAIL_READING", DISPLAY_FLAG, {.flag = view->menu.mail_reading}};
    values[12] = (DisplayValue){"MAIL_SENT", DISPLAY_FLAG, {.flag = view->menu.mail_sent}};
    const char *path = view->menu.file_path;
    values[13] = (DisplayValue){"HAS_FILE_PATH", DISPLAY_FLAG, {.flag = path && *path}};
    values[14] = (DisplayValue){"FILE_PATH", DISPLAY_TEXT, {.text = path}};
    const DoorSummary *door = view->menu.door;
    values[15] = (DisplayValue){"DOOR_ID", DISPLAY_NUMBER, {.number = door ? door->id : 0}};
    values[16] = (DisplayValue){"DOOR_TITLE", DISPLAY_TEXT, {.text = door ? door->title : NULL}};
    values[17] =
        (DisplayValue){"DOOR_SECONDS", DISPLAY_NUMBER, {.number = door ? door->seconds : 0}};
    const DisplayReadingView *reading = &view->menu.reading;
    values[18] = (DisplayValue){"CURRENT_BOARD", DISPLAY_TEXT, {.text = reading->title}};
    values[19] = (DisplayValue){
        "HAS_CURRENT_BOARD", DISPLAY_FLAG, {.flag = reading->title && *reading->title}};
    values[20] = (DisplayValue){"HAS_CHILD_BOARDS", DISPLAY_FLAG, {.flag = reading->children}};
    values[21] = (DisplayValue){"HAS_MORE_ENTRIES", DISPLAY_FLAG, {.flag = reading->more}};
    values[22] = (DisplayValue){"HAS_PARENT", DISPLAY_FLAG, {.flag = reading->parent}};
    values[23] = (DisplayValue){"IS_FLAT", DISPLAY_FLAG, {.flag = reading->flat}};
    values[24] = (DisplayValue){"IS_READING", DISPLAY_FLAG, {.flag = reading->body}};
    values[25] = (DisplayValue){"IS_PAGES", DISPLAY_FLAG, {.flag = reading->pages}};
    values[26] = (DisplayValue){"IS_TOURING", DISPLAY_FLAG, {.flag = reading->touring}};
    values[27] = (DisplayValue){"IS_RELATED", DISPLAY_FLAG, {.flag = reading->related}};
    values[28] = (DisplayValue){"IS_ALL_BOARDS", DISPLAY_FLAG, {.flag = reading->all_boards}};
    const DisplayListView *list = &view->menu.list;
    const DisplayListRow *row = view->menu.row;
    const ArticleBoardRow *board = row ? row->board : NULL;
    const ArticleSummary *article = row ? row->article : NULL;
    values[29] = (DisplayValue){"LIST_PARENT", DISPLAY_NUMBER, {.number = list->parent}};
    values[30] = (DisplayValue){"HAS_LIST_PARENT", DISPLAY_FLAG, {.flag = list->parent != 0}};
    values[31] = (DisplayValue){"LIST_HAS_ROWS", DISPLAY_FLAG, {.flag = view->menu.row_count != 0}};
    values[32] = (DisplayValue){"LIST_HAS_MORE", DISPLAY_FLAG, {.flag = list->next != 0}};
    values[33] = (DisplayValue){"LIST_IS_MAP", DISPLAY_FLAG, {.flag = list->map}};
    values[34] = (DisplayValue){"LIST_IS_UNREAD", DISPLAY_FLAG, {.flag = list->unread_only}};
    values[35] = (DisplayValue){"LIST_TITLES_ONLY", DISPLAY_FLAG, {.flag = list->titles_only}};
    values[36] = (DisplayValue){"LIST_CAN_CONTINUE", DISPLAY_FLAG, {.flag = list->continuation}};
    values[37] = (DisplayValue){"ROW_NUMBER", DISPLAY_NUMBER, {.number = row ? row->number : 0}};
    values[38] = (DisplayValue){"ITEM_ID",
                                DISPLAY_NUMBER,
                                {.number = board     ? board->id
                                           : article ? article->id
                                           : row     ? row->id
                                                     : 0}};
    const char *title = row && row->title ? row->title
                        : board           ? board->title
                        : article         ? article->title
                                          : NULL;
    values[39] = (DisplayValue){"ITEM_TITLE", DISPLAY_TEXT, {.text = title}};
    values[40] =
        (DisplayValue){"ROW_HAS_CHILDREN", DISPLAY_FLAG, {.flag = board && board->has_children}};
    values[41] = (DisplayValue){
        "ROW_HAS_UNREAD_COUNT", DISPLAY_FLAG, {.flag = board && board->unread_known}};
    values[42] =
        (DisplayValue){"ROW_UNREAD_COUNT", DISPLAY_NUMBER, {.number = board ? board->unread : 0}};
    values[43] = (DisplayValue){"ROW_UNREAD", DISPLAY_FLAG, {.flag = row && row->unread}};
    values[44] = (DisplayValue){"ROW_OWN", DISPLAY_FLAG, {.flag = row && row->own}};
    values[45] = (DisplayValue){"ROW_AUTHOR", DISPLAY_TEXT, {.text = row ? row->author : NULL}};
    values[46] = (DisplayValue){"ROW_DATE", DISPLAY_TEXT, {.text = row ? row->date : NULL}};
    values[47] = (DisplayValue){"ROW_REPLIES", DISPLAY_NUMBER, {.number = row ? row->replies : 0}};
    values[48] = (DisplayValue){"ROW_GROUP", DISPLAY_TEXT, {.text = row ? row->group : NULL}};
    values[49] = (DisplayValue){"ROW_INDENT", DISPLAY_TEXT, {.text = row ? row->indent : NULL}};
    values[50] = (DisplayValue){
        "ROW_HAS_AUTHOR", DISPLAY_FLAG, {.flag = row && row->author && *row->author}};
    values[51] =
        (DisplayValue){"ROW_HAS_PARENT", DISPLAY_FLAG, {.flag = article && article->parent}};
    values[52] = (DisplayValue){"LIST_IS_FLAT", DISPLAY_FLAG, {.flag = list->flat}};
    values[53] = (DisplayValue){
        "ROW_WRITABLE", DISPLAY_FLAG, {.flag = board ? board->writable : row && row->writable}};
    values[54] = (DisplayValue){"ROW_DEPTH", DISPLAY_NUMBER, {.number = row ? row->depth : 0}};
    values[55] = (DisplayValue){"ROW_DEEP", DISPLAY_FLAG, {.flag = row && row->depth > 12}};
    values[56] =
        (DisplayValue){"ITEM_BOARD", DISPLAY_NUMBER, {.number = article ? article->board : 0}};
    values[57] =
        (DisplayValue){"ROW_NUMBER_TEXT", DISPLAY_TEXT, {.text = row ? row->number_text : NULL}};
    values[58] = (DisplayValue){"ROW_CLOCK", DISPLAY_TEXT, {.text = row ? row->clock : NULL}};
    values[59] =
        (DisplayValue){"ROW_FULL_AUTHOR", DISPLAY_TEXT, {.text = row ? row->full_author : NULL}};
    values[60] =
        (DisplayValue){"ROW_HAS_FULL_AUTHOR", DISPLAY_FLAG, {.flag = row && row->full_author}};
    values[61] = (DisplayValue){"ROW_TRUNCATED", DISPLAY_FLAG, {.flag = row && row->truncated}};
    values[62] = (DisplayValue){"ROW_IS_APPEND", DISPLAY_FLAG, {.flag = row && row->append}};
    values[63] = (DisplayValue){"LIST_COMPACT", DISPLAY_FLAG, {.flag = list->compact}};
    values[64] = (DisplayValue){"LIST_DETAIL", DISPLAY_FLAG, {.flag = list->details}};
    values[65] =
        (DisplayValue){"LIST_COLUMN_PADDING", DISPLAY_TEXT, {.text = list->column_padding}};
    values[66] =
        (DisplayValue){"LIST_SENDER_PADDING", DISPLAY_TEXT, {.text = list->sender_padding}};
    values[67] = (DisplayValue){"LIST_IS_SCAN", DISPLAY_FLAG, {.flag = list->scan}};
    values[68] = (DisplayValue){"SCAN_ALL", DISPLAY_FLAG, {.flag = list->scan_all}};
    values[69] = (DisplayValue){"SCAN_SUBTREE", DISPLAY_FLAG, {.flag = list->scan_subtree}};
    values[70] = (DisplayValue){"SCAN_HAS_PROGRESS", DISPLAY_FLAG, {.flag = list->scan_total != 0}};
    values[71] = (DisplayValue){"SCAN_POSITION", DISPLAY_NUMBER, {.number = list->scan_position}};
    values[72] = (DisplayValue){"SCAN_TOTAL", DISPLAY_NUMBER, {.number = list->scan_total}};
    values[73] = (DisplayValue){"ITEM_SIZE", DISPLAY_NUMBER, {.number = row ? row->size : 0}};
    values[74] =
        (DisplayValue){"ROW_RECIPIENT", DISPLAY_TEXT, {.text = row ? row->recipient : NULL}};
    values[75] =
        (DisplayValue){"ROW_DESCRIPTION", DISPLAY_TEXT, {.text = row ? row->description : NULL}};
    values[76] = (DisplayValue){"LIST_NEXT", DISPLAY_NUMBER, {.number = list->next}};
    values[77] = (DisplayValue){"ROW_HAS_NUMBER", DISPLAY_FLAG, {.flag = row && row->number != 0}};
    values[78] = (DisplayValue){"HAS_FILE_LOCATION", DISPLAY_FLAG, {.flag = path != NULL}};
    values[79] = (DisplayValue){"LIST_QUERY", DISPLAY_TEXT, {.text = list->query}};
    values[80] =
        (DisplayValue){"LIST_UNREAD_COUNT", DISPLAY_NUMBER, {.number = list->unread_count}};
    values[81] = (DisplayValue){"LIST_SEARCH", DISPLAY_FLAG, {.flag = list->search}};
    values[82] = (DisplayValue){"LIST_SCOPED", DISPLAY_FLAG, {.flag = list->scoped}};
    values[83] = (DisplayValue){"LIST_NEWS", DISPLAY_FLAG, {.flag = list->news}};
    values[84] = (DisplayValue){"ROW_READ_VALUE", DISPLAY_NUMBER, {.number = row && !row->unread}};
    values[85] = (DisplayValue){"ROW_ACTIVE", DISPLAY_FLAG, {.flag = row && row->active}};
    values[86] = (DisplayValue){"ROW_ASCII", DISPLAY_FLAG, {.flag = row && row->ascii}};
    values[87] =
        (DisplayValue){"ROW_DOWNLOADS", DISPLAY_NUMBER, {.number = row ? row->downloads : 0}};
    values[88] = (DisplayValue){"ROW_CATEGORY", DISPLAY_TEXT, {.text = row ? row->category : NULL}};
    values[89] = (DisplayValue){"ROW_PROTOCOL", DISPLAY_TEXT, {.text = row ? row->protocol : NULL}};
    values[90] = (DisplayValue){"ROW_SHA256", DISPLAY_TEXT, {.text = row ? row->sha256 : NULL}};
    values[91] = (DisplayValue){"ROW_PARENT_ID", DISPLAY_NUMBER, {.number = row ? row->parent : 0}};
    values[92] = (DisplayValue){
        "ROW_HAS_PROTOCOL", DISPLAY_FLAG, {.flag = row && row->protocol && *row->protocol}};
    values[93] =
        (DisplayValue){"ROW_ACTION_LABEL", DISPLAY_TEXT, {.text = row ? row->action_label : NULL}};
    values[94] = (DisplayValue){"ROW_BEFORE", DISPLAY_TEXT, {.text = row ? row->before : NULL}};
    values[95] = (DisplayValue){"ROW_AFTER", DISPLAY_TEXT, {.text = row ? row->after : NULL}};
    values[96] = (DisplayValue){
        "ROW_CATEGORY_CHANGED", DISPLAY_FLAG, {.flag = row && row->category_changed}};
    values[97] = (DisplayValue){
        "ROW_PROTOCOL_CHANGED", DISPLAY_FLAG, {.flag = row && row->protocol_changed}};
    values[98] =
        (DisplayValue){"ROW_FILE_COUNT", DISPLAY_NUMBER, {.number = row ? row->file_count : 0}};
    values[99] = (DisplayValue){"ROW_HAS_DESCRIPTION",
                                DISPLAY_FLAG,
                                {.flag = row && row->description && *row->description}};
    const DisplayPeerView *peer = view->menu.peer;
    const char *login = peer ? peer->login : NULL;
    static const char padding[] = "            ";
    unsigned width = login ? terminal_text_width(login) : 0;
    values[100] =
        (DisplayValue){"PEER_CONNECTION", DISPLAY_NUMBER, {.number = peer ? peer->connection : 0}};
    values[101] =
        (DisplayValue){"PEER_NUMBER", DISPLAY_NUMBER, {.number = peer ? peer->number : 0}};
    values[102] = (DisplayValue){"PEER_LOGIN", DISPLAY_TEXT, {.text = login}};
    values[103] = (DisplayValue){"PEER_NAME", DISPLAY_TEXT, {.text = peer ? peer->name : NULL}};
    values[104] = (DisplayValue){"PEER_MEMO", DISPLAY_TEXT, {.text = peer ? peer->memo : NULL}};
    values[105] =
        (DisplayValue){"PEER_HAS_MEMO", DISPLAY_FLAG, {.flag = peer && peer->memo && *peer->memo}};
    values[106] = (DisplayValue){
        "PEER_ACCEPTS_TELEGRAM", DISPLAY_FLAG, {.flag = peer && peer->accepts_telegram}};
    values[107] = (DisplayValue){"PEER_IN_CHAT", DISPLAY_FLAG, {.flag = peer && peer->in_chat}};
    values[108] = (DisplayValue){
        "PEER_LOGIN_PAD", DISPLAY_TEXT, {.text = padding + (width < 12 ? width : 12)}};
    values[109] =
        (DisplayValue){"HAS_PEER_CHOICES", DISPLAY_FLAG, {.flag = view->menu.peer_choices}};
    const ConnectionSummary *connection = view->admin ? view->menu.admin_connection : NULL;
    static const char *const modes[] = {"BBS",    "EDITOR", "CHAT", "AUTH",
                                        "BINARY", "ZMODEM", "DOOR"};
    const char *mode = connection && (unsigned)connection->mode < sizeof(modes) / sizeof(*modes)
                           ? modes[connection->mode]
                           : NULL;
    const char *transport = connection ? (connection->telnet == 2 ? "SSH"
                                          : connection->telnet    ? "TELNET"
                                                                  : "RAW")
                                       : NULL;
    values[110] = (DisplayValue){
        "ADMIN_CONNECTION_ID", DISPLAY_NUMBER, {.number = connection ? connection->id : 0}};
    values[111] = (DisplayValue){
        "ADMIN_CONNECTION_LOGIN", DISPLAY_TEXT, {.text = connection ? connection->login : NULL}};
    values[112] = (DisplayValue){"ADMIN_CONNECTION_STATE", DISPLAY_TEXT, {.text = mode}};
    values[113] = (DisplayValue){"ADMIN_CONNECTION_TRANSPORT", DISPLAY_TEXT, {.text = transport}};
    values[114] = (DisplayValue){
        "ADMIN_CONNECTION_PEER",
        DISPLAY_TEXT,
        {.text = connection ? (*connection->peer ? connection->peer : "unknown") : NULL}};
    values[115] = (DisplayValue){"ADMIN_CONNECTION_SECONDS",
                                 DISPLAY_NUMBER,
                                 {.number = connection ? connection->elapsed : 0}};
    values[116] = (DisplayValue){
        "ADMIN_CONNECTION_IDLE", DISPLAY_NUMBER, {.number = connection ? connection->idle : 0}};
    values[117] = (DisplayValue){
        "ADMIN_CONNECTION_RX", DISPLAY_NUMBER, {.number = connection ? connection->rx : 0}};
    values[118] = (DisplayValue){
        "ADMIN_CONNECTION_TX", DISPLAY_NUMBER, {.number = connection ? connection->tx : 0}};
    values[119] = (DisplayValue){
        "ADMIN_CONNECTION_QUEUED", DISPLAY_NUMBER, {.number = connection ? connection->queued : 0}};
    values[120] = (DisplayValue){"ADMIN_CONNECTION_COLUMNS",
                                 DISPLAY_NUMBER,
                                 {.number = connection ? connection->columns : 0}};
    values[121] = (DisplayValue){
        "ADMIN_CONNECTION_ROWS", DISPLAY_NUMBER, {.number = connection ? connection->rows : 0}};
    values[122] = (DisplayValue){
        "ADMIN_TARGET", DISPLAY_NUMBER, {.number = view->admin ? view->menu.admin_target : 0}};
    values[123] = (DisplayValue){"ADMIN_DISCONNECTED",
                                 DISPLAY_FLAG,
                                 {.flag = view->admin && view->menu.admin_action == 'K'}};
    values[124] = (DisplayValue){"ADMIN_SHUTDOWN_SCHEDULED",
                                 DISPLAY_FLAG,
                                 {.flag = view->admin && view->menu.admin_action == 'S'}};
    values[125] = (DisplayValue){"ADMIN_SHUTDOWN_CANCELLED",
                                 DISPLAY_FLAG,
                                 {.flag = view->admin && view->menu.admin_action == 'C'}};
    const VaultBoard *file_board = view->menu.vault_board;
    values[126] =
        (DisplayValue){"VAULT_BOARD_PATH",
                       DISPLAY_TEXT,
                       {.text = file_board ? (*file_board->name ? file_board->name : "-") : NULL}};
    values[127] = (DisplayValue){
        "VAULT_BOARD_READ", DISPLAY_TEXT, {.text = file_board ? file_board->read : NULL}};
    values[128] = (DisplayValue){
        "VAULT_BOARD_UPLOAD", DISPLAY_TEXT, {.text = file_board ? file_board->upload : NULL}};
    values[129] = (DisplayValue){
        "VAULT_BOARD_NAME", DISPLAY_TEXT, {.text = file_board ? file_board->display : NULL}};
    values[130] = (DisplayValue){
        "VAULT_BOARD_SIGOP",
        DISPLAY_TEXT,
        {.text = file_board ? (*file_board->sigop ? file_board->sigop : "-") : NULL}};
    values[131] = (DisplayValue){
        "VAULT_BOARD_ORDER", DISPLAY_NUMBER, {.number = file_board ? file_board->order : 0}};
    values[132] = (DisplayValue){
        "VAULT_BOARD_KEEP", DISPLAY_NUMBER, {.number = file_board ? file_board->keep : 0}};
    values[133] = (DisplayValue){
        "VAULT_BOARD_IS_MENU", DISPLAY_FLAG, {.flag = file_board && file_board->menu}};
    values[134] = (DisplayValue){
        "VAULT_BOARD_LOCKED", DISPLAY_FLAG, {.flag = file_board && file_board->locked}};
    values[135] = (DisplayValue){
        "VAULT_BOARD_EXTENDED", DISPLAY_FLAG, {.flag = view->menu.vault_board_extended}};
    values[136] =
        (DisplayValue){"LIST_ROW_COUNT", DISPLAY_NUMBER, {.number = view->menu.row_count}};
    values[137] =
        (DisplayValue){"ROW_TRANSFER_DONE", DISPLAY_FLAG, {.flag = row && row->transfer_done}};
    values[138] = (DisplayValue){"ROW_COPY_DONE", DISPLAY_FLAG, {.flag = row && row->copy_done}};
    const DisplayTransferView *transfer = view->menu.transfer;
    values[139] = (DisplayValue){
        "TRANSFER_PROTOCOL", DISPLAY_TEXT, {.text = transfer ? transfer->protocol : NULL}};
    values[140] = (DisplayValue){
        "TRANSFER_NUMBER", DISPLAY_NUMBER, {.number = transfer ? transfer->number : 0}};
    values[141] = (DisplayValue){
        "TRANSFER_BYTES", DISPLAY_NUMBER, {.number = transfer ? transfer->bytes : 0}};
    values[142] = (DisplayValue){
        "TRANSFER_TOTAL_BYTES", DISPLAY_NUMBER, {.number = transfer ? transfer->total : 0}};
    values[143] = (DisplayValue){
        "TRANSFER_PERCENT", DISPLAY_NUMBER, {.number = transfer ? transfer->percent : 0}};
    values[144] = (DisplayValue){"LANGUAGE_LIST", DISPLAY_TEXT, {.text = view->menu.language_list}};
    values[145] =
        (DisplayValue){"SAVED_LANGUAGE", DISPLAY_TEXT, {.text = view->menu.saved_language}};
    values[146] = (DisplayValue){"THEME", DISPLAY_TEXT, {.text = display_theme_name(view->theme)}};
    values[147] = (DisplayValue){"NEWS_SELECT_BOARD", DISPLAY_FLAG, {.flag = reading->news_start}};
    values[148] =
        (DisplayValue){"NEWS_CAN_RESPOND", DISPLAY_FLAG, {.flag = reading->news_response}};
    values[149] =
        (DisplayValue){"NEWS_HAS_PREVIOUS", DISPLAY_FLAG, {.flag = reading->news_previous}};
    values[150] = (DisplayValue){"NEWS_HAS_BASE", DISPLAY_FLAG, {.flag = reading->news_base}};
    values[151] = (DisplayValue){"TALK_TARGET", DISPLAY_NUMBER, {.number = view->menu.talk_target}};
    values[152] =
        (DisplayValue){"EDITOR_CAN_DRAFT", DISPLAY_FLAG, {.flag = view->menu.editor_draft}};
    values[153] =
        (DisplayValue){"EDITOR_CAN_IMPORT", DISPLAY_FLAG, {.flag = view->menu.editor_import}};
    values[154] = (DisplayValue){
        "EDITOR_HAS_ATTACHMENTS", DISPLAY_FLAG, {.flag = view->menu.editor_attachments}};
    values[155] =
        (DisplayValue){"READ_SCOPE_BOARD", DISPLAY_NUMBER, {.number = reading->scope_board}};
    values[156] =
        (DisplayValue){"READ_HAS_SCOPE", DISPLAY_FLAG, {.flag = reading->scope_board != 0}};
    values[157] =
        (DisplayValue){"CONFERENCE_ROOM", DISPLAY_NUMBER, {.number = view->menu.conference_room}};
    values[158] = (DisplayValue){
        "IN_CONFERENCE_ROOM", DISPLAY_FLAG, {.flag = view->menu.conference_room != 0}};
    const MemberRights *rights = view->menu.rights;
    values[159] = (DisplayValue){"MAIL_NOTIFY_ON", DISPLAY_FLAG, {.flag = view->menu.mail_notify}};
    values[160] = (DisplayValue){
        "MEMBER_LEVEL", DISPLAY_NUMBER, {.number = rights ? (unsigned)rights->level : 0}};
    values[161] = (DisplayValue){"MEMBER_PENDING",
                                 DISPLAY_FLAG,
                                 {.flag = row && row->member
                                              ? row->member->state == MEMBER_STATE_PENDING
                                              : rights && rights->state == MEMBER_STATE_PENDING}};
    values[162] = (DisplayValue){"MEMBER_SUSPENDED",
                                 DISPLAY_FLAG,
                                 {.flag = row && row->member
                                              ? row->member->state == MEMBER_STATE_SUSPENDED
                                              : rights && rights->state == MEMBER_STATE_SUSPENDED}};
    values[163] = (DisplayValue){
        "APPLICATION_REJECTED", DISPLAY_FLAG, {.flag = view->menu.member_removal == 1}};
    values[164] = (DisplayValue){
        "APPLICATION_REMOVED", DISPLAY_FLAG, {.flag = view->menu.member_removal == 2}};
    values[165] =
        (DisplayValue){"MEMBER_RETIRED", DISPLAY_FLAG, {.flag = view->menu.member_removal == 3}};
    values[166] =
        (DisplayValue){"MEMBER_DELETED", DISPLAY_FLAG, {.flag = view->menu.member_removal == 4}};
    values[167] = (DisplayValue){"WIDE_MENU", DISPLAY_FLAG, {.flag = view->caps.width >= 79}};
    values[168] =
        (DisplayValue){"EDITOR_NUMBERS", DISPLAY_FLAG, {.flag = view->menu.editor_numbers}};
    const DisplayActivityView *activity = row ? row->activity : NULL;
    values[169] = (DisplayValue){"REPORT_TIMEZONE", DISPLAY_TEXT, {.text = list->timezone}};
    values[170] =
        (DisplayValue){"REPORT_EVENT", DISPLAY_NUMBER, {.number = activity ? activity->id : 0}};
    values[171] = (DisplayValue){
        "REPORT_CONNECTION", DISPLAY_NUMBER, {.number = activity ? activity->connection : 0}};
    values[172] = (DisplayValue){
        "REPORT_MEMBER", DISPLAY_NUMBER, {.number = activity ? activity->member : 0}};
    values[173] = (DisplayValue){
        "REPORT_SECONDS", DISPLAY_NUMBER, {.number = activity ? activity->seconds : 0}};
    values[174] =
        (DisplayValue){"REPORT_COUNT", DISPLAY_NUMBER, {.number = activity ? activity->count : 0}};
    values[175] =
        (DisplayValue){"REPORT_DATE", DISPLAY_TEXT, {.text = activity ? activity->date : NULL}};
    values[176] =
        (DisplayValue){"REPORT_LOGOUT", DISPLAY_TEXT, {.text = activity ? activity->logout : NULL}};
    values[177] = (DisplayValue){
        "REPORT_TRANSPORT", DISPLAY_TEXT, {.text = activity ? activity->transport : NULL}};
    values[178] =
        (DisplayValue){"REPORT_ONLINE", DISPLAY_FLAG, {.flag = activity && activity->online}};
    values[179] = (DisplayValue){
        "REPORT_IS_CONNECT", DISPLAY_FLAG, {.flag = activity && activity->event == 'C'}};
    values[180] = (DisplayValue){
        "REPORT_IS_LOGIN", DISPLAY_FLAG, {.flag = activity && activity->event == 'L'}};
    values[181] = (DisplayValue){
        "REPORT_IS_LOGOUT", DISPLAY_FLAG, {.flag = activity && activity->event == 'O'}};
    values[182] = (DisplayValue){
        "REPORT_IS_CRASH", DISPLAY_FLAG, {.flag = activity && activity->event == 'X'}};
    values[183] = (DisplayValue){"SEQUENCE_AT", DISPLAY_NUMBER, {.number = reading->sequence_at}};
    values[184] = (DisplayValue){"LIST_SIZE_LIMIT", DISPLAY_NUMBER, {.number = list->size_limit}};
    values[185] =
        (DisplayValue){"PREVIOUS_LOGIN", DISPLAY_TEXT, {.text = view->menu.previous_login}};
    values[186] = (DisplayValue){"CURRENT_LOGIN", DISPLAY_TEXT, {.text = view->menu.current_login}};
    values[187] = (DisplayValue){"HAS_UNREAD_MAIL", DISPLAY_FLAG, {.flag = view->menu.unread_mail}};
    values[188] =
        (DisplayValue){"DIRECTORY_PATH", DISPLAY_TEXT, {.text = view->menu.directory_path}};
    values[189] =
        (DisplayValue){"IS_DIRECTORY_INDEX", DISPLAY_FLAG, {.flag = view->menu.directory_index}};
    values[190] =
        (DisplayValue){"MANAGEMENT_LINE", DISPLAY_TEXT, {.text = view->menu.management_line}};
    values[191] = (DisplayValue){
        "MANAGEMENT_LINE_END", DISPLAY_FLAG, {.flag = view->menu.management_line_end}};
    values[192] =
        (DisplayValue){"DOWNLOAD_SEQUENCE", DISPLAY_NUMBER, {.number = row ? row->sequence : 0}};
    values[193] = (DisplayValue){"UI_NAME", DISPLAY_TEXT, {.text = view->ui}};
    values[194] = (DisplayValue){"UI_POLICY", DISPLAY_TEXT, {.text = view->menu.ui_policy}};
    values[195] = (DisplayValue){"DEFAULT_UI", DISPLAY_TEXT, {.text = view->menu.default_ui}};
    values[196] =
        (DisplayValue){"CAN_MANAGE_MENU", DISPLAY_FLAG, {.flag = view->admin || view->sigop}};
    values[197] = (DisplayValue){"CAN_CHOOSE_UI", DISPLAY_FLAG, {.flag = view->menu.ui_choice}};
    values[198] =
        (DisplayValue){"TITLE_EMPHASIS", DISPLAY_FLAG, {.flag = view->menu.title_emphasis}};
    values[199] = (DisplayValue){"PROMPT_AREA", DISPLAY_TEXT, {.text = view->menu.prompt_area}};
    values[200] = (DisplayValue){"PROMPT_USER", DISPLAY_TEXT, {.text = view->menu.prompt_user}};
    values[201] = (DisplayValue){"HAS_PROMPT_USER",
                                 DISPLAY_FLAG,
                                 {.flag = view->menu.prompt_user && *view->menu.prompt_user}};
    values[202] =
        (DisplayValue){"PROMPT_BOARD_ID", DISPLAY_NUMBER, {.number = view->menu.prompt_board_id}};
    values[203] =
        (DisplayValue){"PROMPT_BOARD_NAME", DISPLAY_TEXT, {.text = view->menu.prompt_board}};
    values[204] = (DisplayValue){"HAS_PROMPT_BOARD",
                                 DISPLAY_FLAG,
                                 {.flag = view->menu.prompt_board && *view->menu.prompt_board}};
    values[205] = (DisplayValue){
        "PROMPT_ARTICLE_ID", DISPLAY_NUMBER, {.number = view->menu.prompt_article_id}};
    values[206] = (DisplayValue){"HAS_PROMPT_AREA",
                                 DISPLAY_FLAG,
                                 {.flag = view->menu.prompt_area && *view->menu.prompt_area}};
    values[207] = (DisplayValue){"ARTICLE_ROOT_ID", DISPLAY_NUMBER, {.number = reading->root_id}};
    values[208] =
        (DisplayValue){"HAS_REPLY_PARENT", DISPLAY_FLAG, {.flag = row && row->parent != 0}};
    values[209] = (DisplayValue){"SCAN_LABEL", DISPLAY_TEXT, {.text = reading->scan_label}};
    values[210] = (DisplayValue){
        "HAS_SCAN_LABEL", DISPLAY_FLAG, {.flag = reading->scan_label && *reading->scan_label}};
    values[211] = (DisplayValue){"SCAN_INDEX_MODE", DISPLAY_FLAG, {.flag = reading->scan_index}};
    values[212] =
        (DisplayValue){"SCAN_FALLBACK_MODE", DISPLAY_FLAG, {.flag = reading->scan_fallback}};
    values[213] =
        (DisplayValue){"SESSION_SEQUENCE", DISPLAY_FLAG, {.flag = reading->session_sequence}};
    values[214] = (DisplayValue){"SCAN_AUTOMATIC", DISPLAY_FLAG, {.flag = reading->automatic}};
    values[215] = (DisplayValue){"TELEGRAM_TEXT", DISPLAY_TEXT, {.text = view->menu.telegram_text}};
    values[216] = (DisplayValue){"LINE_EDITOR", DISPLAY_FLAG, {.flag = view->menu.line_editor}};
    values[217] = (DisplayValue){"MENU_MODE", DISPLAY_TEXT, {.text = view->menu.menu_mode}};
    values[218] = (DisplayValue){"PAGER_ENABLED", DISPLAY_FLAG, {.flag = view->menu.pager_enabled}};
    values[219] =
        (DisplayValue){"TERM_COLUMNS", DISPLAY_NUMBER, {.number = view->menu.term_columns}};
    values[220] = (DisplayValue){"TERM_ROWS", DISPLAY_NUMBER, {.number = view->menu.term_rows}};
    const ArticleAuditRow *audit = row ? row->audit : NULL;
    values[221] =
        (DisplayValue){"AUDIT_FILTER_BY_ACTOR", DISPLAY_FLAG, {.flag = list->audit_actor != 0}};
    values[222] =
        (DisplayValue){"AUDIT_FILTER_ACTOR", DISPLAY_NUMBER, {.number = list->audit_actor}};
    values[223] =
        (DisplayValue){"ROW_HAS_DATE", DISPLAY_FLAG, {.flag = row && row->date && *row->date}};
    values[224] =
        (DisplayValue){"AUDIT_ACTOR", DISPLAY_NUMBER, {.number = audit ? audit->actor : 0}};
    values[225] =
        (DisplayValue){"AUDIT_BOARD", DISPLAY_NUMBER, {.number = audit ? audit->board : 0}};
    values[226] = (DisplayValue){"AUDIT_ON_BOARD", DISPLAY_FLAG, {.flag = audit && audit->board}};
    values[227] = (DisplayValue){
        "AUDIT_HIDE", DISPLAY_FLAG, {.flag = audit && audit->action == ARTICLE_AUDIT_HIDE}};
    values[228] = (DisplayValue){
        "AUDIT_RESTORE", DISPLAY_FLAG, {.flag = audit && audit->action == ARTICLE_AUDIT_RESTORE}};
    values[229] = (DisplayValue){
        "AUDIT_WITHDRAW", DISPLAY_FLAG, {.flag = audit && audit->action == ARTICLE_AUDIT_WITHDRAW}};
    values[230] = (DisplayValue){
        "AUDIT_RETITLE", DISPLAY_FLAG, {.flag = audit && audit->action == ARTICLE_AUDIT_RETITLE}};
    values[231] = (DisplayValue){
        "AUDIT_AUTHOR", DISPLAY_FLAG, {.flag = audit && audit->action == ARTICLE_AUDIT_AUTHOR}};
    values[232] = (DisplayValue){"AUDIT_CHAT_KICK",
                                 DISPLAY_FLAG,
                                 {.flag = audit && audit->action == ARTICLE_AUDIT_CHAT_KICK}};
    values[233] = (DisplayValue){
        "AUDIT_SUSPEND", DISPLAY_FLAG, {.flag = audit && audit->action == ARTICLE_AUDIT_SUSPEND}};
    values[234] = (DisplayValue){
        "AUDIT_RESUME", DISPLAY_FLAG, {.flag = audit && audit->action == ARTICLE_AUDIT_RESUME}};
    values[235] = (DisplayValue){"CHARSET_NAME", DISPLAY_TEXT, {.text = view->menu.charset_name}};
    values[236] = (DisplayValue){"CHARSET_LIST", DISPLAY_TEXT, {.text = view->menu.charset_list}};
    values[237] = (DisplayValue){"NOTICE_TEXT", DISPLAY_TEXT, {.text = view->menu.notice_text}};
    values[238] =
        (DisplayValue){"NOTICE_SECONDS", DISPLAY_NUMBER, {.number = view->menu.notice_seconds}};
    values[239] =
        (DisplayValue){"NOTICE_COUNT", DISPLAY_NUMBER, {.number = view->menu.notice_count}};
    values[240] =
        (DisplayValue){"UNREAD_BOARDS", DISPLAY_NUMBER, {.number = view->menu.unread_boards}};
    values[241] =
        (DisplayValue){"DRAFT_REVISION", DISPLAY_NUMBER, {.number = view->menu.draft_revision}};
    const BoardPolicySettings *options = view->menu.board_options;
    values[242] = (DisplayValue){"BOARD_MENU", DISPLAY_FLAG, {.flag = options ? options->menu : 0}};
    values[243] =
        (DisplayValue){"BOARD_ORDER", DISPLAY_NUMBER, {.number = options ? options->order : 0}};
    values[244] = (DisplayValue){
        "BOARD_MAX_ARTICLES", DISPLAY_NUMBER, {.number = options ? options->max_articles : 0}};
    values[245] = (DisplayValue){
        "BOARD_MAX_BYTES", DISPLAY_NUMBER, {.number = options ? options->max_bytes : 0}};
    values[246] = (DisplayValue){
        "BOARD_LOG_KEEP", DISPLAY_NUMBER, {.number = options ? options->log_keep : 0}};
    values[247] = (DisplayValue){
        "BOARD_PASSWORD_SET", DISPLAY_FLAG, {.flag = options ? options->password_set : 0}};
    values[248] = (DisplayValue){"AUTO_ID", DISPLAY_FLAG, {.flag = view->automatic_id}};
    values[249] =
        (DisplayValue){"REGISTRATION_CLOSED", DISPLAY_FLAG, {.flag = view->registration_closed}};
    values[250] = (DisplayValue){"ISSUED_ID", DISPLAY_TEXT, {.text = view->menu.issued_id}};
    for (size_t i = 0; i < sizeof(net_number_fields) / sizeof(net_number_fields[0]); i++) {
        const unsigned char *numbers = view->menu.net_numbers;
        values[NET_FIELD_START + i] =
            (DisplayValue){net_number_fields[i].name,
                           DISPLAY_NUMBER,
                           {.number = numbers ? numbers[net_number_fields[i].command] : 0}};
    }
}

void display_resources_free(DisplayResources *catalog) {
    if (!catalog)
        return;
    if (catalog->site) {
        size_t count = 2 * (catalog->ui_count + 1) * catalog->language_count * DISPLAY_SCREEN_COUNT;
        for (size_t i = 0; i < count; i++)
            free(catalog->site[i].source);
        free(catalog->site);
    }
    free(catalog);
}

static int resource_error(const char *root, const char *relative, unsigned line,
                          const char *error) {
    fprintf(stderr, "display resources: %s/%s:%u: %s\n", root, relative, line, error);
    return 0;
}

static int valid_root(const char *root) {
#ifdef _WIN32
    DWORD attrs = GetFileAttributesA(root);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) &&
           !(attrs & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    int fd = open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return 0;
    close(fd);
    return 1;
#endif
}

#ifdef _WIN32
static int read_resource(const char *root, const char *relative, char *bytes, size_t *size) {
    /* Windows is used for local tests too. Disallow traversal through junctions
     * or other reparse points, and rely on the administrator-controlled tree. */
    char path[4096];
    int n = snprintf(path, sizeof(path), "%s/%s", root, relative);
    if (n < 0 || (size_t)n >= sizeof(path))
        return -1;
    for (char *p = path + strlen(root);;) {
        char old = *p;
        *p = 0;
        DWORD attrs = GetFileAttributesA(path);
        *p = old;
        if (attrs == INVALID_FILE_ATTRIBUTES) {
            DWORD error = GetLastError();
            return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? 0 : -1;
        }
        if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) || !!(attrs & FILE_ATTRIBUTE_DIRECTORY) != !!old)
            return -1;
        if (!old)
            break;
        char *next = strchr(p + 1, '/');
        p = next ? next : path + n;
    }
    FILE *input = fopen(path, "rb");
    if (!input)
        return -1;
    *size = fread(bytes, 1, DISPLAY_SOURCE_MAX + 1, input);
    int error = ferror(input);
    if (fclose(input))
        error = 1;
    return error ? -1 : 1;
}
#else
static int read_resource(const char *root, const char *relative, char *bytes, size_t *size) {
    int parent = open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (parent < 0)
        return errno == ENOENT ? 0 : -1;
    const char *p = relative;
    const char *slash;
    while ((slash = strchr(p, '/'))) {
        char directory[32];
        size_t n = (size_t)(slash - p);
        if (n >= sizeof(directory)) {
            close(parent);
            return -1;
        }
        memcpy(directory, p, n);
        directory[n] = 0;
        int child = openat(parent, directory, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        int error = errno;
        close(parent);
        if (child < 0)
            return error == ENOENT ? 0 : -1;
        parent = child;
        p = slash + 1;
    }
    int fd = openat(parent, p, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    int error = errno;
    close(parent);
    if (fd < 0)
        return error == ENOENT ? 0 : -1;
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size > DISPLAY_SOURCE_MAX) {
        close(fd);
        return -1;
    }
    FILE *input = fdopen(fd, "rb");
    if (!input) {
        close(fd);
        return -1;
    }
    *size = fread(bytes, 1, DISPLAY_SOURCE_MAX + 1, input);
    error = ferror(input);
    if (fclose(input))
        error = 1;
    return error ? -1 : 1;
}
#endif

static size_t language_index(const DisplayResources *catalog, const char *code) {
    size_t i = 0;
    while (i < catalog->language_count && strcmp(catalog->languages[i].code, code))
        i++;
    return i;
}

static int add_language(DisplayResources *catalog, const char *code, int selectable) {
    size_t index = language_index(catalog, code);
    if (index == catalog->language_count) {
        if (index == DISPLAY_LANGUAGE_MAX)
            return 0;
        strcpy(catalog->languages[index].code, code);
        catalog->language_count++;
    }
    if (selectable)
        catalog->languages[index].selectable = 1;
    return 1;
}

int display_language_tag(const char *tag, char code[DISPLAY_LANGUAGE_SIZE]) {
    return locale_tag_normalize(tag, strlen(tag), code);
}

int display_language_select(const DisplayResources *catalog, const char *tag,
                            char code[DISPLAY_LANGUAGE_SIZE]) {
    char normalized[DISPLAY_LANGUAGE_SIZE];
    if (!display_language_tag(tag, normalized))
        return 0;
    if (strcmp(normalized, "ja") && strcmp(normalized, "en")) {
        if (!catalog)
            return 0;
        size_t index = language_index(catalog, normalized);
        if (index == catalog->language_count || !catalog->languages[index].selectable)
            return 0;
    }
    strcpy(code, normalized);
    return 1;
}

size_t display_language_list(const DisplayResources *catalog,
                             const char *codes[DISPLAY_LANGUAGE_MAX]) {
    if (!catalog) {
        codes[0] = "ja";
        codes[1] = "en";
        return 2;
    }
    size_t count = 0;
    for (size_t i = 0; i < catalog->language_count; i++)
        if (catalog->languages[i].selectable)
            codes[count++] = catalog->languages[i].code;
    return count;
}

static size_t line_length(const char *p, size_t remaining) {
    size_t n = 0;
    while (n < remaining && p[n] != '\n' && p[n] != '\r')
        n++;
    return n;
}

static size_t next_line(const char *p, size_t n, size_t remaining) {
    if (n == remaining)
        return n;
    return n + (p[n] == '\r' && n + 1 < remaining && p[n + 1] == '\n' ? 2 : 1);
}

static int load_languages(DisplayResources *catalog, const char *root) {
    char bytes[DISPLAY_SOURCE_MAX + 1];
    size_t length = 0;
    const char *file = "languages.txt";
    int result = read_resource(root, file, bytes, &length);
    if (result < 0 || length > DISPLAY_SOURCE_MAX)
        return resource_error(root, file, 1, "unreadable, oversized or unsafe file");
    if (!result)
        return 1;
    uint32_t seen = 0;
    unsigned line = 1;
    for (size_t pos = 0; pos < length; line++) {
        size_t n = line_length(bytes + pos, length - pos);
        if (n && bytes[pos] != '#') {
            char code[DISPLAY_LANGUAGE_SIZE];
            if (!locale_tag_normalize(bytes + pos, n, code))
                return resource_error(root, file, line, "invalid language tag");
            size_t index = language_index(catalog, code);
            if (index >= DISPLAY_LANGUAGE_MAX)
                return resource_error(root, file, line, "too many languages");
            uint32_t bit = (uint32_t)1 << index;
            if (seen & bit)
                return resource_error(root, file, line, "duplicate language tag");
            seen |= bit;
            if (!add_language(catalog, code, 1))
                return resource_error(root, file, line, "too many languages");
            char *parent;
            while ((parent = strrchr(code, '-'))) {
                *parent = 0;
                if (!add_language(catalog, code, 0))
                    return resource_error(root, file, line, "too many languages and parents");
            }
        }
        pos += next_line(bytes + pos, n, length - pos);
    }
    return 1;
}

static int load_palette(DisplayPalette *palette, const char *root, const char *relative) {
    char bytes[DISPLAY_SOURCE_MAX + 1];
    size_t length = 0;
    int read = read_resource(root, relative, bytes, &length);
    if (read < 0 || length > 256)
        return resource_error(root, relative, 1, "unreadable, oversized or unsafe palette");
    if (!read)
        return 1;
    unsigned seen = 0, line = 1;
    for (size_t pos = 0; pos < length; line++) {
        const char *row = bytes + pos;
        size_t size = line_length(row, length - pos);
        if (size && *row != '#') {
            const char *sep = memchr(row, '=', size);
            int role = sep ? display_style_role(row, (size_t)(sep - row)) : -1;
            if (role < 0)
                return resource_error(root, relative, line, "unknown palette role");
            unsigned bit = 1u << role;
            if (seen & bit)
                return resource_error(root, relative, line, "duplicate palette role");
            seen |= bit;
            size_t digits = (size_t)(row + size - sep - 1);
            unsigned code = 0;
            if (digits == 2 && sep[1] >= '0' && sep[1] <= '9' && sep[2] >= '0' && sep[2] <= '9')
                code = (unsigned)(sep[1] - '0') * 10 + (unsigned)(sep[2] - '0');
            if (!((digits == 1 && sep[1] == '0') || (code >= 30 && code <= 37) ||
                  (code >= 90 && code <= 97)))
                return resource_error(root, relative, line,
                                      "expected foreground SGR 0, 30..37 or 90..97");
            palette->foreground[role] = (unsigned char)code;
        }
        pos += next_line(row, size, length - pos);
    }
    return 1;
}

static int store_template(DisplayResources *catalog, DisplayResource *item, const char *root,
                          const char *relative, const char *bytes, size_t length, unsigned line,
                          int message, DisplayScreen screen) {
    DisplayValue schema[FIELD_COUNT];
    fields(&(DisplayContext){0}, schema);
    DisplayError error;
    const char *required =
        (screen == DISPLAY_GUIDE_REG_ACTIVE || screen == DISPLAY_GUIDE_REG_PENDING ||
         screen == DISPLAY_GUIDE_REG_RESERVED)
            ? "ISSUED_ID"
            : NULL;
    if (!display_template_validate_required(bytes, length, schema, FIELD_COUNT, required, &error))
        return resource_error(root, relative, line + error.line - 1, error.message);
    size_t size = length + 1 + (size_t)message;
    if (size > MAX_CATALOG_BYTES - catalog->bytes)
        return resource_error(root, relative, line, "combined resource size limit exceeded");
    item->source = malloc(size);
    if (!item->source)
        return resource_error(root, relative, line, "could not allocate resource");
    memcpy(item->source, bytes, length);
    if (message)
        item->source[length++] = '\n';
    item->source[length] = 0;
    item->length = length;
    catalog->bytes += size;
    return 1;
}

static int panel_definition(DisplayScreen screen) {
    return (screen >= DISPLAY_PANEL_MAIL && screen <= DISPLAY_PANEL_MAIN) ||
           (screen >= DISPLAY_PANEL_KT_MAIN && screen <= DISPLAY_PANEL_KT_CHAT) ||
           screen == DISPLAY_PANEL_BIG_MAIN || screen == DISPLAY_PANEL_BIG_SETTINGS;
}

/* Only fixed display text and boolean conditions may form cells. */
static int valid_panel(const char *root, const char *path, const char *data, size_t size) {
    if (!size)
        return resource_error(root, path, 1, "missing panel heading");
    unsigned line = 1;
    for (size_t pos = 0; pos < size; line++) {
        const char *row = data + pos;
        size_t n = line_length(row, size - pos), separators = 0;
        if (line > 48)
            return resource_error(root, path, line, "too many panel rows");
        for (size_t i = 0; i < n; i++) {
            if (row[i] == '$' && i + 1 < n && row[i + 1] == '{')
                return resource_error(root, path, line,
                                      "panel rows accept flags, not value interpolation");
            if (row[i] == '@') {
                const char *end = memchr(row + i + 1, '@', n - i - 1);
                if (!end)
                    return resource_error(root, path, line, "unterminated panel condition");
                size_t len = (size_t)(end - (row + i + 1));
                if (!(len >= 3 && !memcmp(row + i + 1, "IF ", 3)) &&
                    !(len == 4 && !memcmp(row + i + 1, "ELSE", 4)) &&
                    !(len == 5 && !memcmp(row + i + 1, "ENDIF", 5)))
                    return resource_error(root, path, line, "expected IF, ELSE or ENDIF");
                i = (size_t)(end - row);
            } else if (row[i] == '~')
                separators++;
        }
        if (line == 1 && (!n || n > 160 || separators))
            return resource_error(root, path, line, "invalid panel heading");
        if (line > 1 && n && !(n == 1 && row[0] == '-') && separators != 1 && separators != 3)
            return resource_error(root, path, line, "expected one or two key~label pairs");
        pos += next_line(row, n, size - pos);
    }
    return 1;
}

static int load_resource(DisplayResources *catalog, const char *root, const char *directory,
                         size_t layer, size_t ui, size_t lang, DisplayScreen screen, int stock_only,
                         const char *catalog_file) {
    int messages = files[screen] == NULL;
    char relative[128], bytes[DISPLAY_SOURCE_MAX + 1];
    int n = snprintf(relative, sizeof(relative), "%s/%s/%s", directory,
                     catalog->languages[lang].code, messages ? catalog_file : files[screen]);
    if (n < 0 || (size_t)n >= sizeof(relative))
        return 0;
    size_t length = 0;
    int read = read_resource(root, relative, bytes, &length);
    if (read < 0 || length > DISPLAY_SOURCE_MAX)
        return resource_error(root, relative, 1, "unreadable, oversized or unsafe file");
    if (!read)
        return 1;
    if (screen >= DISPLAY_GREETING_00 && screen <= DISPLAY_GREETING_23 &&
        (!length || (length == 3 && !memcmp(bytes, "\xef\xbb\xbf", 3))))
        return 1;
    if (panel_definition(screen) && !valid_panel(root, relative, bytes, length))
        return 0;
    if (!messages)
        return store_template(catalog, slot(catalog, layer, ui, lang, screen), root, relative,
                              bytes, length, 1, 0, screen);
    unsigned line = 1;
    for (size_t pos = 0; pos < length; line++) {
        const char *row = bytes + pos;
        size_t size = line_length(row, length - pos);
        if (size && *row != '#') {
            const char *separator = memchr(row, '=', size);
            if (!separator)
                return resource_error(root, relative, line, "expected MESSAGE_ID=template");
            size_t key_length = (size_t)(separator - row), id = 0;
            while (id < sizeof(message_names) / sizeof(*message_names)) {
                if (strlen(message_names[id]) == key_length &&
                    !memcmp(message_names[id], row, key_length))
                    break;
                id++;
            }
            if (id == sizeof(message_names) / sizeof(*message_names))
                return resource_error(root, relative, line, "unknown message ID");
            DisplayScreen which = (DisplayScreen)(DISPLAY_LANGUAGE_CHANGED + id);
            if (stock_only && which >= DISPLAY_ERROR_COMMAND && which <= DISPLAY_ERROR_FEATURE) {
                pos += next_line(row, size, length - pos);
                continue;
            }
            DisplayResource *item = slot(catalog, layer, ui, lang, which);
            if (item->source)
                return resource_error(root, relative, line, "duplicate message ID");
            if (!store_template(catalog, item, root, relative, separator + 1, size - key_length - 1,
                                line, 1, which))
                return 0;
        }
        pos += next_line(row, size, length - pos);
    }
    return 1;
}

/* Load these shared defaults only into adapters which use them without an
 * explicit display directory. Other adapters retain their own stock policy. */
static int shared_stock_menu(const char *ui, DisplayScreen screen) {
    if (strcmp(ui, "rtbbs") && ((screen >= DISPLAY_WIRE_IN && screen <= DISPLAY_CHAT_LEFT) ||
                                screen == DISPLAY_ONLINE_ROW))
        return 1;
    if ((screen >= DISPLAY_NOTE_CONTENT_HEADING && screen <= DISPLAY_SCAN_SEQUENCE_NOTICE) ||
        (screen == DISPLAY_SCAN_BOARD_TARGET && !strcmp(ui, "wwiv")))
        return 1;
    if (screen == DISPLAY_CHARSET_HELP || screen == DISPLAY_CHARSET_LIST ||
        screen == DISPLAY_TRANSFER_PROGRESS || screen == DISPLAY_TRANSFER_UNAVAILABLE)
        return 1;
    if (screen >= DISPLAY_ADMIN_CONNECTIONS_HEADING && screen <= DISPLAY_ADMIN_CONNECTIONS_FOOTER)
        return !strcmp(ui, "rtbbs");
    if (screen == DISPLAY_NET_PREVIEW_HEADING)
        return !strcmp(ui, "net-cock");
    if ((screen == DISPLAY_EDITOR_NEXT_LINE || screen == DISPLAY_BOARD_ENTER_HEADING) &&
        strcmp(ui, "rtbbs"))
        return 1;
    if (screen >= DISPLAY_SESSION_DOOR && screen <= DISPLAY_SESSION_IDLE_CLOSED)
        return 1;
    if (screen == DISPLAY_GAME_ROW || screen == DISPLAY_GAME_EMPTY ||
        (screen >= DISPLAY_PROFILE_MEMBER_ROW && screen <= DISPLAY_TOPIC_NEXT_ALL))
        return 1;
    if (strcmp(ui, "rtbbs") &&
        ((screen >= DISPLAY_BOARD_LIST_HEADING && screen <= DISPLAY_ARTICLE_LIST_FOOTER) ||
         (screen >= DISPLAY_FILES_HEADING && screen <= DISPLAY_DIRECTORIES_FOOTER)))
        return 1;
    if ((!strcmp(ui, "vs") || !strcmp(ui, "net-cock") || !strcmp(ui, "erika-k")) &&
        screen >= DISPLAY_PEERS_HEADING && screen <= DISPLAY_PEERS_FOOTER)
        return 1;
    if (strcmp(ui, "rtbbs") &&
        ((screen >= DISPLAY_CONFERENCE_INPUT_LIMIT && screen <= DISPLAY_CONFERENCE_STORAGE_ERROR) ||
         (screen >= DISPLAY_TRANSFER_COMPLETE && screen <= DISPLAY_TRANSFER_PERSONAL_FAILED)))
        return 1;
    if (strcmp(ui, "rtbbs") &&
        ((screen >= DISPLAY_CONFERENCE_ROOM_ROW && screen <= DISPLAY_CONFERENCE_SEEN) ||
         (screen >= DISPLAY_SCAN_HEADING && screen <= DISPLAY_SCAN_FOOTER) ||
         (screen >= DISPLAY_MAIL_LIST_HEADING && screen <= DISPLAY_MAIL_FILES_FOOTER) ||
         screen == DISPLAY_MAIL_LIST_FOOTER || screen == DISPLAY_MAIL_MESSAGE_ATTACHMENT ||
         screen == DISPLAY_FILE_DETAIL))
        return 1;
    if (!strcmp(ui, "erika-k") &&
        (screen == DISPLAY_APPEND_HEADING || screen == DISPLAY_APPEND_END))
        return 1;
    if (screen >= DISPLAY_MMM_SIGNED_IN && screen <= DISPLAY_MMM_TERMINAL_SIZE)
        return strcmp(ui, "rtbbs") != 0;
    if (screen == DISPLAY_PERSONAL_FILE_USAGE)
        return !strcmp(ui, "mmm") || !strcmp(ui, "mash");
    if (screen == DISPLAY_RUNTIME_VERSION)
        return !strcmp(ui, "wwiv") || !strcmp(ui, "mash") || !strcmp(ui, "net-cock") ||
               !strcmp(ui, "vs") || !strcmp(ui, "ktbbs");
    if (screen == DISPLAY_MANAGEMENT_MENU)
        return strcmp(ui, "mmm") != 0;
    if (screen == DISPLAY_AUTH_PASSWORD_RETRY)
        return !strcmp(ui, "wani-bbs") || !strcmp(ui, "net-cock");
    if (strcmp(ui, "rtbbs") &&
        ((screen >= DISPLAY_TRANSFER_READY && screen <= DISPLAY_TRANSFER_BATCH_RECEIVE_READY) ||
         screen == DISPLAY_TRANSFER_PERSONAL_READY))
        return 1;
    return !strcmp(ui, "net-cock") && screen >= DISPLAY_TRANSFER_COMPLETE &&
           screen <= DISPLAY_TRANSFER_BATCH_COMPLETE;
}

static int shared_area_prompt(DisplayScreen screen) {
    return screen == DISPLAY_READER_MORE || screen == DISPLAY_MAIN_PROMPT ||
           screen == DISPLAY_BOARD_SELECT_PROMPT || screen == DISPLAY_BOARD_AREA_PROMPT ||
           screen == DISPLAY_ARTICLE_INDEX_PROMPT || screen == DISPLAY_READER_PROMPT ||
           screen == DISPLAY_MAIL_PROMPT || screen == DISPLAY_VAULT_PROMPT ||
           screen == DISPLAY_CHAT_PROMPT || screen == DISPLAY_SETTINGS_PROMPT ||
           screen == DISPLAY_GAME_PROMPT || screen == DISPLAY_TRAVERSAL_PROMPT ||
           screen == DISPLAY_MANAGE_PROMPT || screen == DISPLAY_EXTENSIONS_PROMPT ||
           screen == DISPLAY_ID_PROMPT;
}

static int stock_menu(const char *ui, DisplayScreen screen) {
    if (!strcmp(ui, "common") &&
        (screen == DISPLAY_ACTIVITY_LOG_HEADING || screen == DISPLAY_ACTIVITY_LOG_ROW ||
         screen == DISPLAY_ACTIVITY_STATS || screen == DISPLAY_ACTIVITY_FOOTER ||
         screen == DISPLAY_GUIDE_RT_HISTORY_EMPTY))
        return 1;
    if (screen == DISPLAY_MANAGE_RESULT)
        return !strcmp(ui, "common") || !strcmp(ui, "wani-bbs");
    if (screen <= DISPLAY_SYSINFO)
        return !strcmp(ui, "common");
    if (!strcmp(ui, "common"))
        return (screen >= DISPLAY_DIALOG_PASSWORD_CHANGED &&
                screen <= DISPLAY_DIALOG_WWIV_NEWS_COMPLETE) ||
               screen == DISPLAY_PANEL_MANAGEMENT ||
               (screen >= DISPLAY_SHARED_LOGIN_PROMPT && screen <= DISPLAY_SHARED_MANAGE) ||
               screen == DISPLAY_CONFERENCE_PROMPT || screen == DISPLAY_AUTH_PASSWORD_PROMPT ||
               (screen >= DISPLAY_UI_HINT && screen <= DISPLAY_LN_VAULT) ||
               screen == DISPLAY_TALK_MENU || screen == DISPLAY_BOARD_LIST_FOOTER;
    if (!strcmp(ui, "ktbbs"))
        return screen == DISPLAY_KT_ARTICLE_COUNT || shared_area_prompt(screen) ||
               screen == DISPLAY_UI_HELP_DETAILS ||
               (screen >= DISPLAY_PANEL_KT_MAIN && screen <= DISPLAY_PANEL_KT_CHAT) ||
               (screen >= DISPLAY_KT_ARTICLE_BOARD && screen <= DISPLAY_KT_FILE_NEWS) ||
               screen == DISPLAY_DIALOG_NEWS_DATE || screen == DISPLAY_DIALOG_MAIL_TO ||
               screen == DISPLAY_DIALOG_TELEGRAM_TEXT || screen == DISPLAY_WITHDRAW_CONFIRM ||
               screen == DISPLAY_EDITOR_TITLE_CONFIRM || screen == DISPLAY_EDITOR_BODY_PROMPT ||
               screen == DISPLAY_EDITOR_PROMPT || screen == DISPLAY_DIALOG_NEWS_CONTINUE ||
               screen == DISPLAY_CONFERENCE_PROMPT || screen == DISPLAY_KT_ENTER_PROMPT ||
               screen == DISPLAY_SIGN_IN_MENU || screen == DISPLAY_KT_ENTER_MENU ||
               screen == DISPLAY_EXTENSIONS_MENU || screen == DISPLAY_NEWS_MENU ||
               screen == DISPLAY_EDITOR_HELP || screen == DISPLAY_KT_TITLE_CHOICE ||
               screen == DISPLAY_KT_TRANSFER_DIRECTION || screen == DISPLAY_KT_DATE_FORMAT ||
               screen == DISPLAY_KT_FILE_DATE_REQUIRED || screen == DISPLAY_KT_MAIL_END ||
               screen == DISPLAY_KT_ARTICLE_END || screen == DISPLAY_KT_FIRST_ARTICLE ||
               screen == DISPLAY_KT_MAIL_SCOPE_HELP;
    if (!strcmp(ui, "big-model"))
        return shared_area_prompt(screen) || screen == DISPLAY_PANEL_BIG_MAIN ||
               screen == DISPLAY_PANEL_BIG_SETTINGS || screen == DISPLAY_UI_HELP_DETAILS ||
               screen == DISPLAY_BIG_MAIN_GUIDE || screen == DISPLAY_BIG_SETTINGS_GUIDE ||
               screen == DISPLAY_SIGN_IN_MENU || screen == DISPLAY_BOARD_LIST ||
               screen == DISPLAY_BOARD_MENU || screen == DISPLAY_READER_MENU ||
               screen == DISPLAY_NEWS_MENU || screen == DISPLAY_MAIL_MENU ||
               screen == DISPLAY_FILES_MENU || screen == DISPLAY_CHAT_MENU ||
               screen == DISPLAY_GAMES_MENU || screen == DISPLAY_BIG_TELEGRAM_RECIPIENT ||
               screen == DISPLAY_DIALOG_TELEGRAM_TEXT || screen == DISPLAY_AUTH_PASSWORD_CURRENT ||
               screen == DISPLAY_AUTH_PASSWORD_NEW || screen == DISPLAY_AUTH_PASSWORD_CONFIRM ||
               screen == DISPLAY_AUTH_PASSWORD_CHANGE_FAILED ||
               screen == DISPLAY_DIALOG_NEWS_DATE || screen == DISPLAY_BIG_TELEGRAM_LIMIT ||
               screen == DISPLAY_BIG_SCAN_DEFAULT || screen == DISPLAY_BIG_SCAN_EMPTY ||
               screen == DISPLAY_BIG_READ_FIRST || screen == DISPLAY_BIG_READ_LAST ||
               screen == DISPLAY_BIG_LIST_END || screen == DISPLAY_SUBSCRIPTION_ROW ||
               screen == DISPLAY_PEERS_HEADING || screen == DISPLAY_PEER_ROW ||
               screen == DISPLAY_PEERS_FOOTER || screen == DISPLAY_EXTENSIONS_MENU;
    if (!strcmp(ui, "mmm"))
        return panel_definition(screen) || screen == DISPLAY_MMM_SELECTOR_KEY ||
               screen == DISPLAY_MMM_SETTINGS_HELP || screen == DISPLAY_TALK_MENU ||
               screen == DISPLAY_ARTICLE_INDEX_MENU || screen == DISPLAY_READER_MENU ||
               screen == DISPLAY_NEWS_MENU;
    if (!strcmp(ui, "mash"))
        return screen == DISPLAY_MASH_COMMAND_LIST || screen == DISPLAY_MAIN_MENU ||
               screen == DISPLAY_BOARD_LIST || screen == DISPLAY_BOARD_MENU ||
               screen == DISPLAY_ARTICLE_INDEX_MENU || screen == DISPLAY_READER_MENU ||
               screen == DISPLAY_MAIL_MENU || screen == DISPLAY_FILES_MENU ||
               screen == DISPLAY_CHAT_MENU || screen == DISPLAY_SETTINGS_MENU ||
               screen == DISPLAY_GAMES_MENU || screen == DISPLAY_MASH_ONLINE_MENU ||
               screen == DISPLAY_MASH_ONLINE_PROMPT || screen == DISPLAY_NEWS_MENU;
    if (!strcmp(ui, "rtbbs"))
        return screen == DISPLAY_EDITOR_PROMPT || screen == DISPLAY_EDITOR_NEXT_LINE ||
               screen == DISPLAY_RTBBS_HELP_UNKNOWN || screen == DISPLAY_HELP_INDEX ||
               screen == DISPLAY_HELP_SIGOP ||
               (screen >= DISPLAY_HELP_READ && screen <= DISPLAY_HELP_EDITOR) ||
               (screen >= DISPLAY_HELP_ADMIN_CONNECTIONS && screen <= DISPLAY_HELP_ADMIN_STORAGE) ||
               screen == DISPLAY_VAULT_SETTINGS || screen == DISPLAY_VAULT_OPTIONS ||
               screen == DISPLAY_ADMIN_CONTROL_RESULT ||
               (screen >= DISPLAY_BOARD_OPTIONS_SAVED && screen <= DISPLAY_BOARD_TREE_DELETED) ||
               (screen >= DISPLAY_RTBBS_MEMBER_RIGHTS && screen <= DISPLAY_RTBBS_MEMBER_REMOVED) ||
               (screen >= DISPLAY_RTBBS_APPLICATION_DETAIL &&
                screen <= DISPLAY_RTBBS_BOARD_OPTIONS) ||
               screen == DISPLAY_SCAN_CONTINUE || screen == DISPLAY_MAIL_SCAN_END ||
               (screen >= DISPLAY_VAULT_AUDIT_HEADING && screen <= DISPLAY_VAULT_AUDIT_FOOTER) ||
               (screen >= DISPLAY_EDIT_ARTICLE_HEADER && screen <= DISPLAY_DIALOG_PAGE_ROWS) ||
               (screen >= DISPLAY_RTBBS_APPLICATIONS_HEADING &&
                screen <= DISPLAY_RTBBS_APPLICATIONS_FOOTER) ||
               screen == DISPLAY_RTBBS_MAIL_DATE || screen == DISPLAY_READER_MORE ||
               (screen >= DISPLAY_WIRE_IN && screen <= DISPLAY_CHAT_LEFT) ||
               (screen >= DISPLAY_RT_CHAT_RECEIVE && screen <= DISPLAY_RT_EDITOR_EXISTING_LINE) ||
               screen == DISPLAY_ONLINE_ROW || screen == DISPLAY_ONLINE_END ||
               screen == DISPLAY_RUNTIME_VERSION || screen == DISPLAY_CHAT_PROMPT ||
               (screen >= DISPLAY_TALK_SELECT && screen <= DISPLAY_TALK_OPEN) ||
               screen == DISPLAY_REGISTER_FIELD || screen == DISPLAY_RT_SETTINGS_SUMMARY ||
               (screen >= DISPLAY_RT_CHECK_MANUAL && screen <= DISPLAY_RT_VCATEGORIES_HINT) ||
               (screen >= DISPLAY_RT_INPUT_LOCATION && screen <= DISPLAY_RT_PREVIEW_END_TEXT) ||
               screen == DISPLAY_EDITOR_BODY_PROMPT || screen == DISPLAY_AUTH_APPLICATION_CONFIRM ||
               screen == DISPLAY_AUTH_APPLICATION_REVIEW || screen == DISPLAY_CHAT_EXIT ||
               screen == DISPLAY_CHAT_MENU || screen == DISPLAY_EDITOR_RECEIVE_COMPLETE ||
               screen == DISPLAY_EDITOR_SEARCH_PROMPT || screen == DISPLAY_RTBBS_MAIL_CLOSED ||
               screen == DISPLAY_TALK_END || screen == DISPLAY_TALK_OUTSIDE_END ||
               (screen >= DISPLAY_PROFILE_FIELD_INPUT && screen <= DISPLAY_PROFILE_FIELD_ROW) ||
               screen == DISPLAY_AUTH_PASSWORD_PROMPT || screen == DISPLAY_FILE_ACTION ||
               screen == DISPLAY_FILE_DESCRIPTION || screen == DISPLAY_FILE_DELETE ||
               screen == DISPLAY_FILE_BATCH_MENU || screen == DISPLAY_BATCH_FILE_ID ||
               screen == DISPLAY_BATCH_MATCH || screen == DISPLAY_BATCH_CLEAR ||
               screen == DISPLAY_BATCH_COPY || screen == DISPLAY_VAULT_DATE ||
               screen == DISPLAY_VAULT_DOWNLOAD || screen == DISPLAY_VAULT_UPLOAD ||
               screen == DISPLAY_TRANSFER_PROTOCOL || screen == DISPLAY_TRANSFER_FILENAME ||
               screen == DISPLAY_TRANSFER_SIZE || screen == DISPLAY_VAULT_PROMPT ||
               screen == DISPLAY_GAME_PROMPT || screen == DISPLAY_GATHER_MORE ||
               screen == DISPLAY_GATHER_PROMPT || screen == DISPLAY_FILE_BOARD_GUIDE_EDIT ||
               screen == DISPLAY_BATCH_STATUS || screen == DISPLAY_BATCH_STATUS_ROW ||
               screen == DISPLAY_TRANSFER_BATCH_ERROR ||
               screen == DISPLAY_TRANSFER_BATCH_COMPLETE || screen == DISPLAY_VAULT_UPDATED ||
               (screen >= DISPLAY_RTBBS_FILE_COPIED && screen <= DISPLAY_RT_MENU_SIGOP_HINT) ||
               (screen >= DISPLAY_DOWNLOAD_HISTORY_HEADING && screen <= DISPLAY_DOWNLOAD_FOOTER) ||
               (screen >= DISPLAY_ACTIVITY_LOG_HEADING && screen <= DISPLAY_ACTIVITY_STATS) ||
               screen == DISPLAY_BOARD_HISTORY_HEADING || screen == DISPLAY_BOARD_HISTORY_ROW ||
               screen == DISPLAY_EDITOR_CONFIRM_PROMPT || screen == DISPLAY_EDITOR_CLEAR_BUFFER ||
               screen == DISPLAY_EDITOR_RECEIVE_QUIET || screen == DISPLAY_EDITOR_RECEIVE_EDIT ||
               screen == DISPLAY_EDITOR_SEARCH_MATCHES || screen == DISPLAY_BOARD_HISTORY_FOOTER ||
               screen == DISPLAY_EDITOR_MODE_LINE || screen == DISPLAY_EDITOR_MODE_BETA ||
               screen == DISPLAY_EDITOR_NUMBERING || screen == DISPLAY_EDITOR_MEMO_PROMPT ||
               screen == DISPLAY_EDITOR_RETRY_CONFIRM || screen == DISPLAY_RTBBS_MAIL_ATTACHED;
    if (!strcmp(ui, "erika-k"))
        return screen == DISPLAY_ERIKA_BOARD_SELECTED || screen == DISPLAY_ERIKA_SCAN_ROW ||
               screen == DISPLAY_ACTIVITY_TABLE_ROW || screen == DISPLAY_ERIKA_PREVIOUS_ACCESS ||
               screen == DISPLAY_ERIKA_INCOMING_TELEGRAM ||
               screen == DISPLAY_HEADING_ERIKA_K_ACCESS_LOG || screen == DISPLAY_MAIN_MENU ||
               screen == DISPLAY_APPEND_PROMPT || screen == DISPLAY_ARTICLE_INDEX_MENU ||
               screen == DISPLAY_ARTICLE_INDEX_PROMPT || screen == DISPLAY_AUTH_PASSWORD_CONFIRM ||
               screen == DISPLAY_AUTH_PASSWORD_CURRENT || screen == DISPLAY_AUTH_PASSWORD_NEW ||
               screen == DISPLAY_AUTH_PASSWORD_PROMPT || screen == DISPLAY_BOARD_AREA_PROMPT ||
               screen == DISPLAY_BOARD_LIST || screen == DISPLAY_BOARD_MENU ||
               screen == DISPLAY_BOARD_SELECT_PROMPT || screen == DISPLAY_CHAT_MENU ||
               screen == DISPLAY_CHAT_PROMPT || screen == DISPLAY_CHAT_ROOM_MENU ||
               screen == DISPLAY_CONFERENCE_PROMPT || screen == DISPLAY_DELETE_CONFIRM ||
               screen == DISPLAY_DIALOG_CHAT_ROOM || screen == DISPLAY_DIALOG_MAIL_TO ||
               screen == DISPLAY_DIALOG_TELEGRAM_TEXT || screen == DISPLAY_EDITOR_BODY_PROMPT ||
               screen == DISPLAY_EDITOR_HELP || screen == DISPLAY_EDITOR_PROMPT ||
               screen == DISPLAY_EDITOR_TITLE_PROMPT || screen == DISPLAY_FILES_MENU ||
               screen == DISPLAY_GAMES_MENU || screen == DISPLAY_GAME_PROMPT ||
               screen == DISPLAY_ID_PROMPT || screen == DISPLAY_MAIL_MENU ||
               screen == DISPLAY_MAIL_PROMPT || screen == DISPLAY_MAIN_PROMPT ||
               screen == DISPLAY_MANAGE_PROMPT || screen == DISPLAY_READER_MENU ||
               screen == DISPLAY_READER_PROMPT || screen == DISPLAY_REGISTER_ID_PROMPT ||
               screen == DISPLAY_REGISTRATION_HINT || screen == DISPLAY_SETTINGS_MENU ||
               screen == DISPLAY_SETTINGS_PROMPT || screen == DISPLAY_SIGN_IN_MENU ||
               screen == DISPLAY_TELEGRAM_MENU || screen == DISPLAY_TELEGRAM_PROMPT ||
               screen == DISPLAY_UI_HELP_DETAILS || screen == DISPLAY_VAULT_PROMPT;
    if (!strcmp(ui, "wwiv"))
        return screen == DISPLAY_ACTIVITY_TABLE_ROW || screen == DISPLAY_ARTICLE_BODY_HEADER ||
               screen == DISPLAY_WWIV_BATCH_ROW || screen == DISPLAY_WWIV_BATCH_TOTAL ||
               screen == DISPLAY_HEADING_WWIV_WWIV_TODAY_S_CONNECTIONS ||
               screen == DISPLAY_WWIV_TIME_LEFT || screen == DISPLAY_MAIN_MENU ||
               screen == DISPLAY_MAIN_PROMPT || screen == DISPLAY_VAULT_PROMPT ||
               screen == DISPLAY_AUTH_PASSWORD_CONFIRM || screen == DISPLAY_AUTH_PASSWORD_CURRENT ||
               screen == DISPLAY_AUTH_PASSWORD_NEW || screen == DISPLAY_CHAT_MENU ||
               screen == DISPLAY_DELETE_CONFIRM || screen == DISPLAY_DIALOG_MAIL_TO ||
               screen == DISPLAY_DIALOG_NEWS_DATE || screen == DISPLAY_EDITOR_BODY_PROMPT ||
               screen == DISPLAY_EDITOR_HELP || screen == DISPLAY_EDITOR_PROMPT ||
               screen == DISPLAY_FILES_MENU || screen == DISPLAY_FILE_BATCH_MENU ||
               screen == DISPLAY_FILE_BATCH_PROMPT || screen == DISPLAY_FILE_ID_PROMPT ||
               screen == DISPLAY_GAMES_MENU || screen == DISPLAY_ID_PROMPT ||
               screen == DISPLAY_MAIL_MENU || screen == DISPLAY_MAIL_PROMPT ||
               screen == DISPLAY_PROTOCOL_CHOICES || screen == DISPLAY_PROTOCOL_PROMPT ||
               screen == DISPLAY_READER_MENU || screen == DISPLAY_READER_MORE ||
               screen == DISPLAY_READER_PROMPT || screen == DISPLAY_READ_START_PROMPT ||
               screen == DISPLAY_SETTINGS_MENU || screen == DISPLAY_SIGN_IN_MENU ||
               screen == DISPLAY_XMODEM_UPLOAD_HINT;
    if (!strcmp(ui, "wani-bbs"))
        return screen == DISPLAY_EDITOR_CANCEL_PROMPT || screen == DISPLAY_EDITOR_PROMPT ||
               screen == DISPLAY_ID_PROMPT ||
               (screen >= DISPLAY_WANI_SIGNATURE_INSERT_FAILED &&
                screen <= DISPLAY_WANI_SIGNATURE_MANUAL) ||
               (screen >= DISPLAY_AUTH_PASSWORD_CURRENT &&
                screen <= DISPLAY_AUTH_PASSWORD_CONFIRM) ||
               screen == DISPLAY_AUTH_PASSWORD_CHANGE_FAILED ||
               screen == DISPLAY_AUTH_PASSWORD_CHANGED ||
               (screen >= DISPLAY_ARTICLE_LIST_HEADING && screen <= DISPLAY_ARTICLE_LIST_FOOTER) ||
               screen == DISPLAY_READER_HEADING ||
               (screen >= DISPLAY_WANI_TOPIC_HEADING && screen <= DISPLAY_WANI_TOPIC_NUMBER) ||
               (screen >= DISPLAY_WANI_INDEX_END && screen <= DISPLAY_WANI_MANAGE_FAILED) ||
               (screen >= DISPLAY_WANI_SEQUENCE_POSITION &&
                screen <= DISPLAY_WANI_PERSONAL_INSERT_ERROR) ||
               screen == DISPLAY_SIGN_IN_MENU || screen == DISPLAY_MAIN_MENU ||
               screen == DISPLAY_BOARD_LIST || screen == DISPLAY_FILES_MENU ||
               screen == DISPLAY_MAIL_MENU || screen == DISPLAY_SETTINGS_MENU ||
               screen == DISPLAY_CHAT_MENU || screen == DISPLAY_GAMES_MENU ||
               screen == DISPLAY_WANI_TRAVERSAL_HELP || screen == DISPLAY_WANI_TOPIC_HELP ||
               screen == DISPLAY_EDITOR_HELP || screen == DISPLAY_BOARD_MENU;
    if (!strcmp(ui, "net-cock"))
        return screen == DISPLAY_HEADING_NET_COCK_NET_COCK_PROGRAM_BOARD ||
               screen == DISPLAY_HEADING_NET_COCK_INBOX ||
               screen == DISPLAY_HEADING_NET_COCK_SENT_MAIL ||
               (screen >= DISPLAY_NET_EMPTY_PEERS && screen <= DISPLAY_ID_PROMPT) ||
               screen == DISPLAY_NET_TOPIC_ROW || screen == DISPLAY_AUTH_PASSWORD_CHANGE_FAILED ||
               (screen >= DISPLAY_AUTH_PASSWORD_CURRENT &&
                screen <= DISPLAY_AUTH_PASSWORD_CONFIRM) ||
               screen == DISPLAY_NET_LOGIN_DETAIL ||
               (screen >= DISPLAY_NET_SCAN_BOARD && screen <= DISPLAY_NET_EXTENSIONS) ||
               screen == DISPLAY_EDITOR_CONFIRM_PROMPT || screen == DISPLAY_EDITOR_PROMPT ||
               screen == DISPLAY_EDITOR_BODY_PROMPT || screen == DISPLAY_EDIT_ARTICLE_TITLE ||
               screen == DISPLAY_DIALOG_MAIL_TO || screen == DISPLAY_FILE_DESCRIPTION ||
               screen == DISPLAY_DELETE_CONFIRM || screen == DISPLAY_FILE_BATCH_PROMPT ||
               screen == DISPLAY_READER_PROMPT || screen == DISPLAY_MAIL_PROMPT ||
               screen == DISPLAY_VAULT_PROMPT || screen == DISPLAY_CHAT_PROMPT ||
               screen == DISPLAY_GAME_PROMPT || screen == DISPLAY_BATCH_STATUS ||
               screen == DISPLAY_BATCH_STATUS_ROW || screen == DISPLAY_READER_HEADING ||
               screen == DISPLAY_SUBSCRIPTION_ROW || screen == DISPLAY_BOARD_LIST_HEADING ||
               screen == DISPLAY_BOARD_LIST_ROW ||
               (screen >= DISPLAY_ARTICLE_LIST_HEADING && screen <= DISPLAY_ARTICLE_LIST_FOOTER) ||
               screen == DISPLAY_NET_COMMAND_HELP || screen == DISPLAY_MAIN_MENU ||
               screen == DISPLAY_NET_BOARDS_CATEGORY || screen == DISPLAY_NET_MAIL_CATEGORY ||
               screen == DISPLAY_NET_CHAT_CATEGORY || screen == DISPLAY_NET_REGISTRATION_CATEGORY ||
               screen == DISPLAY_SIGN_IN_MENU || screen == DISPLAY_BOARD_LIST ||
               screen == DISPLAY_READER_MENU || screen == DISPLAY_MAIL_MENU ||
               screen == DISPLAY_FILES_MENU || screen == DISPLAY_CHAT_MENU ||
               screen == DISPLAY_GAMES_MENU || screen == DISPLAY_SETTINGS_MENU ||
               screen == DISPLAY_FILE_BATCH_MENU || screen == DISPLAY_EDITOR_CONFIRM;
    return !strcmp(ui, "vs") &&
           ((screen >= DISPLAY_VS_SCAN_TARGET_ROW && screen <= DISPLAY_VS_BATCH_FILE) ||
            screen == DISPLAY_ARTICLE_BODY_HEADER || screen == DISPLAY_VS_SCAN_START ||
            screen == DISPLAY_VS_NEWS_ORDER || screen == DISPLAY_BOARD_AREA_PROMPT ||
            screen == DISPLAY_BOARD_SELECT_PROMPT || screen == DISPLAY_CHAT_PROMPT ||
            screen == DISPLAY_DELETE_CONFIRM || screen == DISPLAY_EDITOR_CONFIRM_PROMPT ||
            screen == DISPLAY_EDITOR_PROMPT || screen == DISPLAY_FILE_BATCH_PROMPT ||
            screen == DISPLAY_GAME_PROMPT || screen == DISPLAY_ID_PROMPT ||
            screen == DISPLAY_MAIL_PROMPT || screen == DISPLAY_MAIN_PROMPT ||
            screen == DISPLAY_MANAGE_PROMPT || screen == DISPLAY_READER_PROMPT ||
            screen == DISPLAY_READ_START_PROMPT || screen == DISPLAY_UI_HELP_DETAILS ||
            screen == DISPLAY_VAULT_PROMPT || screen == DISPLAY_VS_DIRECT_PROMPT ||
            screen == DISPLAY_VS_FINDER_PROMPT || screen == DISPLAY_VS_NEWS_PROMPT ||
            screen == DISPLAY_VS_POINTER_DATE_PROMPT || screen == DISPLAY_VS_POINTER_PROMPT ||
            screen == DISPLAY_VS_POST_BOARD_PROMPT || screen == DISPLAY_VS_POST_PARENT_PROMPT ||
            screen == DISPLAY_VS_PREFERENCES_PROMPT || screen == DISPLAY_VS_USER_PROMPT ||
            screen == DISPLAY_MAIN_MENU || screen == DISPLAY_BOARD_LIST ||
            screen == DISPLAY_BOARD_MENU || screen == DISPLAY_READER_MENU ||
            screen == DISPLAY_MAIL_MENU || screen == DISPLAY_FILES_MENU ||
            screen == DISPLAY_CHAT_MENU || screen == DISPLAY_GAMES_MENU ||
            screen == DISPLAY_SETTINGS_MENU || screen == DISPLAY_EDITOR_HELP ||
            screen == DISPLAY_EDITOR_CONFIRM || screen == DISPLAY_VS_NEWS_MENU ||
            screen == DISPLAY_VS_POINTER || screen == DISPLAY_VS_POINTER_DATE ||
            screen == DISPLAY_VS_DIRECT_MENU || screen == DISPLAY_VS_DIRECT_HELP ||
            screen == DISPLAY_VS_BOARD_PREFS || screen == DISPLAY_VS_FILE_FINDER ||
            screen == DISPLAY_FILE_BATCH_MENU);
}

static int load_catalog(DisplayResources **out, const char *standard, const char *local,
                        const char *const *uis, size_t ui_count, int stock_only) {
    if (ui_count > MAX_UIS)
        return 0;
    if (standard && !valid_root(standard))
        return resource_error(standard, ".", 1, "resource directory is missing or unsafe");
    if (local && !valid_root(local))
        return resource_error(local, ".", 1, "resource directory is missing or unsafe");
    for (size_t i = 0; i < ui_count; i++)
        if (!ui_name(uis[i]))
            return 0;
    DisplayResources *next = calloc(1, sizeof(*next));
    if (!next)
        return 0;
    next->ui_count = ui_count;
    for (size_t i = 0; i < ui_count; i++)
        next->uis[i] = uis[i];
    const char *roots[] = {standard, local};
    next->palettes[DISPLAY_THEME_DEFAULT] = (DisplayPalette){.foreground = {36, 33, 31}};
    next->palettes[DISPLAY_THEME_CONTRAST] = (DisplayPalette){.foreground = {97, 96, 93}};
    next->palettes[DISPLAY_THEME_MONOCHROME] = (DisplayPalette){.monochrome = 1};
    for (size_t layer = 0; !stock_only && layer < 2; layer++) {
        if (!roots[layer])
            continue;
        if (!load_palette(&next->palettes[DISPLAY_THEME_DEFAULT], roots[layer],
                          "themes/default/palette.txt") ||
            !load_palette(&next->palettes[DISPLAY_THEME_CONTRAST], roots[layer],
                          "themes/contrast/palette.txt")) {
            display_resources_free(next);
            return 0;
        }
    }
    add_language(next, "ja", 1);
    add_language(next, "en", 1);
    for (size_t layer = 0; !stock_only && layer < 2; layer++)
        if (roots[layer] && !load_languages(next, roots[layer])) {
            display_resources_free(next);
            return 0;
        }
    size_t count = 2 * (ui_count + 1) * next->language_count * DISPLAY_SCREEN_COUNT;
    next->site = calloc(count, sizeof(*next->site));
    if (!next->site) {
        display_resources_free(next);
        return 0;
    }
    for (size_t layer = 0; layer < 2; layer++) {
        if (!roots[layer])
            continue;
        for (size_t ui = 0; ui <= ui_count; ui++) {
            char directory[40];
            if (ui == ui_count)
                strcpy(directory, "common");
            else
                snprintf(directory, sizeof(directory), "ui/%s", uis[ui]);
            for (size_t lang = 0; lang < next->language_count; lang++)
                for (DisplayScreen screen = 0; screen <= DISPLAY_LANGUAGE_CHANGED; screen++) {
                    const char *name = ui == ui_count ? "common" : uis[ui];
                    int shared = stock_only && ui < ui_count && shared_stock_menu(name, screen);
                    if (stock_only && screen != DISPLAY_LANGUAGE_CHANGED && !shared &&
                        !stock_menu(name, screen))
                        continue;
                    if (!load_resource(next, roots[layer], directory, layer, ui, lang, screen,
                                       stock_only, "messages.txt") ||
                        (screen == DISPLAY_LANGUAGE_CHANGED && !strcmp(name, "rtbbs") &&
                         !load_resource(next, roots[layer], directory, layer, ui, lang, screen,
                                        stock_only, "errors.txt")) ||
                        (shared && !slot(next, layer, ui, lang, screen)->source &&
                         !load_resource(next, roots[layer], "common", layer, ui, lang, screen,
                                        stock_only, "messages.txt"))) {
                        display_resources_free(next);
                        return 0;
                    }
                }
        }
    }
    display_resources_free(*out);
    *out = next;
    return 1;
}

int display_resources_load(DisplayResources **out, const char *standard, const char *local,
                           const char *const *uis, size_t ui_count) {
    return load_catalog(out, standard, local, uis, ui_count, 0);
}

int display_resources_load_stock(DisplayResources **out, const char *program) {
    static const char *const uis[] = {"rtbbs",    "mash", "mmm",   "net-cock",  "vs",
                                      "wani-bbs", "wwiv", "ktbbs", "big-model", "erika-k"};
    static const char *const installed[] = {
        "/usr/local/share/liner-notes/display", "/usr/share/liner-notes/display",
        "/opt/liner-notes/share/liner-notes/display", "/usr/pkg/share/liner-notes/display"};
    static const char *const adjacent[] = {"../share/liner-notes/display", "resources/default"};
    char root[4096];
    const char *slash = strrchr(program, '/');
#ifdef _WIN32
    const char *backslash = strrchr(program, '\\');
    if (backslash && (!slash || backslash > slash))
        slash = backslash;
#endif
    if (slash && (size_t)(slash - program) < sizeof(root)) {
        for (size_t i = 0; i < sizeof(adjacent) / sizeof(*adjacent); i++) {
            int len = snprintf(root, sizeof(root), "%.*s/%s", (int)(slash - program), program,
                               adjacent[i]);
            if (len >= 0 && (size_t)len < sizeof(root) && valid_root(root))
                return load_catalog(out, root, NULL, uis, sizeof(uis) / sizeof(*uis), 1);
        }
    }
    for (size_t i = 0; i < sizeof(installed) / sizeof(*installed); i++)
        if (valid_root(installed[i]))
            return load_catalog(out, installed[i], NULL, uis, sizeof(uis) / sizeof(*uis), 1);
    return 0;
}

/* Resolve the schedule within one language, scope and layer. A station
 * defining just two hours must not get stock greetings between them. */
static const DisplayResource *greeting_at(const DisplayResource *day, unsigned hour) {
    for (unsigned offset = 0; offset < 24; offset++) {
        const DisplayResource *candidate = &day[(hour + 24 - offset) % 24];
        if (candidate->length)
            return candidate;
    }
    return NULL;
}

/* A structured panel and its free-form menu are two representations of the
 * same screen. Prefer the free-form menu at equal language and scope. */
static const DisplayResource *resolve(const DisplayResources *catalog, DisplayScreen screen,
                                      DisplayScreen alternate, size_t ui, const char *language,
                                      int local_only, int *selected_alternate) {
    char code[DISPLAY_LANGUAGE_SIZE];
    if (!display_language_select(catalog, language, code))
        strcpy(code, "en");
    for (;;) {
        size_t index = language_index(catalog, code), common = catalog->ui_count;
        const size_t scopes[] = {ui, common};
        for (size_t scope = 0; scope < 2; scope++) {
            for (int layer = 1; layer >= local_only; layer--) {
                if (screen >= DISPLAY_GREETING_00 && screen <= DISPLAY_GREETING_23) {
                    const DisplayResource *day =
                        slot(catalog, (size_t)layer, scopes[scope], index, DISPLAY_GREETING_00);
                    const DisplayResource *greeting =
                        greeting_at(day, (unsigned)(screen - DISPLAY_GREETING_00));
                    if (greeting)
                        return greeting;
                    continue;
                }
                const DisplayResource *primary =
                    slot(catalog, (size_t)layer, scopes[scope], index, screen);
                if (primary->source)
                    return primary;
                if (layer == 1 && alternate != DISPLAY_SCREEN_COUNT) {
                    const DisplayResource *other =
                        slot(catalog, (size_t)layer, scopes[scope], index, alternate);
                    if (other->source) {
                        *selected_alternate = 1;
                        return other;
                    }
                }
            }
        }
        char *parent = strrchr(code, '-');
        if (parent)
            *parent = 0;
        else if (strcmp(code, "en"))
            strcpy(code, "en");
        else
            return NULL;
    }
}

int display_resources_prefer_panel(const DisplayResources *catalog, DisplayScreen menu,
                                   DisplayScreen panel, const char *profile, const char *language) {
    if (!catalog || !panel_definition(panel))
        return 0;
    size_t ui = 0;
    while (ui < catalog->ui_count && strcmp(catalog->uis[ui], profile))
        ui++;
    int preferred = 0;
    resolve(catalog, menu, panel, ui, language, 0, &preferred);
    return preferred;
}

int display_resources_render(const DisplayResources *catalog, DisplayScreen screen,
                             const DisplayContext *view, char *out, size_t capacity) {
    if (!catalog || screen < 0 || screen >= DISPLAY_SCREEN_COUNT)
        return 0;
    size_t ui = 0;
    while (ui < catalog->ui_count && strcmp(catalog->uis[ui], view->ui))
        ui++;
    const DisplayResource *item =
        resolve(catalog, screen, DISPLAY_SCREEN_COUNT, ui, view->language, view->local_only, NULL);
    if (!item)
        return 0;
    DisplayValue values[FIELD_COUNT];
    fields(view, values);
    DisplayCapabilities caps = view->caps;
    if (panel_definition(screen) || screen == DISPLAY_MMM_SELECTOR_KEY)
        caps = (DisplayCapabilities){0};
    unsigned theme = (unsigned)view->theme;
    caps.palette =
        &catalog->palettes[display_theme_valid(view->theme) ? theme : DISPLAY_THEME_DEFAULT];
    return display_template_render(item->source, item->length, values, FIELD_COUNT, caps, out,
                                   capacity, NULL);
}
