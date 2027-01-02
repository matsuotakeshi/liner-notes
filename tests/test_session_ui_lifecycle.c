/* Real Session/registry/Core, fake worker queue and tiny non-RTBBS UI state.
 * No Session internals or RTBBS state headers are linked into this unit test. */
#include "session.h"
#include "chat.h"
#include "session_io.h"
#include "session_display.h"
#include "registration_policy.h"
#include "terminal_pager.h"
#include "zmodem_host.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct {
    SessionUiSnapshot view;
    unsigned events, board_changes, access_changes;
    char draft[32];
} State;
static unsigned cleaned, discarded, revoked, delivered, requests;
static unsigned long registered_chat;
static int registered_admin;
/* No member repository in this harness. Use the default station policy. */
int members_auto_ids(void) {
    return 0;
}
int members_registration_mode(void) {
    return 0;
}
static State *state(Session *s) {
    return s->ui_binding.state;
}
static SessionUiSnapshot snapshot(const Session *s) {
    return ((const State *)s->ui_binding.state)->view;
}
static void enter(Session *s, int initial, int menu, Language language) {
    (void)initial;
    state(s)->view.menu = menu;
    state(s)->view.language = language;
}
static void cleanup(Session *s, int reason, int notify) {
    (void)notify;
    assert(s->ui_binding.state);
    if (reason == 2) {
        discarded++;
    } else if (reason == 1) {
        assert(!s->core.user && s->core.closing);
        revoked++;
    }
    cleaned++;
    memset(state(s), 0, sizeof(State));
}
static void simple(Session *s) {
    state(s)->events++;
}
static void board_changed(Session *s) {
    state(s)->board_changes++;
    simple(s);
}
static void access_changed(Session *s) {
    state(s)->access_changes++;
    simple(s);
}
static int ready(const Session *s) {
    return !snapshot(s).editing;
}
static void line(Session *s, char *text, size_t size) {
    assert(size == 5 && !strcmp(text, "hello"));
    simple(s);
}
static int connector(Session *s, char *text, size_t size) {
    (void)s;
    (void)text;
    (void)size;
    return 0;
}
static int binary(Session *s, unsigned char byte, uint64_t now) {
    (void)byte;
    (void)now;
    simple(s);
    return 1;
}
static void prepare(Session *s, OperationRequest *q) {
    (void)q;
    simple(s);
}
static int prefs(const Session *s, OperationRequest *q) {
    if (q) {
        memset(q, 0, sizeof(*q));
        q->user = s->core.user;
        q->user_epoch = s->core.user_epoch;
    }
    return s->core.user != 0;
}
static uint64_t signature(const Session *s) {
    return ((const State *)s->ui_binding.state)->events;
}
static void text(Session *s, const char *value) {
    (void)value;
    simple(s);
}
static void menu(Session *s, int explicit_request) {
    (void)explicit_request;
    simple(s);
}
static void tick(Session *s, uint64_t now) {
    assert(s->core.now == now);
    simple(s);
}
static int upper(const Session *s, const char *text, size_t size) {
    (void)s;
    (void)text;
    (void)size;
    return 1;
}
static void input_key(Session *s, unsigned char byte) {
    (void)byte;
    state(s)->events++;
}

/* A password can start while the screen otherwise accepts immediate keys. */
static void text_controls(Session *s, SessionUiAdapter *ui) {
    assert(s->ui_binding.active == ui);
    ui->keys = ready;
    ui->key = input_key;
    SessionTextInput mode = session_text_input(s, "x", 1);
    assert(!mode.secret && mode.keys && mode.uppercase);
    assert(session_keys(s) && session_uppercase(s, "x", 1));
    unsigned before = state(s)->events;
    state(s)->view.secret = 1;
    mode = session_text_input(s, "x", 1);
    assert(mode.secret && !mode.keys && !mode.uppercase);
    assert(!session_keys(s) && !session_uppercase(s, "x", 1));
    session_key(s, 'x', 10);
    assert(state(s)->events == before);
    state(s)->view.secret = 0;
    assert(session_keys(s) && session_uppercase(s, "x", 1));
    ui->key = NULL;
    assert(!session_keys(s));
    ui->keys = NULL;
}

static int keep(Session *s, const OperationResult *r) {
    (void)s;
    (void)r;
    return 0;
}
static void result(Session *s, const OperationResult *r, SessionResultView view, uint64_t now,
                   int cancelled) {
    (void)cancelled;
    assert(s->core.now == now && !s->core.pending);
    if (r->auth > 0) {
        assert(s->core.user == (uint32_t)r->auth && s->core.user_epoch == r->user_epoch);
    }
    assert(view.status == SESSION_RESULT_OK);
    delivered++;
}
static int chat_event(Session *s, const ChatEvent *event) {
    (void)event;
    simple(s);
    return 1;
}
static void notify(Session *s, MessageId id, uint32_t number, const char *body) {
    (void)id;
    (void)number;
    (void)body;
    simple(s);
}
static void arrived(Session *s, uint32_t user) {
    (void)user;
    simple(s);
}
static void mail_notify(Session *s, uint32_t user, int deny, uint32_t revision) {
    assert(user && user == s->core.user);
    assert(deny == s->core.mail_notify_deny && revision == s->core.mail_notify_revision);
    simple(s);
}
static void finish(Session *s, int ok, unsigned id, uint64_t size, int recovery) {
    (void)ok;
    (void)id;
    (void)size;
    (void)recovery;
    assert(!s->connection.zmodem && !s->connection.zmodem_start);
    simple(s);
}
static const char *test_source(const Session *s, size_t *size) {
    (void)s;
    *size = 3;
    return "a\0b";
}
static int receive_personal(Session *s, const char *text, size_t size) {
    if (size >= sizeof(state(s)->draft)) {
        return 0;
    }
    memcpy(state(s)->draft, text, size);
    state(s)->draft[size] = 0;
    return 1;
}
static int notice(const Session *s, SessionNotice kind, unsigned number, uint64_t bytes,
                  uint64_t total, char *out, size_t size) {
    (void)s;
    (void)kind;
    (void)number;
    (void)bytes;
    (void)total;
    if (size < 5) {
        return 0;
    }
    strcpy(out, "test");
    return 1;
}
static int write_bytes(void *context, const char *text, size_t size) {
    (void)context;
    (void)text;
    (void)size;
    return 1;
}
/* Fake compiled default and worker queue replace only external ports. */
static const SessionUiAdapter adapter = {.name = "first",
                                         .state_size = sizeof(State),
                                         .snapshot = snapshot,
                                         .cleanup = cleanup,
                                         .connector_line = connector,
                                         .binary_byte = binary,
                                         .prepare_request = prepare,
                                         .preferences = prefs,
                                         .signature = signature,
                                         .scan_pause = simple,
                                         .scan_stop = simple,
                                         .board_refresh = board_changed,
                                         .access_refresh = access_changed,
                                         .chat_kick = simple,
                                         .chat_event = chat_event,
                                         .announce = text,
                                         .notify = notify,
                                         .mail_arrived = arrived,
                                         .mail_notify = mail_notify,
                                         .transfer_receipt = arrived,
                                         .personal_source = test_source,
                                         .personal_receive = receive_personal,
                                         .transfer_finish = finish,
                                         .notice = notice,
                                         .enter = enter,
                                         .leave = simple,
                                         .can_leave = ready,
                                         .line = line,
                                         .keep_position = keep,
                                         .result = result,
                                         .emit = text,
                                         .prompt = simple,
                                         .menu = menu,
                                         .help = text,
                                         .uppercase = upper,
                                         .tick = tick,
                                         .door_finish = simple};
const SessionUiAdapter *session_ui_rtbbs(void) {
    return &adapter;
}
const SessionUiAdapter *session_ui_erika_k(void) {
    static SessionUiAdapter tenth;
    tenth = adapter;
    tenth.name = "erika-k";
    return &tenth;
}
const SessionUiAdapter *session_ui_wwiv(void) {
    static SessionUiAdapter ninth;
    ninth = adapter;
    ninth.name = "wwiv";
    return &ninth;
}
const SessionUiAdapter *session_ui_vs(void) {
    static SessionUiAdapter eighth;
    eighth = adapter;
    eighth.name = "vs";
    return &eighth;
}
const SessionUiAdapter *session_ui_net_cock(void) {
    static SessionUiAdapter seventh;
    seventh = adapter;
    seventh.name = "net-cock";
    return &seventh;
}
const SessionUiAdapter *session_ui_wani_bbs(void) {
    static SessionUiAdapter sixth;
    sixth = adapter;
    sixth.name = "wani-bbs";
    return &sixth;
}
const SessionUiAdapter *session_ui_big_model(void) {
    static SessionUiAdapter fifth;
    fifth = adapter;
    fifth.name = "big-model";
    return &fifth;
}
const SessionUiAdapter *session_ui_ktbbs(void) {
    static SessionUiAdapter fourth;
    fourth = adapter;
    fourth.name = "ktbbs";
    return &fourth;
}
const SessionUiAdapter *session_ui_mash(void) {
    static SessionUiAdapter adapter;
    adapter = *session_ui_mmm();
    adapter.name = "mash";
    return &adapter;
}
const SessionUiAdapter *session_ui_mmm(void) {
    static SessionUiAdapter second;
    second = adapter;
    second.name = "mmm";
    return &second;
}
int board_feature_enabled(const char *name) {
    return !strcmp(name, "chat");
}
int chat_register(unsigned long connection, uint32_t user, const char *login, const char *name,
                  ChatNotify notify, void *context, const ChatPreferences *preferences) {
    Session *s = context;
    assert(s->core.user == user && s->core.id == connection && notify == session_chat_event);
    assert(!strcmp(login, s->core.username) && name && preferences);
    registered_chat = connection;
    return 1;
}
void chat_admin(unsigned long connection, int enabled) {
    assert(registered_chat == connection);
    registered_admin = enabled;
}
void chat_disconnect(unsigned long connection) {
    if (registered_chat == connection) {
        registered_chat = 0;
        registered_admin = 0;
    }
}
void board_conference_session(int slot, unsigned long session, uint32_t user, uint32_t epoch) {
    (void)slot;
    (void)session;
    (void)user;
    (void)epoch;
}
static TerminalEncoding requested_encoding;
static int refuse_charset;
static int refuse_ui;
static char requested_ui[UI_PROFILE_NAME_MAX + 1];
int board_submit(const BoardRequest *q) {
    assert(q->user == 12 && q->user_epoch == 3 && q->session == 77 && q->slot == 2);
    requests++;
    if (q->op == BOARD_PREFERENCES && q->number == BOARD_PREF_UI_SAVE) {
        assert(strlen(q->title) < sizeof(requested_ui));
        strcpy(requested_ui, q->title);
        return !refuse_ui;
    }
    if (q->op == BOARD_SAVE_CHARSET) {
        requested_encoding = q->charset;
        return !refuse_charset;
    }
    return 1;
}

typedef struct {
    char text[2048];
    size_t length;
} Captured;
static int capture(void *context, const char *text, size_t size) {
    Captured *output = context;
    if (size >= sizeof(output->text) - output->length) {
        return 0;
    }
    memcpy(output->text + output->length, text, size);
    output->length += size;
    output->text[output->length] = 0;
    return 1;
}

static void panel_rows(void) {
    char text[] = "Heading\r\nA~One~B~Two\r\n-\n\n~~C~Three\n";
    SessionPanelRow rows[3] = {0};
    size_t count = 0;
    char *title = NULL;
    assert(session_menu_panel_rows(text, rows, &count, 3, &title));
    assert(title == text && !strcmp(title, "Heading") && count == 3);
    assert(!strcmp(rows[0].items[0].key, "A") && !strcmp(rows[0].items[1].en, "Two"));
    assert(!rows[1].items[0].key && !rows[1].items[1].key);
    assert(!rows[2].items[0].key && !strcmp(rows[2].items[1].ja, "Three"));
    char invalid[][40] = {"\nA~One", "H\nA", "H\n~One", "H\nA~", "H\nA~a~B~b~C~c", "H\n-\n-"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        title = NULL;
        count = 0;
        assert(!session_menu_panel_rows(invalid[i], rows, &count, 1, &title));
        assert(count <= 1);
    }
}

static void settings_replies(Session *s, Captured *output) {
    OperationResult *reply = calloc(1, sizeof(*reply));
    assert(reply);
    reply->slot = s->core.slot;
    reply->session = s->core.id + 1;
    reply->feedback.display_language_reply = 1;
    strcpy(reply->text, "SAVED\r\n");
    state(s)->view.menu = 1;
    s->connection.legacy_connector = 1;
    unsigned prompts = state(s)->events;
    unsigned results = delivered;
    session_result(s, reply, 10);
    assert(!output->length && state(s)->events == prompts);

    reply->session = s->core.id;
    session_result(s, reply, 11);
    assert(!strcmp(output->text, reply->text) && state(s)->events == prompts + 1);
    prompts++;
    *output = (Captured){0};
    reply->feedback.display_theme_reply = 1;
    reply->feedback.failed = 1;
    session_result(s, reply, 12);
    assert(!strcmp(output->text, reply->text) && state(s)->events == prompts + 1);

    /* Charset errors have their own wire reply and take precedence. */
    prompts++;
    *output = (Captured){0};
    reply->feedback.charset_reply = 1;
    session_result(s, reply, 13);
    assert(strstr(output->text, message_text(LANGUAGE_EN, MSG_ERR_SETTINGS_STORAGE)));
    assert(!strstr(output->text, reply->text) && state(s)->events == prompts + 1);
    s->connection.legacy_connector = 0;
    prompts++;
    *output = (Captured){0};
    session_result(s, reply, 14);
    assert(output->length && !strstr(output->text, reply->text));
    assert(state(s)->events == prompts + 1 && delivered == results);
    free(reply);
}

static void menu_layout(void) {
    Captured output = {0};
    SessionIO io = {.context = &output, .write = capture};
    Session s;
    SessionUiConfig config = session_ui_default();
    assert(session_init_ui(&s, io, 77, 2, 1, 1, 1, LANGUAGE_EN, &config));
    static const unsigned widths[] = {40, 60, 80, 100, 120};
    static const SessionMenuItem items[] = {{"inbox", "Inbox", "受信一覧"},
                                            {"read ID", "Read message", "本文を読む"},
                                            {"notify", "Mail notifications", "メール受信通知"},
                                            {".", "Back", "戻る"}};
    for (size_t lang = 0; lang < 2; lang++) {
        state(&s)->view.language = lang ? LANGUAGE_JA : LANGUAGE_EN;
        for (size_t i = 0; i < sizeof(widths) / sizeof(widths[0]); i++) {
            unsigned cols = widths[i];
            output = (Captured){0};
            session_dimensions(&s, cols, 24);
            session_menu_heading(&s, "Mail", "メール");
            session_menu_items(&s, 2, items, sizeof(items) / sizeof(items[0]));
            assert(strstr(output.text, lang ? "本文を読む" : "Read message"));
            unsigned lines = 0;
            for (char *p = output.text; *p;) {
                char *end = strstr(p, "\r\n");
                assert(end);
                *end = 0;
                assert(terminal_text_width(p) < cols);
                lines++;
                p = end + 2;
            }
            assert(lines == (cols == 40 ? 6u : 4u));
        }
    }
    assert(terminal_text_width("\033[1m漢字\033[0mｶﾅか\xe3\x82\x99") == 8);
    output = (Captured){0};
    session_dimensions(&s, 20, 24);
    session_menu_wrap(&s, "LOGIN / LOGOUT / ACCOUNT\r\n");
    assert(!strcmp(output.text, "LOGIN / LOGOUT /\r\nACCOUNT\r\n"));
    output = (Captured){0};
    session_menu_wrap(&s, "\r\nFirst\rSecond\n\rLast");
    assert(!strcmp(output.text, "\r\nFirst\r\nSecond\r\n\r\nLast\r\n"));
    output = (Captured){0};
    session_menu_wrap(&s, "");
    assert(!output.length);
    static const SessionMenuGroup groups[] = {
        {"Mail", "メール", items, 1}, {"Back", "戻る", items + 3, 1}, {"Other", "他", NULL, 0}};
    for (unsigned lang = 0; lang < 2; lang++) {
        state(&s)->view.language = lang ? LANGUAGE_JA : LANGUAGE_EN;
        output = (Captured){0};
        session_dimensions(&s, 80, 24);
        session_menu_groups(&s, "All", "一覧", groups, 3);
        assert(strstr(output.text, lang ? "受信一覧" : "Inbox"));
        assert(strstr(output.text, " | ") && strstr(output.text, lang ? "戻る" : "Back"));
        output = (Captured){0};
        session_dimensions(&s, 20, 24);
        session_menu_groups(&s, "All", "一覧", groups, 2);
        assert(!strstr(output.text, " | ") && strstr(output.text, "\r\n\r\n"));
    }
    state(&s)->view.language = LANGUAGE_EN;
    output = (Captured){0};
    settings_replies(&s, &output);
    session_dispose(&s);
}

static int has_menu(Session *s, DisplayScreen screen, const DisplayMenuView *view) {
    char text[8192];
    return session_display_render_menu(s, screen, view, 1, text, sizeof(text));
}

/* Either connector mode must suppress terminal-only notices. Reuse the
 * same session to catch stale decisions when both modes are cleared. */
static void connector_notices(Session *s) {
    for (int i = 4; i >= 0; i--) {
        s->connection.legacy_connector = i & 1;
        strcpy(s->connection.connector_token, (i & 2) ? "test" : "");
        int terminal = !(i & 3);
        char text[512] = "stale";
        assert(session_display_runtime_notice(s, SESSION_NOTICE_DOOR, text, sizeof(text)) ==
               terminal);
        assert(session_display_announcement(s, MSG_ADMIN_NOTICE, 0, "notice", text, sizeof(text)) ==
               terminal);
        assert(session_display_terminal_notice(s, SESSION_NOTICE_TIME_WARNING, 0, 0, 0, text,
                                               sizeof(text)));
        assert(!!*text == terminal);
    }
}

/* A suppressed notice succeeds without writing to the terminal. */
static void terminal_notice(Session *s, SessionNotice kind, int visible) {
    char text[512] = "stale";
    assert(session_display_terminal_notice(s, kind, 50, 100, 200, text, sizeof(text)));
    assert(!!*text == visible);
}

/* A pending ZMODEM start alone still allows text. Once the Door takes
 * over, only its own handoff notice has an exception here. */
static void transport_notices(Session *s) {
    char text[512];
    for (int mode = 15; mode >= 0; mode--) {
        s->connection.binary = mode & 1;
        s->connection.zmodem = !!(mode & 2);
        s->connection.door = !!(mode & 4);
        s->connection.zmodem_start = !!(mode & 8);
        int ordinary = !(mode & 7);
        assert(session_binary_output(s) == !ordinary);
        assert(session_uppercase(s, "x", 1) == !(mode & 3));
        terminal_notice(s, SESSION_NOTICE_TIME_WARNING, ordinary);
        terminal_notice(s, SESSION_NOTICE_DOOR, !(mode & 3));
        terminal_notice(s, SESSION_NOTICE_PROGRESS, (mode & 7) == 2);
        assert(!session_display_runtime_notice(s, SESSION_NOTICE_PROGRESS, text, sizeof(text)));
        assert(session_display_label(s, DISPLAY_GUIDE_RT_HISTORY_EMPTY, text, sizeof(text)) ==
               ordinary);
        assert(session_display_render_charset_notice(s, DISPLAY_GUIDE_CHARSET_RETRY, "UTF-8", text,
                                                     sizeof(text)) == ordinary);
        assert(session_display_runtime_notice(s, SESSION_NOTICE_DOOR, text, sizeof(text)) ==
               !(mode & 3));
    }
}

static void notice_fallback(Session *s) {
    const SessionNotice kinds[] = {SESSION_NOTICE_DOOR, SESSION_NOTICE_TIME_WARNING,
                                   SESSION_NOTICE_TIME_GRACE, SESSION_NOTICE_IDLE_WARNING,
                                   SESSION_NOTICE_IDLE_CLOSED};
    char text[512];
    const char *missing = message_text(state(s)->view.language, MSG_NOTICE_UNAVAILABLE);
    for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
        state(s)->view.secret = 1;
        terminal_notice(s, kinds[i], 0);
        state(s)->view.secret = 0;
        state(s)->view.menu = 0;
        assert(!session_display_runtime_notice(s, kinds[i], text, sizeof(text)));
        assert(session_display_terminal_notice(s, kinds[i], 0, 0, 0, text, sizeof(text)));
        assert(!strcmp(text, missing));
        state(s)->view.menu = 1;
        char direct[512];
        assert(session_display_runtime_notice(s, kinds[i], direct, sizeof(direct)));
        assert(session_display_terminal_notice(s, kinds[i], 0, 0, 0, text, sizeof(text)));
        assert(*text && !strcmp(text, direct));
    }
    assert(!session_display_terminal_notice(s, (SessionNotice)99, 0, 0, 0, text, sizeof(text)));
    assert(!*text);
    s->connection.zmodem = 1;
    state(s)->view.secret = 1;
    terminal_notice(s, SESSION_NOTICE_PROGRESS, 0);
    state(s)->view.secret = 0;
    s->connection.zmodem = 0;
}

/** A complete fallback needs room for the terminator, even for queued announcements. */
static void display_fallback(Session *s) {
    char body[256], text[512];
    memset(body, 'x', sizeof(body) - 1);
    body[sizeof(body) - 1] = 0;
    const UiReplyData data = {.title = body, .author = "author", .item = 7};
    Language saved = state(s)->view.language;
    for (int i = 0; i < 2; i++) {
        Language lang = i ? LANGUAGE_JA : LANGUAGE_EN;
        state(s)->view.language = lang;
        const char *missing = message_text(lang, MSG_MENU_UNAVAILABLE);
        size_t size = strlen(missing) + 1;
        assert(size > 1 && size < sizeof(body));
        assert(session_display_rtbbs_reply(s, MSG_ARTICLE, &data, text, sizeof(text)));
        assert(strstr(text, body));
        assert(session_display_rtbbs_reply(s, MSG_ARTICLE, &data, text, size));
        assert(!strcmp(text, missing));
        assert(!session_display_rtbbs_reply(s, MSG_ARTICLE, &data, text, size - 1));
        assert(session_display_announcement(s, MSG_ADMIN_NOTICE, 0, body, text, sizeof(text)));
        assert(strstr(text, body));
        assert(session_display_announcement(s, MSG_ADMIN_NOTICE, 0, body, text, size));
        assert(!strcmp(text, missing));
        assert(!session_display_announcement(s, MSG_ADMIN_NOTICE, 0, body, text, size - 1));
    }
    state(s)->view.language = saved;
}

static void display_permissions(SessionIO io) {
    SessionUiAdapter terminal = adapter;
    terminal.name = "rtbbs";
    SessionUiConfig config = session_ui_default();
    config.adapters[0] = &terminal;
    assert(session_display_configure(&config, "resources/default", NULL));
    Session s;
    assert(session_init_ui(&s, io, 77, 2, 1, 1, 1, LANGUAGE_EN, &config));
    state(&s)->view.menu = 1;
    connector_notices(&s);
    transport_notices(&s);
    notice_fallback(&s);
    display_fallback(&s);
    for (unsigned mask = 0; mask < 8; mask++) {
        s.core.user = mask & 1;
        s.core.admin = !!(mask & 2);
        s.core.sigop = !!(mask & 4);
        assert(has_menu(&s, DISPLAY_ADMIN_MENU, NULL) == (s.core.user && s.core.admin));
        assert(has_menu(&s, DISPLAY_SIGOP_MENU, NULL) == (s.core.user && s.core.sigop));
        assert(has_menu(&s, DISPLAY_HELP_SIGOP, NULL) ==
               (s.core.user && (s.core.admin || s.core.sigop)));
    }
    state(&s)->view.secret = 1;
    assert(!has_menu(&s, DISPLAY_ADMIN_MENU, NULL));
    assert(has_menu(&s, DISPLAY_OPERATION_CANCELLED, NULL));
    assert(!has_menu(&s, DISPLAY_OPERATION_CANCELLED, &(DisplayMenuView){0}));
    strcpy(s.connection.connector_token, "test");
    assert(!has_menu(&s, DISPLAY_OPERATION_CANCELLED, NULL));
    *s.connection.connector_token = 0;
    state(&s)->view.secret = 0;
    state(&s)->view.editing = 1;
    assert(!has_menu(&s, DISPLAY_ADMIN_MENU, NULL));
    state(&s)->view.editing = 0;
    s.connection.door = 1;
    assert(!has_menu(&s, DISPLAY_ADMIN_MENU, NULL));
    s.connection.door = 0;
    s.connection.zmodem = 1;
    assert(!has_menu(&s, DISPLAY_ADMIN_MENU, NULL));
    s.connection.zmodem = 0;
    s.connection.binary = 1;
    assert(!has_menu(&s, DISPLAY_ADMIN_MENU, NULL));
    s.connection.binary = 0;
    s.connection.legacy_connector = 1;
    assert(!has_menu(&s, DISPLAY_ADMIN_MENU, NULL));
    s.connection.legacy_connector = 0;
    assert(has_menu(&s, DISPLAY_ADMIN_MENU, NULL));
    char text[512];
    const UiReplyData data = {.next = 10};
    assert(session_display_rtbbs_reply(&s, MSG_SELECT_BOARD, &data, text, sizeof(text)));
    assert(strstr(text, "Select board") && strstr(text, "Next page"));
    assert(!session_display_rtbbs_reply(&s, MSG_COUNT, &data, text, sizeof(text)));
    session_dispose(&s);
}

static void restore_last_profile(Session *s, SessionIO io, SessionUiConfig *config,
                                 const char *last) {
    config->default_index = 0;
    assert(session_init_ui(s, io, 77, 2, 1, 1, 1, LANGUAGE_EN, config));
    OperationResult *completion = calloc(1, sizeof(*completion));
    assert(completion);
    completion->session = 77;
    completion->slot = 2;
    completion->auth = 12;
    completion->user_epoch = 3;
    strcpy(completion->ui_profile, last);
    session_result(s, completion, 100);
    assert(!strcmp(session_ui_name(s), last));
    assert(session_ui_save_choice(s, last));
    completion->auth = 0;
    completion->feedback.ui_profile_saved = 1;
    session_result(s, completion, 101);
    assert(!strcmp(s->ui_binding.preferred, last));
    free(completion);
    session_dispose(s);
}

static void sparse_choices(Session *s, const char *const *names, unsigned count) {
    assert(count == 2);
    assert(!strcmp(names[0], s->ui_binding.config.adapters[0]->name));
    assert(!strcmp(names[1], s->ui_binding.config.adapters[15]->name));
    session_impl_queue_text(s, "CUSTOM CHOICES\r\n");
}

/* The protocol reports the configured list. Interactive menus also check
 * whether a switch is possible for this connection at the point of use. */
static void choice_views(Session *s, Captured *output) {
    SessionUiConfig *config = &s->ui_binding.config;
    uint32_t allowed = config->allowed;
    config->allowed = UINT32_C(0x8001);
    const char *first = config->adapters[0]->name;
    const char *last = config->adapters[15]->name;
    assert(session_ui_menu_choice_available(s));
    *output = (Captured){0};
    session_ui_list_choices_with(s, sparse_choices);
    assert(strstr(output->text, "CUSTOM CHOICES\r\n"));
    assert(!strstr(output->text, "UI RESET"));
    assert(!strcmp(session_ui_choice_name(s, "2"), last));

    config->policy = SESSION_UI_MEMBERS;
    assert(!s->core.user && !session_ui_menu_choice_available(s));
    *output = (Captured){0};
    session_ui_list_choices_with(s, sparse_choices);
    assert(!strstr(output->text, "CUSTOM CHOICES") && !strstr(output->text, "UI RESET"));
    *output = (Captured){0};
    session_ui_list_choices(s, 0);
    char expected[256];
    snprintf(expected, sizeof(expected), "UI %s / MEMBERS / DEFAULT %s\r\n  UI %s\r\n  UI %s\r\n",
             last, last, first, last);
    assert(!strcmp(output->text, expected));

    config->policy = SESSION_UI_FIXED;
    *output = (Captured){0};
    session_ui_list_choices(s, 0);
    snprintf(expected, sizeof(expected), "UI %s / FIXED / DEFAULT %s\r\n  UI %s\r\n", last, last,
             last);
    assert(!strcmp(output->text, expected));
    assert(!session_ui_menu_choice_available(s));
    config->allowed = allowed;
    config->policy = SESSION_UI_ALL;
}

static void registration_limits(SessionIO io) {
    Session s;
    SessionUiConfig config = session_ui_default();
    SessionUiAdapter doubles[SESSION_UI_MAX];
    char names[SESSION_UI_MAX][UI_PROFILE_NAME_MAX + 1];
    char allow[SESSION_UI_ALLOW_MAX + 2];
    for (unsigned i = 0; i < SESSION_UI_MAX; i++) {
        int length = snprintf(names[i], sizeof(names[i]), "test-profile-name-%013u", i);
        assert(length == UI_PROFILE_NAME_MAX);
        doubles[i] = adapter;
        doubles[i].name = names[i];
        config.adapters[i] = &doubles[i];
        memcpy(allow + i * (UI_PROFILE_NAME_MAX + 1), names[i], UI_PROFILE_NAME_MAX);
        allow[i * (UI_PROFILE_NAME_MAX + 1) + UI_PROFILE_NAME_MAX] = ',';
    }
    allow[SESSION_UI_ALLOW_MAX] = 0;
    config.default_index = 0;
    config.allowed = UINT32_C(0xffff);
    config.count = SESSION_UI_MAX;
    assert(session_ui_configure(&config, "ALL", names[15], allow));
    assert(config.default_index == 15 && config.allowed == UINT32_C(0xffff));
    Captured output = {0};
    io.context = &output;
    io.write = capture;
    assert(session_init_ui(&s, io, 77, 2, 1, 1, 1, LANGUAGE_EN, &config));
    assert(s.ui_binding.states[15] && !s.ui_binding.states[8]);
    session_ui_list_choices(&s, 1);
    char last[64];
    snprintf(last, sizeof(last), "16. %s", names[15]);
    assert(strstr(output.text, last));
    assert(!strcmp(session_ui_choice_name(&s, "16"), names[15]));
    assert(!strcmp(session_ui_choice_name(&s, "17"), "17"));
    choice_views(&s, &output);
    s.ui_binding.config.policy = SESSION_UI_FIXED;
    output = (Captured){0};
    session_ui_list_choices(&s, 1);
    assert(!strstr(output.text, last) && !strstr(output.text, "UI RESET"));
    s.ui_binding.config.policy = SESSION_UI_ALL;
    for (unsigned i = 0; i < SESSION_UI_MAX; i++) {
        assert(session_ui_select(&s, names[i]) == SESSION_UI_SELECTED);
    }
    session_dispose(&s);
    for (unsigned i = 0; i < SESSION_UI_MAX; i++) {
        assert(!s.ui_binding.states[i]);
    }

    restore_last_profile(&s, io, &config, names[15]);

    assert(!session_ui_configure(&config, "ALL", names[15], names[0]));
    allow[SESSION_UI_ALLOW_MAX] = 'x';
    allow[SESSION_UI_ALLOW_MAX + 1] = 0;
    assert(!session_ui_configure(&config, "ALL", names[15], allow));
    config.count = 17;
    assert(!session_ui_config_valid(&config));
    assert(!session_ui_configure(&config, "ALL", names[0], names[0]));
    config.count = 9;
    config.allowed = UINT32_C(0x101);
    config.default_index = 8;
    assert(session_ui_config_valid(&config));
    config.allowed |= UINT32_C(0x200);
    assert(!session_ui_config_valid(&config));
    config.count = SESSION_UI_MAX;
    config.default_index = 0;
    config.allowed = 1;
    assert(session_init_ui(&s, io, 77, 2, 1, 1, 1, LANGUAGE_EN, &config));
    assert(session_ui_select(&s, names[15]) == SESSION_UI_DENIED);
    State *original = state(&s);
    s.ui_binding.config.allowed |= UINT32_C(0x8000);
    doubles[15].state_size = SIZE_MAX;
    assert(session_ui_select(&s, names[15]) == SESSION_UI_INVALID);
    assert(state(&s) == original && !s.ui_binding.states[15] &&
           !strcmp(session_ui_name(&s), names[0]));
    session_dispose(&s);
}

static void charset_preferences(SessionIO io) {
    assert(session_display_action("list") == SETTING_LIST);
    assert(session_display_action("SAVE") == SETTING_SAVE);
    assert(session_display_action("reset") == SETTING_RESET);
    assert(session_display_action("Save") == SETTING_VALUE);
    assert(session_display_action("RESET ") == SETTING_VALUE);
    assert(session_display_action("LISTS") == SETTING_VALUE);
    assert(session_display_action("") == SETTING_VALUE);

    SessionUiConfig config = session_ui_default();
    const TerminalEncoding targets[] = {CHARSET_SHIFT_JIS, CHARSET_UNSET};
    for (unsigned i = 0; i < 2; i++) {
        Session s;
        assert(session_init_ui(&s, io, 77, 2, 1, 1, 1, LANGUAGE_EN, &config));
        DisplayMenuView view = {.charset_name = "Shift_JIS"};
        unsigned before = requests;
        assert(!session_display_charset_save(&s, targets[i], &view));
        assert(!s.core.pending && requests == before);
        s.core.user = 12;
        s.core.user_epoch = 3;
        refuse_charset = 1;
        requested_encoding = CHARSET_COUNT;
        assert(!session_display_charset_save(&s, targets[i], &view));
        assert(!s.core.pending && requests == before + 1 && requested_encoding == targets[i]);
        refuse_charset = 0;
        requested_encoding = CHARSET_COUNT;
        assert(session_display_charset_save(&s, targets[i], &view));
        assert(s.core.pending && requests == before + 2 && requested_encoding == targets[i]);
        session_dispose(&s);
    }
}

/* Replaying an equal revision restores an adapter after its notification reset. */
static void mail_preference_events(Session *s) {
    unsigned before = state(s)->events;
    session_mail_notify(s, 12, 1, 17);
    assert(s->core.mail_notify_deny && s->core.mail_notify_revision == 17);
    session_mail_notify(s, 0, 0, 18);
    session_mail_notify(s, 13, 0, 18);
    session_mail_notify(s, 12, 0, 16);
    assert(state(s)->events == before + 1);
    assert(s->core.mail_notify_deny && s->core.mail_notify_revision == 17);
    session_mail_notify(s, 12, 1, 17);
    assert(state(s)->events == before + 2);
    session_mail_notify(s, 12, 0, 18);
    assert(state(s)->events == before + 3);
    assert(!s->core.mail_notify_deny && s->core.mail_notify_revision == 18);
}

static void chat_removal_targets(void) {
    static Session s;
    State ui = {0};
    s.ui_binding.active = &adapter;
    s.ui_binding.state = &ui;
    s.core.user = 12;
    for (unsigned mask = 0; mask < 16; ++mask) {
        s.core.active = !!(mask & 1);
        s.core.closing = !!(mask & 2);
        ui.view.chatting = !!(mask & 4);
        ui.view.chat_pending = !!(mask & 8);
        assert(session_chat_kick_target(&s, 12) == ((mask & 3) == 1 && (mask & 12) != 0));
        assert(!session_chat_kick_target(&s, 13));
        assert(!session_chat_kick_target(&s, 0));
    }
}

/* The terminal drain can finish after the session changes. Neither direction
 * may use the new session's private buffer on behalf of the original sender. */
static void stale_personal_transfer(Session *s) {
    SessionTransferOwner owner = session_transfer_owner(s);
    assert(owner.session == 77 && owner.user == 12 && owner.epoch == 3);
    s->core.user_epoch++;
    assert(!session_personal_received(s, owner, "stale", 5));
    s->connection.zmodem_receive = ZHOST_SEND_BINARY;
    size_t length = 42;
    assert(!session_personal_source(s, owner, &length) && length == 0);
    s->core.user_epoch = owner.epoch;
    s->core.closing = 1;
    length = 42;
    assert(!session_personal_source(s, owner, &length) && length == 0);
    s->connection.zmodem_receive = ZHOST_RECEIVE_PERSONAL;
    assert(!session_personal_received(s, owner, "closing", 7));
    s->core.closing = 0;
    s->core.user = 0;
    assert(!session_personal_received(s, session_transfer_owner(s), "guest", 5));
    s->core.user = owner.user;
    assert(!strcmp(state(s)->draft, "private to second"));
}

/* Reject incomplete page contracts before indexing either row array. */
static void invalid_result_lists(Session *s) {
    static OperationPage page;
    char text[128] = "unchanged";
    const DisplayListView view = {0};
    page.kind = OPERATION_PAGE_MAIL;
    page.data.mail.count = DISPLAY_LIST_MAX + 1;
    assert(!session_display_render_mail_list(s, &page, view, 0, text, sizeof(text)));
    page.kind = OPERATION_PAGE_MAIL_FILES;
    page.data.mail_files.count = DISPLAY_LIST_MAX + 1;
    assert(!session_display_render_mail_list(s, &page, view, 0, text, sizeof(text)));
    page.kind = OPERATION_PAGE_MAIL_DRAFT;
    assert(!session_display_render_mail_list(s, &page, view, 0, text, sizeof(text)));
    page.kind = OPERATION_PAGE_FILES;
    page.data.files.count = DISPLAY_LIST_MAX + 1;
    assert(!session_display_render_vault_files(s, &page.data.files, view, 0, text, sizeof(text)));
    assert(!strcmp(text, "unchanged"));
}

/* Startup may recover from a failed catalog. Explicit selection stays strict. */
static void startup_languages(void) {
    SessionUiConfig config = session_ui_default();
    assert(session_display_configure(&config, NULL, "tests/fixtures/display-languages"));
    Session s = {0};
    Language language = LANGUAGE_EN;
    assert(session_display_default_language("ZH-hans", &language, 1) == 1);
    assert(language == LANGUAGE_EN);
    session_display_init_language(&s);
    assert(!strcmp(s.connection.display_language, "zh-Hans"));
    assert(!session_display_choose_language(&s, "zh-Hans-CN", &language));
    assert(!strcmp(s.connection.display_language, "zh-Hans"));
    assert(session_display_default_language("zh-Hans-CN", &language, 1) == 2);
    session_display_init_language(&s);
    assert(!strcmp(s.connection.display_language, "zh-Hans"));
    assert(session_display_default_language("fr-Latn-CA", &language, 1) == 2);
    session_display_init_language(&s);
    assert(!strcmp(s.connection.display_language, "fr"));
    assert(session_display_default_language("ja-JP", &language, 1) == 2);
    assert(language == LANGUAGE_JA);
    assert(!session_display_default_language("fr-CA", &language, 0));
    assert(!session_display_default_language("fr-", &language, 1));
    assert(language == LANGUAGE_JA);
    session_display_init_language(&s);
    assert(!strcmp(s.connection.display_language, "ja"));
    assert(session_display_default_language("zh-Hant-HK", &language, 1) == 2);
    session_display_init_language(&s);
    assert(language == LANGUAGE_EN && !strcmp(s.connection.display_language, "en"));
}

/* The active UI changes immediately. The preferred name belongs to the
 * last confirmed result, including when the member resets to the default. */
static void choice_confirmation(Session *s, OperationResult *reply) {
    unsigned before = requests;
    refuse_ui = 1;
    assert(session_ui_apply_choice(s, "first", 0) == UI_CHOICE_SAVE_FAILED);
    assert(requests == before + 1 && !s->core.pending && !strcmp(requested_ui, "first"));
    assert(!strcmp(session_ui_name(s), "first") && !strcmp(s->ui_binding.preferred, "second"));

    refuse_ui = 0;
    assert(session_ui_apply_choice(s, NULL, 1) == UI_CHOICE_SAVE_PENDING);
    assert(requests == before + 2 && s->core.pending && !*requested_ui);
    assert(!strcmp(s->ui_binding.preferred, "second"));
    assert(session_ui_apply_choice(s, "second", 0) == UI_CHOICE_BUSY);
    assert(requests == before + 2 && !strcmp(session_ui_name(s), "first"));
    reply->ui_profile[0] = 0;
    session_result(s, reply, 102);
    assert(!s->core.pending && !*s->ui_binding.preferred);
}

static OperationRequest *owned_request(void) {
    OperationRequest *q = calloc(1, sizeof(*q));
    assert(q);
    q->op = BOARD_SAVE_CHARSET;
    q->charset = CHARSET_SHIFT_JIS;
    q->user = q->user_epoch = 999;
    return q;
}

static void owned_submissions(void) {
    Session s = {0};
    unsigned before = requests;
    assert(session_submit_owned(&s, owned_request()) == SESSION_OPERATION_INACTIVE);
    assert(requests == before && !s.core.pending);
    s.core.active = 1;
    s.core.user = 12;
    s.core.user_epoch = 3;
    s.core.id = 77;
    s.core.slot = 2;
    refuse_charset = 1;
    assert(session_submit_owned(&s, owned_request()) == SESSION_OPERATION_UNAVAILABLE);
    assert(requests == before + 1 && !s.core.pending);
    refuse_charset = 0;
    requested_encoding = CHARSET_COUNT;
    assert(session_submit_owned(&s, owned_request()) == SESSION_OPERATION_ACCEPTED);
    assert(requests == before + 2 && requested_encoding == CHARSET_SHIFT_JIS);
    assert(session_submit_owned(&s, owned_request()) == SESSION_OPERATION_BUSY);
    assert(requests == before + 2 && s.core.pending);
}

static void check_profile_allow_list(const SessionUiConfig *config) {
    SessionUiConfig parsed = *config;
    assert(session_ui_configure(&parsed, "MEMBERS", "second", "first,second"));
    assert(parsed.policy == SESSION_UI_MEMBERS && parsed.default_index == 1 && parsed.allowed == 3);
    assert(!session_ui_configure(&parsed, "ALL", "first", "second"));
    assert(!session_ui_configure(&parsed, "ALL", "first", "first,first"));
    assert(!session_ui_configure(&parsed, "ALL", "first", "first,"));
    assert(!session_ui_configure(&parsed, "ALL", "missing", "first"));
    assert(!session_ui_configure(&parsed, "ALL", "first", "mmm"));
    assert(parsed.policy == SESSION_UI_MEMBERS && parsed.default_index == 1);
}

static void check_active_events(Session *s, const State *first, ChatEvent *event) {
    unsigned before = state(s)->events, old = first->events;
    assert(session_chat_event(s, event));
    assert(state(s)->events == before + 1 && first->events == old);
    state(s)->view.secret = 1;
    assert(session_secret(s) && !session_uppercase(s, "x", 1));
    assert(session_ui_select(s, "first") == SESSION_UI_BUSY);
    state(s)->view.secret = 0;
    state(s)->view.editing = 1;
    assert(session_ui_select(s, "first") == SESSION_UI_BUSY);
    state(s)->view.editing = 0;
    before = state(s)->events;
    session_scan_pause(s);
    session_scan_stop(s);
    /* A refresh belongs to the active adapter. The saved UI must retain
     * its draft and receive neither kind of invalidation. */
    assert(!state(s)->access_changes && !state(s)->board_changes);
    session_board_refresh(s);
    assert(state(s)->board_changes == 1 && !state(s)->access_changes);
    session_access_refresh(s);
    assert(state(s)->board_changes == 1 && state(s)->access_changes == 1);
    assert(!first->access_changes && !first->board_changes &&
           !strcmp(first->draft, "private to first"));
    session_announce(s, "hello");
    session_notify(s, MSG_ADMIN_NOTICE, 0, "hello");
    session_mail_arrived(s, 12);
    session_mail_notify(s, 12, 0, 1);
    s->connection.zmodem_receive = 2;
    session_transfer_receipt(s, 17);
    session_tick(s, 50);
    assert(session_line(s, "hello", 5, 51));
    session_door_finish(s);
    s->connection.zmodem = s->connection.zmodem_start = 1;
    session_zmodem_finish(s, 1, 4, 8, 0);
    assert(state(s)->events == before + 13 && first->events == old);
    mail_preference_events(s);
}

static void check_personal_transfer_owner(Session *s) {
    s->connection.zmodem = 1;
    s->connection.zmodem_receive = ZHOST_RECEIVE_PERSONAL;
    assert(session_ui_select(s, "first") == SESSION_UI_BUSY);
    stale_personal_transfer(s);
    SessionTransferOwner owner = session_transfer_owner(s);
    SessionTransferOwner old_session = owner;
    old_session.session = 76;
    SessionTransferOwner old_epoch = owner;
    old_epoch.epoch = 2;
    SessionTransferOwner other_member = owner;
    other_member.user = 11;
    assert(!session_personal_received(s, old_session, "old session", 11));
    assert(!session_personal_received(s, old_epoch, "old epoch", 9));
    assert(!session_personal_received(s, other_member, "other member", 12));
    assert(!strcmp(state(s)->draft, "private to second"));
    assert(session_personal_received(s, owner, "new personal file", 17));
    session_zmodem_finish(s, 1, 0, 0, 0);
    assert(!session_personal_received(s, owner, "late", 4));
    assert(!strcmp(state(s)->draft, "new personal file"));
    s->connection.zmodem = 1;
    s->connection.zmodem_receive = ZHOST_SEND_BINARY;
    size_t length;
    assert(!session_personal_received(s, owner, "overwrite", 9));
    assert(!session_personal_source(s, old_session, &length));
    assert(!session_personal_source(s, other_member, &length));
    assert(!session_personal_source(s, old_epoch, &length));
    const char *source = session_personal_source(s, owner, &length);
    assert(source && length == 3 && !memcmp(source, "a\0b", 3));
    s->connection.zmodem = 0;
    assert(!session_personal_source(s, owner, &length));
}

static void check_identity_replacement(Session *s, OperationRequest *q, OperationResult *r) {
    assert(session_disconnect_preferences(s, q) && q->user == 12 && q->user_epoch == 3);
    q->user = 999;
    q->user_epoch = 999;
    q->op = 'P';
    assert(session_submit(s, q) == SESSION_OPERATION_ACCEPTED && requests == 1);
    r->session = 78;
    r->slot = 2;
    r->auth = 9;
    r->user_epoch = 4;
    r->chat_admin = 1;
    r->mail_notify_user = 9;
    r->mail_notify_revision = 1;
    r->mail_notify_deny = 1;
    session_result(s, r, 52);
    assert(!s->core.mail_notify_deny && s->core.mail_notify_revision == 18);
    assert(!delivered && s->core.user == 12 && s->ui_binding.states[0]);
    r->session = 77;
    session_result(s, r, 53);
    assert(s->core.mail_notify_deny && s->core.mail_notify_revision == 1);
    assert(delivered == 1 && s->core.user == 9 && !s->ui_binding.states[0] && discarded == 1);
    assert(registered_chat == 77 && registered_admin);
}

static void check_logout_and_teardown(Session *s, ChatEvent *event) {
    assert(session_ui_select(s, "first") == SESSION_UI_SELECTED && !state(s)->draft[0]);
    strcpy(state(s)->draft, "active member draft");
    s->ui_binding.restore_pending = 1;
    s->connection.connector_check =
        (CheckTraversal){.active = 1, .finished = 1, .board = 1, .until = 1234};
    s->connection.connector_check_user = s->core.user;
    s->connection.connector_check_epoch = s->core.user_epoch;
    assert(session_logout(s) && !s->core.user && !s->ui_binding.states[1] && discarded == 2);
    assert(!s->core.mail_notify_deny && !s->core.mail_notify_revision);
    assert(!*state(s)->draft && !registered_chat && !registered_admin);
    assert(!s->connection.connector_check.active && !s->connection.connector_check.finished &&
           !s->connection.connector_check.until && !s->connection.connector_check_user &&
           !s->connection.connector_check_epoch);
    assert(!s->ui_binding.restore_pending && !s->ui_binding.preferred[0] &&
           !s->ui_binding.explicit_choice);
    assert(!session_chat_event(s, event));
    assert(session_ui_select(s, "second") == SESSION_UI_SELECTED);
    s->core.user = 9;
    session_revoke(s);
    assert(!s->core.user && s->core.closing && !s->ui_binding.states[0] && revoked == 1);
    session_dispose(s);
    assert(!s->ui_binding.state && !s->ui_binding.active && cleaned == 6);
    for (unsigned i = 0; i < SESSION_UI_MAX; i++) {
        assert(!s->ui_binding.states[i]);
    }
    session_dispose(s);
    assert(cleaned == 6); /* idempotent teardown */
}

static void check_profile_restoration(Session *s, SessionIO io, SessionUiConfig *config,
                                      OperationRequest *q, OperationResult *r) {
    config->count = 0;
    assert(!session_init_ui(s, io, 78, 0, 1, 1, 1, LANGUAGE_EN, config));
    assert(!s->core.active && !session_disconnect_preferences(s, q));
    session_dispose(s);
    config->count = 2;
    for (unsigned mode = 0; mode < 5; mode++) {
        config->policy = mode == 2 ? SESSION_UI_FIXED : SESSION_UI_MEMBERS;
        config->allowed = mode == 3 ? 1 : 3;
        assert(session_init_ui(s, io, 77, 2, 1, 1, 1, LANGUAGE_EN, config));
        if (mode == 4) {
            s->ui_binding.config.policy = SESSION_UI_ALL;
            assert(session_ui_choose(s, "first") == SESSION_UI_UNCHANGED);
        }
        memset(r, 0, sizeof(*r));
        r->session = 77;
        r->slot = 2;
        r->auth = 12;
        r->user_epoch = 3;
        strcpy(r->ui_profile, mode == 1 ? "missing" : "second");
        session_result(s, r, 100);
        assert(!strcmp(session_ui_name(s), mode == 0 ? "second" : "first"));
        assert(!strcmp(s->ui_binding.preferred,
                       r->ui_profile)); /* restriction does not erase preference */
        if (mode == 0) {
            assert(session_ui_save_choice(s, "second") && s->core.pending);
            r->auth = 0;
            r->feedback.ui_profile_saved = 1;
            session_result(s, r, 101);
            assert(!s->core.pending && !strcmp(s->ui_binding.preferred, "second"));
            choice_confirmation(s, r);
        }
        session_chat_kick(s);
        assert(s->core.closing && !registered_chat && !session_core_matches(&s->core, r));
        session_dispose(s);
    }
}

static void termination_contracts(Session *s, SessionIO io) {
    unsigned before = cleaned;
    assert(!session_init_ui(s, (SessionIO){0}, 77, 2, 1, 1, 1, LANGUAGE_EN, NULL));
    assert(!s->core.active && !s->ui_binding.state);
    session_dispose(s);
    assert(cleaned == before);

    session_init(s, io, 77, 2, 1, 1, 1, LANGUAGE_EN);
    s->core.user = 12;
    s->core.pending = 1;
    assert(!session_logout(s) && s->core.user == 12 && s->core.pending);
    assert(!session_line(s, "a\0b", 3, 100) && session_core_live(&s->core));
    s->core.pending = 0;
    assert(!session_line(s, "a\0b", 3, 101));
    /* A transport abort retains the identity for disconnect bookkeeping. */
    assert(!s->core.active && s->core.closing && s->core.user == 12);
    session_dispose(s);
    assert(!s->core.user && !s->ui_binding.state && cleaned == before + 1);
    session_dispose(s);
    assert(cleaned == before + 1);

    session_init(s, io, 77, 2, 1, 1, 1, LANGUAGE_EN);
    char oversized[INPUT_LINE_MAX + 1];
    memset(oversized, 'x', sizeof(oversized));
    assert(!session_line(s, oversized, sizeof(oversized), 102) && !s->core.active);
    session_dispose(s);

    for (unsigned mode = 0; mode < 4; mode++) {
        session_init(s, io, 77, 2, 1, 1, 1, LANGUAGE_EN);
        s->core.user = 12;
        s->core.user_epoch = 3;
        s->core.pending = 1;
        s->core.wake = 123;
        s->connection.zmodem_start = mode == 0;
        s->connection.binary = mode == 1;
        s->connection.zmodem = mode == 2;
        s->connection.door = mode == 3;
        assert(session_transfer_active(s) == (mode == 1 || mode == 2));
        assert(session_binary_output(s) == (mode != 0));
        session_revoke(s);
        assert(!s->core.user && !s->core.user_epoch && !s->core.pending && !s->core.wake);
        assert(s->core.closing && s->core.active == (mode == 0) && !session_ready(s));
        session_dispose(s);
    }
}

int main(int argc, char **argv) {
    chat_removal_targets();
    assert(argc > 0);
    session_display_configure_stock(argv[0], 0);
    Session s;
    SessionIO io = {NULL, write_bytes, NULL, NULL};
    SessionUiAdapter other = adapter;
    other.name = "second";
    SessionUiConfig config = session_ui_default();
    assert(config.count == 10 && config.adapters[8] == session_ui_wwiv() &&
           config.adapters[9] == session_ui_erika_k());
    config.adapters[1] = &other;
    config.count = 2;
    config.allowed = 3;
    config.policy = SESSION_UI_ALL;
    check_profile_allow_list(&config);
    assert(session_init_ui(&s, io, 77, 2, 1, 1, 1, LANGUAGE_EN, &config));
    assert(sizeof(State) < 128 && s.ui_binding.state && !s.ui_binding.states[1]);
    invalid_result_lists(&s);
    State *first = state(&s);
    strcpy(first->draft, "private to first");
    assert(session_ui_choose(&s, "second") == SESSION_UI_SELECTED && state(&s) != first &&
           !state(&s)->draft[0]);
    assert(snapshot(&s).menu && snapshot(&s).language == LANGUAGE_EN);
    strcpy(state(&s)->draft, "private to second");
    assert(session_ui_select(&s, "first") == SESSION_UI_SELECTED && state(&s) == first &&
           !strcmp(first->draft, "private to first"));
    assert(session_ui_select(&s, "second") == SESSION_UI_SELECTED &&
           !strcmp(state(&s)->draft, "private to second"));
    text_controls(&s, &other);
    s.core.user = 12;
    s.core.user_epoch = 3;
    ChatEvent event = {0};
    check_active_events(&s, first, &event);
    check_personal_transfer_owner(&s);
    char out[32];
    assert(session_notice(&s, SESSION_NOTICE_DOOR, 0, 0, 0, out, sizeof(out)) &&
           !strcmp(out, "test"));
    OperationRequest *q = calloc(1, sizeof(*q));
    OperationResult *r = calloc(1, sizeof(*r));
    assert(q && r);
    check_identity_replacement(&s, q, r);
    check_logout_and_teardown(&s, &event);
    check_profile_restoration(&s, io, &config, q, r);
    registration_limits(io);
    panel_rows();
    menu_layout();
    display_permissions(io);
    charset_preferences(io);
    startup_languages();
    owned_submissions();
    termination_contracts(&s, io);
    free(q);
    free(r);
    puts(
        "PASS: opaque UI ownership, independent routing, identity invalidation, teardown and typed Core operations");
    return 0;
}
