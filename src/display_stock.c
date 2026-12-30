#include "display_stock.h"
#include <string.h>

int display_panel_definition(DisplayScreen screen) {
    return (screen >= DISPLAY_PANEL_MAIL && screen <= DISPLAY_PANEL_MAIN) ||
           (screen >= DISPLAY_PANEL_KT_MAIN && screen <= DISPLAY_PANEL_KT_CHAT) ||
           screen == DISPLAY_PANEL_BIG_MAIN || screen == DISPLAY_PANEL_BIG_SETTINGS;
}

static int shared_by_all(DisplayScreen screen) {
    return (screen >= DISPLAY_NOTE_CONTENT_HEADING && screen <= DISPLAY_SCAN_SEQUENCE_NOTICE) ||
           screen == DISPLAY_CHARSET_HELP || screen == DISPLAY_CHARSET_LIST ||
           screen == DISPLAY_TRANSFER_PROGRESS || screen == DISPLAY_TRANSFER_UNAVAILABLE ||
           (screen >= DISPLAY_SESSION_DOOR && screen <= DISPLAY_SESSION_IDLE_CLOSED) ||
           screen == DISPLAY_GAME_ROW || screen == DISPLAY_GAME_EMPTY ||
           (screen >= DISPLAY_PROFILE_MEMBER_ROW && screen <= DISPLAY_TOPIC_NEXT_ALL);
}

/* RTBBS does not use the shared defaults for these screens. */
static int shared_except_rtbbs(DisplayScreen screen) {
    return (screen >= DISPLAY_WIRE_IN && screen <= DISPLAY_CHAT_LEFT) ||
           screen == DISPLAY_ONLINE_ROW || screen == DISPLAY_EDITOR_NEXT_LINE ||
           screen == DISPLAY_BOARD_ENTER_HEADING ||
           (screen >= DISPLAY_BOARD_LIST_HEADING && screen <= DISPLAY_ARTICLE_LIST_FOOTER) ||
           (screen >= DISPLAY_FILES_HEADING && screen <= DISPLAY_DIRECTORIES_FOOTER) ||
           (screen >= DISPLAY_CONFERENCE_INPUT_LIMIT &&
            screen <= DISPLAY_CONFERENCE_STORAGE_ERROR) ||
           (screen >= DISPLAY_CONFERENCE_ROOM_ROW && screen <= DISPLAY_CONFERENCE_SEEN) ||
           (screen >= DISPLAY_SCAN_HEADING && screen <= DISPLAY_SCAN_FOOTER) ||
           (screen >= DISPLAY_MAIL_LIST_HEADING && screen <= DISPLAY_MAIL_FILES_FOOTER) ||
           screen == DISPLAY_MAIL_LIST_FOOTER || screen == DISPLAY_MAIL_MESSAGE_ATTACHMENT ||
           screen == DISPLAY_FILE_DETAIL ||
           (screen >= DISPLAY_MMM_SIGNED_IN && screen <= DISPLAY_MMM_TERMINAL_SIZE) ||
           (screen >= DISPLAY_TRANSFER_READY && screen <= DISPLAY_TRANSFER_BATCH_RECEIVE_READY) ||
           (screen >= DISPLAY_TRANSFER_COMPLETE && screen <= DISPLAY_TRANSFER_PERSONAL_FAILED);
}

/* Load these shared defaults only into adapters which use them without an
 * explicit display directory. Other adapters retain their own stock policy. */
static int shared_stock_menu(const char *ui, DisplayScreen screen) {
    if (shared_by_all(screen)) {
        return 1;
    }
    if (shared_except_rtbbs(screen)) {
        return strcmp(ui, "rtbbs") != 0;
    }
    if (screen == DISPLAY_SCAN_BOARD_TARGET) {
        return !strcmp(ui, "wwiv");
    }
    if (screen >= DISPLAY_ADMIN_CONNECTIONS_HEADING && screen <= DISPLAY_ADMIN_CONNECTIONS_FOOTER) {
        return !strcmp(ui, "rtbbs");
    }
    if (screen == DISPLAY_NET_PREVIEW_HEADING) {
        return !strcmp(ui, "net-cock");
    }
    if (screen >= DISPLAY_PEERS_HEADING && screen <= DISPLAY_PEERS_FOOTER) {
        return !strcmp(ui, "vs") || !strcmp(ui, "net-cock") || !strcmp(ui, "erika-k");
    }
    if (screen == DISPLAY_APPEND_HEADING || screen == DISPLAY_APPEND_END) {
        return !strcmp(ui, "erika-k");
    }
    if (screen == DISPLAY_PERSONAL_FILE_USAGE) {
        return !strcmp(ui, "mmm") || !strcmp(ui, "mash");
    }
    if (screen == DISPLAY_RUNTIME_VERSION) {
        return !strcmp(ui, "wwiv") || !strcmp(ui, "mash") || !strcmp(ui, "net-cock") ||
               !strcmp(ui, "vs") || !strcmp(ui, "ktbbs");
    }
    if (screen == DISPLAY_MANAGEMENT_MENU) {
        return strcmp(ui, "mmm") != 0;
    }
    if (screen == DISPLAY_AUTH_PASSWORD_RETRY) {
        return !strcmp(ui, "wani-bbs") || !strcmp(ui, "net-cock");
    }
    return !strcmp(ui, "net-cock") && screen >= DISPLAY_TRANSFER_RESUME_PROTOCOL &&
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

static int stock_ktbbs(DisplayScreen screen) {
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
}

static int stock_big_model(DisplayScreen screen) {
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
           screen == DISPLAY_AUTH_PASSWORD_CHANGE_FAILED || screen == DISPLAY_DIALOG_NEWS_DATE ||
           screen == DISPLAY_BIG_TELEGRAM_LIMIT || screen == DISPLAY_BIG_SCAN_DEFAULT ||
           screen == DISPLAY_BIG_SCAN_EMPTY || screen == DISPLAY_BIG_READ_FIRST ||
           screen == DISPLAY_BIG_READ_LAST || screen == DISPLAY_BIG_LIST_END ||
           screen == DISPLAY_SUBSCRIPTION_ROW || screen == DISPLAY_PEERS_HEADING ||
           screen == DISPLAY_PEER_ROW || screen == DISPLAY_PEERS_FOOTER ||
           screen == DISPLAY_EXTENSIONS_MENU;
}

static int stock_mmm(DisplayScreen screen) {
    return display_panel_definition(screen) || screen == DISPLAY_MMM_SELECTOR_KEY ||
           screen == DISPLAY_MMM_SETTINGS_HELP || screen == DISPLAY_TALK_MENU ||
           screen == DISPLAY_ARTICLE_INDEX_MENU || screen == DISPLAY_READER_MENU ||
           screen == DISPLAY_NEWS_MENU;
}

static int stock_mash(DisplayScreen screen) {
    return screen == DISPLAY_MASH_COMMAND_LIST || screen == DISPLAY_MAIN_MENU ||
           screen == DISPLAY_BOARD_LIST || screen == DISPLAY_BOARD_MENU ||
           screen == DISPLAY_ARTICLE_INDEX_MENU || screen == DISPLAY_READER_MENU ||
           screen == DISPLAY_MAIL_MENU || screen == DISPLAY_FILES_MENU ||
           screen == DISPLAY_CHAT_MENU || screen == DISPLAY_SETTINGS_MENU ||
           screen == DISPLAY_GAMES_MENU || screen == DISPLAY_MASH_ONLINE_MENU ||
           screen == DISPLAY_MASH_ONLINE_PROMPT || screen == DISPLAY_NEWS_MENU;
}

static int stock_rtbbs(DisplayScreen screen) {
    /* Single screens are independent of enum adjacency. Only whole screen families
     * deliberately accept every value between two inclusive endpoints. */
    static const unsigned char single[DISPLAY_SCREEN_COUNT] = {
        [DISPLAY_EDITOR_PROMPT] = 1,
        [DISPLAY_EDITOR_NEXT_LINE] = 1,
        [DISPLAY_RTBBS_HELP_UNKNOWN] = 1,
        [DISPLAY_HELP_INDEX] = 1,
        [DISPLAY_HELP_SIGOP] = 1,
        [DISPLAY_VAULT_SETTINGS] = 1,
        [DISPLAY_VAULT_OPTIONS] = 1,
        [DISPLAY_ADMIN_CONTROL_RESULT] = 1,
        [DISPLAY_SCAN_CONTINUE] = 1,
        [DISPLAY_MAIL_SCAN_END] = 1,
        [DISPLAY_RTBBS_MAIL_DATE] = 1,
        [DISPLAY_READER_MORE] = 1,
        [DISPLAY_ONLINE_ROW] = 1,
        [DISPLAY_ONLINE_END] = 1,
        [DISPLAY_RUNTIME_VERSION] = 1,
        [DISPLAY_CHAT_PROMPT] = 1,
        [DISPLAY_REGISTER_FIELD] = 1,
        [DISPLAY_RT_SETTINGS_SUMMARY] = 1,
        [DISPLAY_EDITOR_BODY_PROMPT] = 1,
        [DISPLAY_AUTH_APPLICATION_CONFIRM] = 1,
        [DISPLAY_AUTH_APPLICATION_REVIEW] = 1,
        [DISPLAY_CHAT_EXIT] = 1,
        [DISPLAY_CHAT_MENU] = 1,
        [DISPLAY_EDITOR_RECEIVE_COMPLETE] = 1,
        [DISPLAY_EDITOR_SEARCH_PROMPT] = 1,
        [DISPLAY_RTBBS_MAIL_CLOSED] = 1,
        [DISPLAY_TALK_END] = 1,
        [DISPLAY_TALK_OUTSIDE_END] = 1,
        [DISPLAY_AUTH_PASSWORD_PROMPT] = 1,
        [DISPLAY_FILE_ACTION] = 1,
        [DISPLAY_FILE_DESCRIPTION] = 1,
        [DISPLAY_FILE_DELETE] = 1,
        [DISPLAY_FILE_BATCH_MENU] = 1,
        [DISPLAY_BATCH_FILE_ID] = 1,
        [DISPLAY_BATCH_MATCH] = 1,
        [DISPLAY_BATCH_CLEAR] = 1,
        [DISPLAY_BATCH_COPY] = 1,
        [DISPLAY_VAULT_DATE] = 1,
        [DISPLAY_VAULT_DOWNLOAD] = 1,
        [DISPLAY_VAULT_UPLOAD] = 1,
        [DISPLAY_TRANSFER_PROTOCOL] = 1,
        [DISPLAY_TRANSFER_FILENAME] = 1,
        [DISPLAY_TRANSFER_SIZE] = 1,
        [DISPLAY_VAULT_PROMPT] = 1,
        [DISPLAY_GAME_PROMPT] = 1,
        [DISPLAY_GATHER_MORE] = 1,
        [DISPLAY_GATHER_PROMPT] = 1,
        [DISPLAY_FILE_BOARD_GUIDE_EDIT] = 1,
        [DISPLAY_BATCH_STATUS] = 1,
        [DISPLAY_BATCH_STATUS_ROW] = 1,
        [DISPLAY_TRANSFER_BATCH_ERROR] = 1,
        [DISPLAY_TRANSFER_BATCH_COMPLETE] = 1,
        [DISPLAY_VAULT_UPDATED] = 1,
        [DISPLAY_BOARD_HISTORY_HEADING] = 1,
        [DISPLAY_BOARD_HISTORY_ROW] = 1,
        [DISPLAY_EDITOR_CONFIRM_PROMPT] = 1,
        [DISPLAY_EDITOR_CLEAR_BUFFER] = 1,
        [DISPLAY_EDITOR_RECEIVE_QUIET] = 1,
        [DISPLAY_EDITOR_RECEIVE_EDIT] = 1,
        [DISPLAY_EDITOR_SEARCH_MATCHES] = 1,
        [DISPLAY_BOARD_HISTORY_FOOTER] = 1,
        [DISPLAY_EDITOR_MODE_LINE] = 1,
        [DISPLAY_EDITOR_MODE_BETA] = 1,
        [DISPLAY_EDITOR_NUMBERING] = 1,
        [DISPLAY_EDITOR_MEMO_PROMPT] = 1,
        [DISPLAY_EDITOR_RETRY_CONFIRM] = 1,
        [DISPLAY_RTBBS_MAIL_ATTACHED] = 1,
    };
    static const struct {
        DisplayScreen first, last;
    } families[] = {
        {DISPLAY_HELP_READ, DISPLAY_HELP_EDITOR},
        {DISPLAY_HELP_ADMIN_CONNECTIONS, DISPLAY_HELP_ADMIN_STORAGE},
        {DISPLAY_BOARD_OPTIONS_SAVED, DISPLAY_BOARD_TREE_DELETED},
        {DISPLAY_RTBBS_MEMBER_RIGHTS, DISPLAY_RTBBS_MEMBER_REMOVED},
        {DISPLAY_RTBBS_APPLICATION_DETAIL, DISPLAY_RTBBS_BOARD_OPTIONS},
        {DISPLAY_VAULT_AUDIT_HEADING, DISPLAY_VAULT_AUDIT_FOOTER},
        {DISPLAY_EDIT_ARTICLE_HEADER, DISPLAY_DIALOG_PAGE_ROWS},
        {DISPLAY_RTBBS_APPLICATIONS_HEADING, DISPLAY_RTBBS_APPLICATIONS_FOOTER},
        {DISPLAY_WIRE_IN, DISPLAY_CHAT_LEFT},
        {DISPLAY_RT_CHAT_RECEIVE, DISPLAY_RT_EDITOR_EXISTING_LINE},
        {DISPLAY_TALK_SELECT, DISPLAY_TALK_OPEN},
        {DISPLAY_RT_CHECK_MANUAL, DISPLAY_RT_VCATEGORIES_HINT},
        {DISPLAY_RT_INPUT_LOCATION, DISPLAY_RT_PREVIEW_END_TEXT},
        {DISPLAY_PROFILE_FIELD_INPUT, DISPLAY_PROFILE_FIELD_ROW},
        {DISPLAY_RTBBS_FILE_COPIED, DISPLAY_RT_MENU_SIGOP_HINT},
        {DISPLAY_DOWNLOAD_HISTORY_HEADING, DISPLAY_DOWNLOAD_FOOTER},
        {DISPLAY_ACTIVITY_LOG_HEADING, DISPLAY_ACTIVITY_STATS},
    };
    if ((unsigned)screen >= DISPLAY_SCREEN_COUNT) {
        return 0;
    }
    if (single[screen]) {
        return 1;
    }
    for (size_t i = 0; i < sizeof(families) / sizeof(*families); i++) {
        if (screen >= families[i].first && screen <= families[i].last) {
            return 1;
        }
    }
    return 0;
}

static int stock_erika_k(DisplayScreen screen) {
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
}

static int stock_wwiv(DisplayScreen screen) {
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
}

static int stock_wani_bbs(DisplayScreen screen) {
    return screen == DISPLAY_EDITOR_CANCEL_PROMPT || screen == DISPLAY_EDITOR_PROMPT ||
           screen == DISPLAY_ID_PROMPT ||
           (screen >= DISPLAY_WANI_SIGNATURE_INSERT_FAILED &&
            screen <= DISPLAY_WANI_SIGNATURE_MANUAL) ||
           (screen >= DISPLAY_AUTH_PASSWORD_CURRENT && screen <= DISPLAY_AUTH_PASSWORD_CONFIRM) ||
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
}

static int stock_net_cock(DisplayScreen screen) {
    return screen == DISPLAY_HEADING_NET_COCK_NET_COCK_PROGRAM_BOARD ||
           screen == DISPLAY_HEADING_NET_COCK_INBOX ||
           screen == DISPLAY_HEADING_NET_COCK_SENT_MAIL ||
           (screen >= DISPLAY_NET_EMPTY_PEERS && screen <= DISPLAY_ID_PROMPT) ||
           screen == DISPLAY_NET_TOPIC_ROW || screen == DISPLAY_AUTH_PASSWORD_CHANGE_FAILED ||
           (screen >= DISPLAY_AUTH_PASSWORD_CURRENT && screen <= DISPLAY_AUTH_PASSWORD_CONFIRM) ||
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
}

static int stock_vs(DisplayScreen screen) {
    return (screen >= DISPLAY_VS_SCAN_TARGET_ROW && screen <= DISPLAY_VS_BATCH_FILE) ||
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
           screen == DISPLAY_FILE_BATCH_MENU;
}

/* Keep stock loading order independent of the public UI selection order. */
static const struct {
    const char *name;
    int (*accepts)(DisplayScreen screen);
} profiles[] = {
    {"rtbbs", stock_rtbbs},       {"mash", stock_mash},   {"mmm", stock_mmm},
    {"net-cock", stock_net_cock}, {"vs", stock_vs},       {"wani-bbs", stock_wani_bbs},
    {"wwiv", stock_wwiv},         {"ktbbs", stock_ktbbs}, {"big-model", stock_big_model},
    {"erika-k", stock_erika_k},
};

size_t display_stock_uis(const char **names, size_t capacity) {
    size_t count = sizeof(profiles) / sizeof(profiles[0]);
    if (!names || capacity < count) {
        return 0;
    }
    for (size_t i = 0; i < count; i++) {
        names[i] = profiles[i].name;
    }
    return count;
}

/* Direct common files are a distinct catalog scope. They are not the
 * per-UI shared defaults selected by shared_stock_menu. */
static int stock_common(DisplayScreen screen) {
    if (screen <= DISPLAY_SYSINFO || screen == DISPLAY_MANAGE_RESULT) {
        return 1;
    }
    if (screen == DISPLAY_ACTIVITY_LOG_HEADING || screen == DISPLAY_ACTIVITY_LOG_ROW ||
        screen == DISPLAY_ACTIVITY_STATS || screen == DISPLAY_ACTIVITY_FOOTER ||
        screen == DISPLAY_GUIDE_RT_HISTORY_EMPTY) {
        return 1;
    }
    return (screen >= DISPLAY_DIALOG_PASSWORD_CHANGED &&
            screen <= DISPLAY_DIALOG_WWIV_NEWS_COMPLETE) ||
           screen == DISPLAY_PANEL_MANAGEMENT ||
           (screen >= DISPLAY_SHARED_LOGIN_PROMPT && screen <= DISPLAY_SHARED_MANAGE) ||
           screen == DISPLAY_CONFERENCE_PROMPT || screen == DISPLAY_AUTH_PASSWORD_PROMPT ||
           (screen >= DISPLAY_UI_HINT && screen <= DISPLAY_LN_VAULT) ||
           screen == DISPLAY_TALK_MENU || screen == DISPLAY_BOARD_LIST_FOOTER;
}

/* These rules restrict the automatic stock catalog only. Configured
 * directories can supply any known screen, including a UI-specific override. */
static int stock_menu(const char *ui, DisplayScreen screen) {
    if (!strcmp(ui, "common")) {
        return stock_common(screen);
    }
    if (screen == DISPLAY_MANAGE_RESULT) {
        return !strcmp(ui, "wani-bbs");
    }
    if (screen <= DISPLAY_SYSINFO) {
        return 0;
    }
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        if (!strcmp(ui, profiles[i].name)) {
            return profiles[i].accepts(screen);
        }
    }
    return 0;
}

DisplayStock display_stock(const char *ui, int common, DisplayScreen screen) {
    if (!common && shared_stock_menu(ui, screen)) {
        return DISPLAY_STOCK_SHARED;
    }
    /* The final lookup loads all message keys from a single catalog. */
    if (screen == DISPLAY_LANGUAGE_CHANGED || stock_menu(ui, screen)) {
        return DISPLAY_STOCK_DIRECT;
    }
    return DISPLAY_STOCK_SKIP;
}
