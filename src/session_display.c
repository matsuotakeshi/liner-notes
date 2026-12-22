#include "session_display.h"
#include "registration_policy.h"
#include "session_io.h"
#include "session.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static DisplayResources *resources, *stock_menus;
static int use_ansi;
static char default_language[DISPLAY_LANGUAGE_SIZE];
static DisplayTheme default_theme = DISPLAY_THEME_DEFAULT;

static void cleanup(void) {
    display_resources_free(resources);
    resources = NULL;
}

int session_display_configure(const SessionUiConfig *config, const char *standard,
                              const char *local) {
    const char *uis[SESSION_UI_MAX];
    for (unsigned i = 0; i < config->count; i++)
        uis[i] = config->adapters[i]->name;
    int first = resources == NULL;
    if (!display_resources_load(&resources, standard, local, uis, config->count))
        return 0;
    if (first && atexit(cleanup)) {
        cleanup();
        return 0;
    }
    return 1;
}

static void cleanup_stock(void) {
    display_resources_free(stock_menus);
    stock_menus = NULL;
}

void session_display_configure_stock(const char *program, int ansi) {
    /* Terminal policy applies even when there is no explicit resource root. */
    use_ansi = ansi;
    if (display_resources_load_stock(&stock_menus, program) && atexit(cleanup_stock))
        cleanup_stock();
}

static Language legacy_language(const char *code) {
    return !strncmp(code, "ja", 2) && (!code[2] || code[2] == '-') ? LANGUAGE_JA : LANGUAGE_EN;
}

int session_display_default_language(const char *tag, Language *legacy, int allow_fallback) {
    DisplayLanguageMatch match =
        display_language_resolve(resources, tag, allow_fallback, default_language);
    if (match != DISPLAY_LANGUAGE_UNAVAILABLE) {
        *legacy = legacy_language(default_language);
    }
    return match;
}

int session_display_default_theme(const char *name) {
    return display_theme_parse(name, &default_theme);
}

void session_display_restore_theme(Session *s, DisplayTheme theme) {
    s->connection.display_theme = display_theme_valid(theme) ? theme : default_theme;
}

void session_display_init_theme(Session *s) {
    session_display_restore_theme(s, DISPLAY_THEME_UNSET);
}

void session_display_init_language(Session *s) {
    strcpy(s->connection.display_language, default_language);
}

int session_display_choose_language(Session *s, const char *tag, Language *legacy) {
    if (!session_ui_snapshot(s).menu)
        return language_parse(tag, legacy);
    if (!display_language_select(resources, tag, s->connection.display_language))
        return 0;
    *legacy = legacy_language(s->connection.display_language);
    return 1;
}

const char *session_display_language(const Session *s, Language legacy) {
    const char *code = s->connection.display_language;
    if (*code && legacy == legacy_language(code))
        return code;
    return language_code(legacy);
}

int session_display_language_list(Session *s, const char *arg) {
    if (!session_ui_snapshot(s).menu || session_display_action(arg) != SETTING_LIST) {
        return 0;
    }
    const char *codes[DISPLAY_LANGUAGE_MAX];
    char list[DISPLAY_LANGUAGE_MAX * DISPLAY_LANGUAGE_SIZE] = "";
    size_t count = display_language_list(resources, codes), used = 0;
    for (size_t i = 0; i < count; i++) {
        size_t length = strlen(codes[i]);
        if (i)
            list[used++] = ' ';
        memcpy(list + used, codes[i], length);
        used += length;
    }
    list[used] = 0;
    session_display_menu_or_notice(s, DISPLAY_LANGUAGE_LIST,
                                   &(DisplayMenuView){.language_list = list});
    return 1;
}

void session_display_restore_language(Session *s, const char *tag, Language *legacy) {
    if (!*tag || !session_ui_snapshot(s).menu)
        return;
    if (!session_display_choose_language(s, tag, legacy)) {
        session_display_init_language(s);
        if (*default_language)
            *legacy = legacy_language(default_language);
    }
}

static int credential_screen(DisplayScreen screen) {
    return screen == DISPLAY_DIALOG_PASSWORD_LENGTH ||
           screen == DISPLAY_DIALOG_PASSWORD_NOT_CHANGED ||
           screen == DISPLAY_DIALOG_PASSWORD_CHANGED || screen == DISPLAY_DIALOG_AUTH_DENIED ||
           (screen >= DISPLAY_AUTH_PASSWORD_PROMPT && screen <= DISPLAY_AUTH_PASSWORD_CHANGED) ||
           screen == DISPLAY_SHARED_BOARD_PASSWORD || screen == DISPLAY_SHARED_FILE_PASSWORD ||
           screen == DISPLAY_OPERATION_CANCELLED;
}

typedef enum { MENU_ALL_RESOURCES, MENU_CONFIGURED, MENU_LOCAL_ONLY } MenuSources;

static int render_context(MenuSources sources, DisplayScreen screen, const DisplayContext *view,
                          char *text, size_t capacity) {
    if (display_resources_render(resources, screen, view, text, capacity)) {
        return 1;
    }
    return sources == MENU_ALL_RESOURCES &&
           display_resources_render(stock_menus, screen, view, text, capacity);
}

/* A credential prompt or editing notice must never receive user, list or request fields. */
static int render_restricted(const Session *s, Language language, DisplayScreen screen,
                             MenuSources sources, char *text, size_t capacity) {
    const DisplayContext notice = {
        .ui = session_ui_name(s),
        .language = session_display_language(s, language),
        .caps = {.width = s->connection.columns ? s->connection.columns - 1 : 0}};
    return render_context(sources, screen, &notice, text, capacity);
}

static int editing_notice(DisplayScreen screen) {
    return (screen > DISPLAY_ERROR_FEATURE && screen < DISPLAY_SCREEN_COUNT) ||
           (screen >= DISPLAY_DIALOG_PASSWORD_CHANGED &&
            screen <= DISPLAY_DIALOG_WWIV_NEWS_COMPLETE);
}

static int editor_allows_menu(const Session *s, SessionUiSnapshot ui, DisplayScreen screen) {
    const int editor_screen =
        screen == DISPLAY_PANEL_EDITOR || screen == DISPLAY_SHARED_TITLE ||
        screen == DISPLAY_SHARED_BODY || screen == DISPLAY_SHARED_EDITOR ||
        screen == DISPLAY_HELP_EDITOR || screen == DISPLAY_EDITOR_HELP ||
        screen == DISPLAY_EDITOR_CONFIRM || screen == DISPLAY_EDITOR_TITLE_PROMPT ||
        screen == DISPLAY_EDITOR_PROMPT || screen == DISPLAY_EDITOR_CONFIRM_PROMPT ||
        screen == DISPLAY_EDITOR_CANCEL_PROMPT || screen == DISPLAY_EDITOR_BODY_PROMPT ||
        screen == DISPLAY_EDITOR_TITLE_CONFIRM || screen == DISPLAY_MMM_MAIL_SUGGESTED_TITLE ||
        screen == DISPLAY_KT_TITLE_CHOICE || screen == DISPLAY_EDITOR_CLEAR_BUFFER ||
        screen == DISPLAY_EDITOR_RECEIVE_QUIET || screen == DISPLAY_EDITOR_RECEIVE_EDIT ||
        screen == DISPLAY_EDITOR_SEARCH_PROMPT || screen == DISPLAY_EDITOR_SEARCH_MATCHES ||
        screen == DISPLAY_EDITOR_RECEIVE_COMPLETE || screen == DISPLAY_EDITOR_CLEAR_CHOICE ||
        screen == DISPLAY_EDITOR_MODE_LINE || screen == DISPLAY_EDITOR_MODE_BETA ||
        screen == DISPLAY_NET_PREVIEW_HEADING || screen == DISPLAY_EDITOR_NEXT_LINE ||
        screen == DISPLAY_EDITOR_NUMBERING || screen == DISPLAY_EDITOR_MEMO_PROMPT ||
        screen == DISPLAY_RT_EDITOR_EXISTING_LINE || screen == DISPLAY_EDITOR_RETRY_CONFIRM ||
        (screen == DISPLAY_READER_MORE && s->ui_binding.active == session_ui_rtbbs()) ||
        (screen >= DISPLAY_WANI_SIGNATURE_INSERT_FAILED &&
         screen <= DISPLAY_WANI_SIGNATURE_LIMIT) ||
        (screen >= DISPLAY_WANI_PERSONAL_SIZE && screen <= DISPLAY_WANI_PERSONAL_INSERT_ERROR) ||
        screen == DISPLAY_RTBBS_MAIL_COMPOSE || screen == DISPLAY_RTBBS_MAIL_UNAVAILABLE ||
        screen == DISPLAY_RTBBS_MAIL_STORAGE || screen == DISPLAY_RTBBS_MAIL_DRAFT_DETAIL ||
        screen == DISPLAY_RTBBS_MAIL_DRAFT_ATTACHMENT ||
        screen == DISPLAY_RTBBS_MAIL_ATTACHMENT_MISSING || screen == DISPLAY_RTBBS_MAIL_ATTACHED ||
        screen == DISPLAY_RTBBS_MAIL_DETACHED;
    const int editor_talk =
        screen == DISPLAY_TALK_SELECT || screen == DISPLAY_TALK_BLOCKED ||
        screen == DISPLAY_TALK_PROMPT || screen == DISPLAY_TALK_OPEN ||
        screen == DISPLAY_TALK_OUTSIDE_END ||
        (ui.editing && s->ui_binding.active == session_ui_rtbbs() &&
         (screen == DISPLAY_ONLINE_ROW || screen == DISPLAY_ONLINE_END ||
          screen == DISPLAY_RT_CALL_RESULT ||
          (ui.chatting &&
           ((screen >= DISPLAY_WIRE_IN && screen <= DISPLAY_CHAT_LEFT) ||
            (screen >= DISPLAY_RT_CHAT_RECEIVE && screen <= DISPLAY_RT_CHAT_SETTINGS_END)))));
    if (ui.editing && !editor_screen && !editor_talk) {
        return 0;
    }
    if ((editor_screen || editor_talk) && *s->connection.connector_token) {
        return 0;
    }
    return 1;
}

static int role_allows_menu(const Session *s, DisplayScreen screen, const DisplayMenuView *menu) {
    if ((screen == DISPLAY_ADMIN_MENU || screen == DISPLAY_RT_LOGIN_ADMIN ||
         screen == DISPLAY_ADMIN_CONNECTIONS_HEADING || screen == DISPLAY_ADMIN_CONNECTION_ROW ||
         screen == DISPLAY_ADMIN_CONNECTIONS_FOOTER || screen == DISPLAY_HELP_ADMIN ||
         screen == DISPLAY_HELP_ADMIN_CONNECTIONS || screen == DISPLAY_HELP_ADMIN_FILES ||
         screen == DISPLAY_HELP_ADMIN_MEMBERS || screen == DISPLAY_HELP_ADMIN_BOARDS ||
         screen == DISPLAY_HELP_ADMIN_STORAGE || screen == DISPLAY_DISCONNECT_CONFIRM ||
         screen == DISPLAY_SHUTDOWN_CONFIRM || screen == DISPLAY_ADMIN_CONTROL_RESULT ||
         screen == DISPLAY_ADMIN_BOARD_DELETE || screen == DISPLAY_ADMIN_BOARD_CASCADE ||
         screen == DISPLAY_ADMIN_MEMBER_REJECT || screen == DISPLAY_ADMIN_APPLICATION_DELETE ||
         screen == DISPLAY_ADMIN_MEMBER_DELETE || screen == DISPLAY_RTBBS_APPLICATIONS_HEADING ||
         screen == DISPLAY_RTBBS_APPLICATIONS_ROW || screen == DISPLAY_RTBBS_APPLICATIONS_FOOTER ||
         screen == DISPLAY_RTBBS_APPLICATION_DETAIL || screen == DISPLAY_RTBBS_APPLICATION_FIELD ||
         screen == DISPLAY_RTBBS_APPLICATION_END || screen == DISPLAY_RTBBS_APPLICATION_UPDATED ||
         screen == DISPLAY_RTBBS_ADMIN_PROFILE_SAVED || screen == DISPLAY_RTBBS_MEMBER_SUSPENDED ||
         screen == DISPLAY_RTBBS_MEMBER_RESUMED ||
         (screen == DISPLAY_RTBBS_MEMBER_REMOVED && (!menu || menu->member_removal != 3))) &&
        (!s->core.user || !s->core.admin)) {
        return 0;
    }
    if ((screen == DISPLAY_SIGOP_MENU || screen == DISPLAY_RT_MENU_SIGOP_HINT) &&
        (!s->core.user || !s->core.sigop)) {
        return 0;
    }
    if ((screen == DISPLAY_HELP_SIGOP || screen == DISPLAY_GUIDE_RT_SIGOP_HELP_LINK ||
         screen == DISPLAY_MANAGEMENT_MENU ||
         (screen == DISPLAY_MANAGE_RESULT && !strcmp(session_ui_name(s), "wani-bbs"))) &&
        (!s->core.user || (!s->core.admin && !s->core.sigop))) {
        return 0;
    }
    return 1;
}

static int menu_ansi(const Session *s, DisplayScreen screen, const DisplayMenuView *menu,
                     int ansi) {
    if (s->connection.suppress_ansi) {
        ansi = 0;
    }
    int ansi_mode = ansi && use_ansi ? DISPLAY_ANSI_FULL : DISPLAY_ANSI_OFF;
    if (ansi && !use_ansi && screen == DISPLAY_MAIN_MENU && menu && menu->title_emphasis) {
        ansi_mode = DISPLAY_ANSI_BOLD_ONLY;
    }
    return ansi_mode;
}

static unsigned menu_width(const Session *s, DisplayScreen screen) {
    unsigned width = s->connection.columns ? s->connection.columns - 1 : 0;
    /* The classic pager prompt is a single input marker, even on narrow
     * terminals. Let the terminal wrap it without inserting a hard break. */
    if (screen == DISPLAY_READER_MORE && s->ui_binding.active == session_ui_rtbbs()) {
        width = 0;
    }
    /* Keep group lists and delimited settings reusable as command arguments.
     * Let the terminal wrap these records visually. */
    if (screen == DISPLAY_RTBBS_MEMBER_RIGHTS || screen == DISPLAY_RTBBS_BOARD_INFO ||
        screen == DISPLAY_RTBBS_BOARD_OPTIONS || screen == DISPLAY_VAULT_SETTINGS ||
        screen == DISPLAY_GUIDE_REG_ACTIVE || screen == DISPLAY_GUIDE_REG_PENDING ||
        screen == DISPLAY_GUIDE_REG_RESERVED) {
        width = 0;
    }
    /* Keep the commands in single-line account reminders intact. The terminal
     * wraps the line visually without inserting CRLF into e.g. MAIL DRAFT. */
    if (screen >= DISPLAY_GUIDE_RT_LOGIN_UNREAD && screen <= DISPLAY_GUIDE_RT_MAIL_ARRIVED) {
        width = 0;
    }
    return width;
}

static int render_menu(const Session *s, DisplayScreen screen, const DisplayMenuView *menu,
                       int ansi, int progress, MenuSources sources, char *text, size_t capacity) {
    if ((!resources && !stock_menus) || s->connection.door || (!progress && s->connection.zmodem) ||
        s->connection.binary || s->connection.legacy_connector) {
        return 0;
    }
    SessionUiSnapshot ui = session_ui_snapshot(s);
    if (!ui.menu) {
        return 0;
    }
    if (ui.secret || (ui.editing && editing_notice(screen))) {
        if (*s->connection.connector_token || menu || (ui.secret && !credential_screen(screen))) {
            return 0;
        }
        return render_restricted(s, ui.language, screen, sources, text, capacity);
    }
    if (!editor_allows_menu(s, ui, screen) || !role_allows_menu(s, screen, menu)) {
        return 0;
    }
    int ansi_mode = menu_ansi(s, screen, menu, ansi);
    unsigned width = menu_width(s, screen);
    DisplayContext view = {
        .ui = session_ui_name(s),
        .language = session_display_language(s, ui.language),
        .user = s->core.user ? s->core.username : "",
        .automatic_id = members_auto_ids(),
        .registration_closed = members_registration_mode() == 2,
        .connection = s->core.id,
        .member = s->core.user != 0,
        .admin = s->core.user && s->core.admin,
        .sigop = s->core.user && s->core.sigop,
        .mail = board_feature_enabled("mail"),
        .chat = board_feature_enabled("chat"),
        .vault = board_feature_enabled("vault"),
        .binary_transfer = session_helper_transfer_available(s),
        .menu = menu ? *menu : (DisplayMenuView){0},
        .theme = s->connection.display_theme,
        .local_only = sources == MENU_LOCAL_ONLY,
        .caps = {.ansi = ansi_mode,
                 .width = width,
                 .bell = screen == DISPLAY_ERIKA_INCOMING_TELEGRAM && menu && menu->telegram_bell}};
    return render_context(sources, screen, &view, text, capacity);
}

int session_display_prefer_panel(const Session *s, DisplayScreen menu, DisplayScreen panel) {
    const char *language = session_display_language(s, session_ui_snapshot(s).language);
    return display_resources_prefer_panel(resources, menu, panel, session_ui_name(s), language);
}

int session_display_render_menu(Session *s, DisplayScreen screen, const DisplayMenuView *menu,
                                int ansi, char *text, size_t capacity) {
    return render_menu(s, screen, menu, ansi, 0, MENU_ALL_RESOURCES, text, capacity);
}

/* Transport notices can run before authentication finishes. Only expose the
 * display language, UI and codec, even when the station supplies the template. */
static int render_plain_notice(const Session *s, Language language, DisplayScreen screen,
                               const char *codec, char *text, size_t capacity) {
    const DisplayContext view = {.ui = session_ui_name(s),
                                 .language = session_display_language(s, language),
                                 .menu = {.charset_name = codec}};
    return render_context(MENU_ALL_RESOURCES, screen, &view, text, capacity);
}

static DisplayScreen rtbbs_reply_screen(MessageId message, const UiReplyData *data) {
    switch (message) {
    case MSG_SELECT_BOARD:
        return DISPLAY_RT_SELECT_BOARD_TEXT;
    case MSG_MEMBER_SELECT:
        return DISPLAY_RT_MEMBER_SELECT_TEXT;
    case MSG_AUDIT_SELECT:
        return DISPLAY_RT_AUDIT_SELECT_TEXT;
    case MSG_FILE_SELECT:
        return DISPLAY_RT_FILE_SELECT_TEXT;
    case MSG_READ_ARTICLE:
        return DISPLAY_RT_READ_ARTICLE_TEXT;
    case MSG_EDIT:
        return DISPLAY_RT_EDIT_TEXT;
    case MSG_DRAFT_HINT:
        return DISPLAY_RT_DRAFT_HINT_TEXT;
    case MSG_ROLE_ADMIN:
        return DISPLAY_RT_ROLE_ADMIN_TEXT;
    case MSG_AUDIT_NAV:
        return DISPLAY_RT_AUDIT_NAV_TEXT;
    case MSG_DRAFT_TITLE:
        return DISPLAY_RT_DRAFT_TITLE_TEXT;
    case MSG_LOGGED_IN:
        return DISPLAY_RT_LOGGED_IN_TEXT;
    case MSG_BOARD_SELECTED:
        return DISPLAY_RT_BOARD_SELECTED_TEXT;
    case MSG_REPORT_NEXT:
        return DISPLAY_RT_REPORT_NEXT_TEXT;
    case MSG_NEXT_PAGE:
        return DISPLAY_RT_NEXT_PAGE_TEXT;
    case MSG_WITHDRAW_CONFIRM:
        return DISPLAY_RT_WITHDRAW_CONFIRM_TEXT;
    case MSG_ARTICLE:
        return data->footer ? DISPLAY_RT_ARTICLE_END_TEXT : DISPLAY_RT_ARTICLE_TEXT;
    case MSG_NOTE_ROW:
        return DISPLAY_RT_NOTE_ROW_TEXT;
    case MSG_PREVIEW:
        return data->footer ? DISPLAY_RT_PREVIEW_END_TEXT : DISPLAY_RT_PREVIEW_TEXT;
#define DISPLAY_GUIDE(name)
#define RT_ERROR(id)                                                                               \
    case MSG_##id:                                                                                 \
        return DISPLAY_GUIDE_RT_##id;
#define RT_RESULT(id)                                                                              \
    case MSG_##id:                                                                                 \
        return DISPLAY_GUIDE_RT_RESULT_##id;
#include "display_guides.def"
#undef DISPLAY_GUIDE
    default:
        return DISPLAY_SCREEN_COUNT;
    }
}

/* These complete replies can arrive during an editor or login exchange. Give
 * templates only the formatted result fields and the selected locale. */
int session_display_rtbbs_reply(void *context, MessageId message, const UiReplyData *data,
                                char *text, size_t capacity) {
    DisplayScreen screen = rtbbs_reply_screen(message, data);
    if (screen == DISPLAY_SCREEN_COUNT) {
        return 0;
    }
    const Session *s = context;
    const SessionUiSnapshot ui = session_ui_snapshot(s);
    const DisplayListRow row = {.id = data->item,
                                .parent = data->related,
                                .title = data->title,
                                .author = data->author,
                                .number = data->number,
                                .size = data->size,
                                .replies = data->replies,
                                .date = data->date,
                                .number_text = data->unread};
    const DisplayContext view = {
        .ui = "rtbbs",
        .language = session_display_language(s, ui.language),
        .menu = {.row = &row, .list = {.next = data->next, .query = data->query}}};
    if (render_context(MENU_ALL_RESOURCES, screen, &view, text, capacity)) {
        return 1;
    }
    int n = snprintf(text, capacity, "%s", message_text(ui.language, MSG_MENU_UNAVAILABLE));
    return n >= 0 && (size_t)n < capacity;
}

/* A label may become a list value or chat payload. Render with no terminal
 * controls or session data, then remove only the catalog line ending. */
int session_display_label(const Session *s, DisplayScreen screen, char *text, size_t capacity) {
    const SessionUiSnapshot ui = session_ui_snapshot(s);
    if (!ui.menu || ui.secret || s->connection.binary || s->connection.zmodem ||
        s->connection.door || session_uses_connector(s) ||
        !render_plain_notice(s, ui.language, screen, NULL, text, capacity)) {
        return 0;
    }
    size_t length = strlen(text);
    if (length < 3 || strcmp(text + length - 2, "\r\n")) {
        return 0;
    }
    text[length - 2] = 0;
    return !strpbrk(text, "\r\n\t");
}

/* Format before RTBBS queues a notice. Its audience policy decides when to
 * deliver, including notices received during secret input or a file transfer. */
int session_display_announcement(const Session *s, MessageId id, uint32_t seconds, const char *body,
                                 char *text, size_t capacity) {
    DisplayScreen screen;
    switch (id) {
    case MSG_ADMIN_NOTICE:
        screen = DISPLAY_GUIDE_ADMIN_NOTICE;
        break;
    case MSG_SHUTDOWN_NOTICE:
        screen = DISPLAY_GUIDE_SHUTDOWN_NOTICE;
        break;
    case MSG_SHUTDOWN_CANCELLED:
        screen = DISPLAY_GUIDE_SHUTDOWN_CANCELLED;
        break;
    case MSG_SHUTDOWN_STOPPING:
        screen = DISPLAY_GUIDE_SHUTDOWN_STOPPING;
        break;
    default:
        return 0;
    }
    const SessionUiSnapshot ui = session_ui_snapshot(s);
    if (!ui.menu || session_uses_connector(s)) {
        return 0;
    }
    const DisplayContext view = {.ui = session_ui_name(s),
                                 .language = session_display_language(s, ui.language),
                                 .menu = {.notice_text = body, .notice_seconds = seconds}};
    if (render_context(MENU_ALL_RESOURCES, screen, &view, text, capacity)) {
        return 1;
    }
    int n = snprintf(text, capacity, "%s", message_text(ui.language, MSG_MENU_UNAVAILABLE));
    return n >= 0 && (size_t)n < capacity;
}

int session_display_render_charset_notice(const Session *s, DisplayScreen screen, const char *codec,
                                          char *text, size_t capacity) {
    if (screen != DISPLAY_GUIDE_CHARSET_RESTORED &&
        screen != DISPLAY_GUIDE_CHARSET_RESTORE_FAILED && screen != DISPLAY_GUIDE_CHARSET_RETRY)
        return 0;
    const SessionUiSnapshot ui = session_ui_snapshot(s);
    if (!ui.menu || s->connection.door || s->connection.binary || s->connection.zmodem ||
        session_uses_connector(s)) {
        return 0;
    }
    return render_plain_notice(s, ui.language, screen, codec, text, capacity);
}

/* The Door start notice is written at handoff, after admission. Only the UI
 * and language are needed. Keep terminal controls and session data out of
 * these runtime notices, including when an operator overrides their text. */
int session_display_runtime_notice(const Session *s, SessionNotice kind, char *text,
                                   size_t capacity) {
    if (s->connection.binary || s->connection.zmodem || session_uses_connector(s) ||
        (s->connection.door && kind != SESSION_NOTICE_DOOR)) {
        return 0;
    }
    SessionUiSnapshot ui = session_ui_snapshot(s);
    if (!ui.menu || ui.secret)
        return 0;
    DisplayScreen screen;
    switch (kind) {
    case SESSION_NOTICE_DOOR:
        screen = DISPLAY_SESSION_DOOR;
        break;
    case SESSION_NOTICE_TIME_WARNING:
        screen = DISPLAY_SESSION_TIME_WARNING;
        break;
    case SESSION_NOTICE_TIME_GRACE:
        screen = DISPLAY_SESSION_TIME_GRACE;
        break;
    case SESSION_NOTICE_IDLE_WARNING:
        screen = DISPLAY_SESSION_IDLE_WARNING;
        break;
    case SESSION_NOTICE_IDLE_CLOSED:
        screen = DISPLAY_SESSION_IDLE_CLOSED;
        break;
    default:
        return 0;
    }
    return render_plain_notice(s, ui.language, screen, NULL, text, capacity);
}

static int render_transfer(const Session *s, DisplayScreen screen,
                           const DisplayTransferView *transfer, char *text, size_t capacity) {
    return !*s->connection.connector_token &&
           render_menu(s, screen, &(DisplayMenuView){.transfer = transfer}, 0, 0,
                       MENU_ALL_RESOURCES, text, capacity);
}

int session_display_emit_transfer(Session *s, DisplayScreen screen,
                                  const DisplayTransferView *transfer) {
    char text[1024];
    if (!render_transfer(s, screen, transfer, text, sizeof(text))) {
        return 0;
    }
    session_impl_queue_text(s, text);
    return 1;
}

int session_display_transfer_progress(const Session *s, unsigned percent, uint64_t bytes,
                                      uint64_t total, char *text, size_t capacity) {
    if (!s->connection.zmodem || *s->connection.connector_token)
        return 0;
    const DisplayTransferView transfer = {.percent = percent, .bytes = bytes, .total = total};
    /* Runtime calls this only for the registration notice on the drained wire. */
    return render_menu(s, DISPLAY_TRANSFER_PROGRESS, &(DisplayMenuView){.transfer = &transfer}, 0,
                       1, MENU_ALL_RESOURCES, text, capacity);
}

/* A missing resource must not cancel a Door launch or terminate the session.
 * Suppressed notices produce no bytes on a protected stream. */
int session_display_terminal_notice(const Session *s, SessionNotice kind, unsigned percent,
                                    uint64_t bytes, uint64_t total, char *out, size_t size) {
    if (!size)
        return 0;
    out[0] = 0;
    SessionUiSnapshot ui = session_ui_snapshot(s);
    if (s->connection.binary || session_uses_connector(s) || ui.secret ||
        (s->connection.door && kind != SESSION_NOTICE_DOOR) ||
        (s->connection.zmodem && kind != SESSION_NOTICE_PROGRESS)) {
        return 1;
    }
    switch (kind) {
    case SESSION_NOTICE_PROGRESS:
        if (!s->connection.zmodem)
            return 1;
        if (session_display_transfer_progress(s, percent, bytes, total, out, size))
            return 1;
        break;
    case SESSION_NOTICE_DOOR:
    case SESSION_NOTICE_TIME_WARNING:
    case SESSION_NOTICE_TIME_GRACE:
    case SESSION_NOTICE_IDLE_WARNING:
    case SESSION_NOTICE_IDLE_CLOSED:
        if (session_display_runtime_notice(s, kind, out, size))
            return 1;
        break;
    default:
        return 0;
    }
    int n = snprintf(out, size, "%s", message_text(ui.language, MSG_NOTICE_UNAVAILABLE));
    return n >= 0 && (size_t)n < size;
}

DisplayScreen session_display_transfer_ready(TransferPromptSet prompts, int mode,
                                             unsigned protocol) {
    if (prompts == TRANSFER_PROMPTS_MMM) {
        switch (mode) {
        case ZHOST_RECEIVE_BINARY:
            return DISPLAY_GUIDE_PERSONAL_BINARY_READY;
        case ZHOST_SEND_BINARY:
            return DISPLAY_GUIDE_PERSONAL_SEND_READY;
        case ZHOST_RECEIVE_PERSONAL:
            return DISPLAY_TRANSFER_PERSONAL_READY;
        }
    }
    if (protocol) {
        return DISPLAY_TRANSFER_READY;
    }
    switch (mode) {
    case VAULT_SEND_BATCH:
    case MAIL_SEND_BATCH:
        return DISPLAY_TRANSFER_BATCH_SEND_READY;
    case VAULT_UPLOAD_BATCH:
    case MAIL_UPLOAD_BATCH:
    case MAIL_RESUME_BATCH:
        return DISPLAY_TRANSFER_BATCH_RECEIVE_READY;
    case VAULT_RESUME_BATCH:
        return prompts == TRANSFER_PROMPTS_CLASSIC ? DISPLAY_TRANSFER_BATCH_RECEIVE_READY
                                                   : DISPLAY_TRANSFER_ZMODEM_READY;
    default:
        return DISPLAY_TRANSFER_ZMODEM_READY;
    }
}

int session_display_prepare_transfer(const Session *s, TransferPromptSet prompts,
                                     TransferStartNotice *notice) {
    notice->screen = session_display_transfer_ready(prompts, s->connection.zmodem_receive,
                                                    s->connection.zmodem_protocol);
    return render_transfer(s, notice->screen, NULL, notice->text, sizeof(notice->text));
}

DisplayScreen session_display_transfer_error(int recovery) {
    static const DisplayScreen detail[] = {
        DISPLAY_TRANSFER_RESUME_NO_PENDING, DISPLAY_TRANSFER_RESUME_MISMATCH,
        DISPLAY_TRANSFER_RESUME_RECEIVER, DISPLAY_TRANSFER_TIMEOUT};
    if (recovery >= 2 && recovery <= 5)
        return detail[recovery - 2];
    return recovery ? DISPLAY_TRANSFER_RECOVERY : DISPLAY_TRANSFER_FAILED;
}

int session_display_render(Session *s, DisplayScreen screen, int ansi, char *text,
                           size_t capacity) {
    return session_display_render_menu(s, screen, NULL, ansi, text, capacity);
}

int session_display_render_help(Session *s, DisplayScreen screen, int have_legacy,
                                int explicit_legacy, int ansi, char *text, size_t capacity) {
    MenuSources sources = !have_legacy      ? MENU_ALL_RESOURCES
                          : explicit_legacy ? MENU_LOCAL_ONLY
                                            : MENU_CONFIGURED;
    return render_menu(s, screen, NULL, ansi, 0, sources, text, capacity);
}

int session_display_emit_menu(Session *s, DisplayScreen screen, const DisplayMenuView *menu) {
    char text[DISPLAY_OUTPUT_MAX];
    if (!session_display_render_menu(s, screen, menu, 1, text, sizeof(text)))
        return 0;
    session_impl_queue_text(s, text);
    return 1;
}

int session_display_emit(Session *s, DisplayScreen screen) {
    return session_display_emit_menu(s, screen, NULL);
}

void session_display_registration(Session *s, const RegistrationReceipt *receipt) {
    DisplayScreen screen;
    switch (receipt->status) {
    case REG_ACTIVE:
        if (!receipt->automatic)
            return;
        screen = DISPLAY_GUIDE_REG_ACTIVE;
        break;
    case REG_PENDING:
        screen = DISPLAY_GUIDE_REG_PENDING;
        break;
    case REG_RESERVED:
        screen = DISPLAY_GUIDE_REG_RESERVED;
        break;
    case REG_CLOSED:
        screen = DISPLAY_GUIDE_REG_CLOSED;
        break;
    case REG_INVALID:
        screen = DISPLAY_GUIDE_REG_INVALID;
        break;
    case REG_STORAGE:
        screen = DISPLAY_GUIDE_REG_STORAGE;
        break;
    case REG_REJECTED:
        screen = DISPLAY_GUIDE_REG_FAILED;
        break;
    default:
        return;
    }
    const DisplayMenuView view = {.issued_id = receipt->login};
    char text[DISPLAY_OUTPUT_MAX];
    int rendered = session_display_render_menu(s, screen, &view, 0, text, sizeof(text));
    if (rendered)
        session_impl_queue_text(s, text);
    else
        session_display_unavailable(s);
    /* Catalog validation guarantees the entire ID in every receipt.
     * Keep the typed login available even without a usable catalog. */
    if (!rendered && *receipt->login) {
        session_impl_queue_text(s, receipt->login);
        session_impl_queue_text(s, "\r\n");
    }
}

void session_display_station(Session *s, DisplayScreen screen, const char *legacy) {
    SessionUiSnapshot ui = session_ui_snapshot(s);
    if (!ui.menu || ui.secret || ui.editing || s->connection.door || s->connection.zmodem ||
        s->connection.binary || session_uses_connector(s)) {
        return;
    }
    char text[DISPLAY_OUTPUT_MAX];
    if (render_menu(s, screen, NULL, 1, 0, legacy ? MENU_CONFIGURED : MENU_ALL_RESOURCES, text,
                    sizeof(text)))
        session_impl_queue_text(s, text);
    else if (legacy)
        session_impl_queue_text(s, legacy);
    else if (screen == DISPLAY_SYSINFO)
        session_display_unavailable(s);
}

void session_display_unavailable(Session *s) {
    session_impl_queue_text(s, message_text(session_ui_snapshot(s).language, MSG_MENU_UNAVAILABLE));
}

void session_display_wrapped_menu(Session *s, DisplayScreen screen, const DisplayMenuView *view) {
    char text[DISPLAY_OUTPUT_MAX];
    if (session_display_render_menu(s, screen, view, 1, text, sizeof(text)))
        session_menu_wrap(s, text);
    else
        session_display_unavailable(s);
}

void session_display_menu_or_notice(Session *s, DisplayScreen screen, const DisplayMenuView *view) {
    const SessionUiSnapshot ui = session_ui_snapshot(s);
    if (!ui.menu || s->connection.door || s->connection.zmodem || s->connection.binary ||
        s->connection.legacy_connector ||
        (ui.secret && (view || *s->connection.connector_token || !credential_screen(screen))))
        return;
    if (!session_display_emit_menu(s, screen, view))
        session_display_unavailable(s);
}

void session_display_version(Session *s) {
    const DisplayListRow version = {.title = LINER_VERSION_TEXT};
    session_display_menu_or_notice(s, DISPLAY_RUNTIME_VERSION, &(DisplayMenuView){.row = &version});
}

void session_display_scan_rows(Session *s, DisplayScreen screen, const MmmScanList *list,
                               ScanRowPolicy policy) {
    for (unsigned i = 0; i < list->count; i++) {
        const DisplayListRow row = {.id = list->rows[i].board, .title = list->rows[i].title};
        const DisplayMenuView view = {.row = &row};
        if (policy == SCAN_ROWS_WRAPPED) {
            session_display_wrapped_menu(s, screen, &view);
        } else {
            session_display_menu_or_notice(s, screen, &view);
        }
    }
}

int session_display_render_list(Session *s, DisplayListKind kind, DisplayListView view,
                                const DisplayListRow *rows, size_t count, int ansi, char *text,
                                size_t capacity) {
    static const struct {
        DisplayScreen heading, row, footer;
    } screens[] = {
        [DISPLAY_BOARD_ROWS] = {DISPLAY_BOARD_LIST_HEADING, DISPLAY_BOARD_LIST_ROW,
                                DISPLAY_BOARD_LIST_FOOTER},
        [DISPLAY_ARTICLE_ROWS] = {DISPLAY_ARTICLE_LIST_HEADING, DISPLAY_ARTICLE_LIST_ROW,
                                  DISPLAY_ARTICLE_LIST_FOOTER},
        [DISPLAY_TREE_ROWS] = {DISPLAY_TREE_HEADING, DISPLAY_TREE_ROW, DISPLAY_TREE_FOOTER},
        [DISPLAY_SCAN_ROWS] = {DISPLAY_SCAN_HEADING, DISPLAY_SCAN_ROW, DISPLAY_SCAN_FOOTER},
        [DISPLAY_MAIL_ROWS] = {DISPLAY_MAIL_LIST_HEADING, DISPLAY_MAIL_LIST_ROW,
                               DISPLAY_MAIL_LIST_FOOTER},
        [DISPLAY_ATTACHMENT_ROWS] = {DISPLAY_MAIL_FILES_HEADING, DISPLAY_MAIL_FILES_ROW,
                                     DISPLAY_MAIL_FILES_FOOTER},
        [DISPLAY_FILE_ROWS] = {DISPLAY_FILES_HEADING, DISPLAY_FILES_ROW, DISPLAY_FILES_FOOTER},
        [DISPLAY_DIRECTORY_ROWS] = {DISPLAY_DIRECTORIES_HEADING, DISPLAY_DIRECTORIES_ROW,
                                    DISPLAY_DIRECTORIES_FOOTER},
        [DISPLAY_VAULT_BOARD_ROWS] = {DISPLAY_VAULT_BOARDS_HEADING, DISPLAY_VAULT_BOARDS_ROW,
                                      DISPLAY_VAULT_BOARDS_FOOTER},
        [DISPLAY_VAULT_CATEGORY_ROWS] = {DISPLAY_VAULT_CATEGORIES_HEADING,
                                         DISPLAY_VAULT_CATEGORIES_ROW,
                                         DISPLAY_VAULT_CATEGORIES_FOOTER},
        [DISPLAY_VAULT_EVENT_ROWS] = {DISPLAY_VAULT_AUDIT_HEADING, DISPLAY_VAULT_AUDIT_ROW,
                                      DISPLAY_VAULT_AUDIT_FOOTER},
        [DISPLAY_BOARD_ACCESS_ROWS] = {DISPLAY_RTBBS_BOARD_ACCESS_HEADING,
                                       DISPLAY_RTBBS_BOARD_ACCESS_ROW,
                                       DISPLAY_BOARD_HISTORY_FOOTER},
        [DISPLAY_BOARD_HISTORY_ROWS] = {DISPLAY_BOARD_HISTORY_HEADING, DISPLAY_BOARD_HISTORY_ROW,
                                        DISPLAY_BOARD_HISTORY_FOOTER},
        [DISPLAY_MEMBER_ROWS] = {DISPLAY_RT_MEMBERS_HEADING, DISPLAY_RT_MEMBER_ROW,
                                 DISPLAY_RT_MEMBERS_FOOTER},
        [DISPLAY_AUDIT_ROWS] = {DISPLAY_RT_AUDIT_HEADING, DISPLAY_RT_AUDIT_ROW,
                                DISPLAY_RT_AUDIT_FOOTER},
        [DISPLAY_DOWNLOAD_HISTORY_ROWS] = {DISPLAY_DOWNLOAD_HISTORY_HEADING,
                                           DISPLAY_DOWNLOAD_HISTORY_ROW, DISPLAY_DOWNLOAD_FOOTER},
        [DISPLAY_DOWNLOAD_STATS_ROWS] = {DISPLAY_DOWNLOAD_STATS_HEADING, DISPLAY_DOWNLOAD_STATS_ROW,
                                         DISPLAY_DOWNLOAD_FOOTER},
        [DISPLAY_ACTIVITY_LOG_ROWS] = {DISPLAY_ACTIVITY_LOG_HEADING, DISPLAY_ACTIVITY_LOG_ROW,
                                       DISPLAY_ACTIVITY_FOOTER},
        [DISPLAY_ACTIVITY_TABLE_ROWS] = {DISPLAY_ACTIVITY_TABLE_HEADING, DISPLAY_ACTIVITY_TABLE_ROW,
                                         DISPLAY_ACTIVITY_FOOTER}};
    size_t limit = kind == DISPLAY_DIRECTORY_ROWS ? DISPLAY_DIRECTORY_MAX : DISPLAY_LIST_MAX;
    if (count > limit || (unsigned)kind >= sizeof(screens) / sizeof(*screens))
        return 0;
    if (capacity > DISPLAY_OUTPUT_MAX)
        capacity = DISPLAY_OUTPUT_MAX;
    DisplayMenuView menu = {
        .list = view, .row_count = count, .mail_sent = view.mail_sent, .file_path = view.path};
    if (!session_display_render_menu(s, screens[kind].heading, &menu, ansi, text, capacity))
        return 0;
    size_t used = strlen(text);
    for (size_t i = 0; i < count; i++) {
        menu.row = &rows[i];
        if (!session_display_render_menu(s, screens[kind].row, &menu, ansi, text + used,
                                         capacity - used))
            return 0;
        used += strlen(text + used);
    }
    menu.row = NULL;
    if (view.next || view.show_footer)
        return session_display_render_menu(s, screens[kind].footer, &menu, ansi, text + used,
                                           capacity - used);
    return 1;
}

int session_display_emit_list(Session *s, DisplayListKind kind, DisplayListView view,
                              const DisplayListRow *rows, size_t count) {
    char text[DISPLAY_OUTPUT_MAX];
    if (!session_display_render_list(s, kind, view, rows, count, 1, text, sizeof(text)))
        return 0;
    session_impl_queue_text(s, text);
    return 1;
}

static void mail_rows(const MailPage *page, DisplayListRow rows[DISPLAY_LIST_MAX]) {
    for (unsigned i = 0; i < page->count; i++) {
        const MailSummary *item = &page->rows[i];
        rows[i] = (DisplayListRow){.id = item->id,
                                   .title = item->title,
                                   .author = item->from,
                                   .recipient = item->to,
                                   .unread = !item->read};
    }
}

static void attachment_rows(const MailFilePage *page, DisplayListRow rows[DISPLAY_LIST_MAX]) {
    for (unsigned i = 0; i < page->count; i++) {
        const MailFileInfo *file = &page->rows[i];
        rows[i] = (DisplayListRow){
            .id = file->id, .size = file->size, .title = file->name, .active = file->active};
    }
}

int session_display_render_mail_list(Session *s, const OperationPage *page, DisplayListView view,
                                     int ansi, char *text, size_t capacity) {
    DisplayListRow rows[DISPLAY_LIST_MAX];
    if (page->kind == OPERATION_PAGE_MAIL) {
        const MailPage *mail = &page->data.mail;
        if (mail->count > sizeof(mail->rows) / sizeof(mail->rows[0]) ||
            mail->count > DISPLAY_LIST_MAX) {
            return 0;
        }
        mail_rows(mail, rows);
        view.next = mail->next;
        return session_display_render_list(s, DISPLAY_MAIL_ROWS, view, rows, mail->count, ansi,
                                           text, capacity);
    }
    if (page->kind == OPERATION_PAGE_MAIL_FILES) {
        const MailFilePage *files = &page->data.mail_files;
        if (files->count > sizeof(files->rows) / sizeof(files->rows[0]) ||
            files->count > DISPLAY_LIST_MAX) {
            return 0;
        }
        attachment_rows(files, rows);
        view.next = files->next;
        return session_display_render_list(s, DISPLAY_ATTACHMENT_ROWS, view, rows, files->count,
                                           ansi, text, capacity);
    }
    return 0;
}

int session_display_emit_vault_children(Session *s, const VaultQueryChildren *page,
                                        DisplayListView view, int numbered) {
    DisplayListRow rows[DISPLAY_DIRECTORY_MAX];
    _Static_assert(DISPLAY_DIRECTORY_MAX == sizeof(page->rows) / sizeof(page->rows[0]),
                   "directory display must hold a complete query page");
    if (page->count > DISPLAY_DIRECTORY_MAX) {
        return 0;
    }
    for (size_t i = 0; i < page->count; i++) {
        const VaultQueryChild *child = &page->rows[i];
        rows[i] = (DisplayListRow){.title = child->name,
                                   .description = child->display,
                                   .number = numbered ? (unsigned)i + 1 : 0};
    }
    view.next = page->next;
    return session_display_emit_list(s, DISPLAY_DIRECTORY_ROWS, view, rows, page->count);
}

int session_display_render_vault_files(Session *s, const VaultQueryFiles *page,
                                       DisplayListView view, int ansi, char *text,
                                       size_t capacity) {
    DisplayListRow rows[DISPLAY_LIST_MAX];
    _Static_assert(DISPLAY_LIST_MAX == sizeof(page->rows) / sizeof(page->rows[0]),
                   "file display must hold a complete query page");
    _Static_assert(DISPLAY_LIST_MAX == sizeof(page->downloads) / sizeof(page->downloads[0]),
                   "each file must have a download count");
    if (page->count > DISPLAY_LIST_MAX) {
        return 0;
    }
    for (size_t i = 0; i < page->count; i++) {
        const VaultEntry *file = &page->rows[i];
        rows[i] = (DisplayListRow){.id = file->id,
                                   .size = file->size,
                                   .title = file->name,
                                   .description = file->description,
                                   .author = file->publisher,
                                   .downloads = page->downloads[i],
                                   .ascii = file->ascii};
    }
    view.next = page->next;
    return session_display_render_list(s, DISPLAY_FILE_ROWS, view, rows, page->count, ansi, text,
                                       capacity);
}

int session_display_emit_peers(Session *s, const ChatPresenceRow *peers, size_t count,
                               const unsigned *numbers) {
    if (count > CONNECTION_MAX)
        return 0;
    /* A complete standard roster can include 320 names and memos. Keep the
     * per-template limit while bounding the combined output separately. */
    char text[96 * 1024];
    DisplayMenuView menu = {.row_count = count};
    for (size_t i = 0; i < count; i++)
        menu.peer_choices |= peers[i].connection != s->core.id && peers[i].accepts_telegram;
    if (!session_display_render_menu(s, DISPLAY_PEERS_HEADING, &menu, 1, text, sizeof(text)))
        return 0;
    size_t used = strlen(text);
    for (size_t i = 0; i < count; i++) {
        const ChatPresenceRow *peer = &peers[i];
        const DisplayPeerView display = {.connection = peer->connection,
                                         .login = peer->login,
                                         .name = peer->name,
                                         .memo = peer->memo,
                                         .accepts_telegram = peer->accepts_telegram,
                                         .in_chat = peer->in_chat,
                                         .number = numbers ? numbers[i] : 0};
        menu.peer = &display;
        if (!session_display_render_menu(s, DISPLAY_PEER_ROW, &menu, 1, text + used,
                                         sizeof(text) - used))
            return 0;
        used += strlen(text + used);
    }
    menu.peer = NULL;
    if (!session_display_render_menu(s, DISPLAY_PEERS_FOOTER, &menu, 1, text + used,
                                     sizeof(text) - used))
        return 0;
    session_impl_queue_text(s, text);
    return 1;
}

int session_display_emit_admin_connections(Session *s, const ConnectionSummary *rows,
                                           size_t count) {
    if (count > CONNECTION_MAX)
        return 0;
    char text[96 * 1024];
    DisplayMenuView menu = {.row_count = count};
    if (!session_display_render_menu(s, DISPLAY_ADMIN_CONNECTIONS_HEADING, &menu, 1, text,
                                     sizeof(text)))
        return 0;
    size_t used = strlen(text);
    for (size_t i = 0; i < count; i++) {
        menu.admin_connection = &rows[i];
        if (!session_display_render_menu(s, DISPLAY_ADMIN_CONNECTION_ROW, &menu, 1, text + used,
                                         sizeof(text) - used))
            return 0;
        used += strlen(text + used);
    }
    menu.admin_connection = NULL;
    if (!session_display_render_menu(s, DISPLAY_ADMIN_CONNECTIONS_FOOTER, &menu, 1, text + used,
                                     sizeof(text) - used))
        return 0;
    session_impl_queue_text(s, text);
    return 1;
}

int session_display_render_chat_event(Session *s, const ChatEvent *event, char *text,
                                      size_t capacity) {
    DisplayScreen screen;
    switch (event->kind) {
    case 'I':
        screen = DISPLAY_WIRE_IN;
        break;
    case 'O':
        screen = DISPLAY_WIRE_OUT;
        break;
    case 'C':
        screen = DISPLAY_SYSOP_CALL;
        break;
    case 'S':
        screen = DISPLAY_CHAT_SPEECH;
        break;
    case 'J':
        screen = DISPLAY_CHAT_JOINED;
        break;
    case 'L':
    case 'X':
        screen = DISPLAY_CHAT_LEFT;
        break;
    case 'W':
        screen = DISPLAY_ONLINE_ROW;
        break;
    case 'A':
        screen = DISPLAY_RT_CHAT_RECEIVE;
        break;
    case 'M':
        screen = DISPLAY_RT_CHAT_MUTED;
        break;
    case 'E':
        screen = event->presence_end ? DISPLAY_ONLINE_END : DISPLAY_RT_CHAT_SETTINGS_END;
        break;
    default:
        return 0;
    }
    const DisplayPeerView peer = {.connection = event->connection,
                                  .login = event->login,
                                  .name = event->name,
                                  .memo = event->kind == 'W' ? event->text : NULL};
    const DisplayMenuView view = {.peer = &peer,
                                  .telegram_text = event->kind == 'W' ? NULL : event->text};
    return session_display_render_menu(s, screen, &view, 1, text, capacity);
}

int session_display_emit_boards(Session *s, const ArticleBoardsPage *page, uint32_t parent,
                                int map) {
    if (page->count > DISPLAY_LIST_MAX)
        return 0;
    char groups[DISPLAY_LIST_MAX][2];
    static const char *const indent[] = {"", "  ", "    ", "      ", "        "};
    DisplayListRow rows[DISPLAY_LIST_MAX];
    for (unsigned i = 0; i < page->count; i++) {
        const ArticleBoardRow *board = &page->rows[i];
        groups[i][0] = (char)('A' + i);
        groups[i][1] = 0;
        unsigned depth = map && !parent ? board->depth : 0;
        rows[i] = (DisplayListRow){.board = board,
                                   .number = i + 1,
                                   .group = groups[i],
                                   .indent = indent[depth > 4 ? 4 : depth],
                                   .unread = board->unread_known && board->unread};
    }
    return session_display_emit_list(
        s, DISPLAY_BOARD_ROWS, (DisplayListView){.parent = parent, .next = page->next, .map = map},
        rows, page->count);
}

int session_display_emit_doors(Session *s, const DoorListing *listing, int with_heading) {
    if (listing->count > DOOR_CATALOG_LIMIT)
        return 0;
    char text[DISPLAY_OUTPUT_MAX];
    size_t used = 0;
    if (with_heading) {
        if (!session_display_render_menu(s, DISPLAY_GAMES_MENU, NULL, 1, text, sizeof(text)))
            return 0;
        used = strlen(text);
    }
    if (!listing->count && !session_display_render_menu(s, DISPLAY_GAME_EMPTY, NULL, 1, text + used,
                                                        sizeof(text) - used))
        return 0;
    for (unsigned i = 0; i < listing->count; i++) {
        DisplayMenuView row = {.door = &listing->games[i]};
        if (!session_display_render_menu(s, DISPLAY_GAME_ROW, &row, 1, text + used,
                                         sizeof(text) - used))
            return 0;
        used += strlen(text + used);
    }
    session_impl_queue_text(s, text);
    return 1;
}
