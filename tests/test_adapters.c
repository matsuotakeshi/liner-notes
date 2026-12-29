/* No sockets: demonstrate the reusable session and terminal contracts. */
#include "session.h"
#include "chat.h"
#include "display_resources.h"
#include "session_internal.h"
#include "session_mmm_internal.h"
#include "session_big_model.h"
#include "session_net_cock.h"
#include "net_cock_core.h"
#include "session_vs.h"
#include "session_wani_bbs.h"
#include "session_wwiv.h"
#include "session_erika_k.h"
#include "terminal.h"
#include "transfer_mode.h"
#include "vault_commands.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct {
    unsigned char data[65536];
    size_t size;
    int fail;
} Memory;
static int bytes(void *ctx, const unsigned char *p, size_t n) {
    Memory *m = ctx;
    if (m->fail || n >= sizeof(m->data) - m->size) {
        return 0;
    }
    memcpy(m->data + m->size, p, n);
    m->size += n;
    m->data[m->size] = 0;
    return 1;
}
static int text(void *ctx, const char *p, size_t n) {
    return bytes(ctx, (const unsigned char *)p, n);
}
static void reset(Memory *m) {
    m->size = 0;
    m->data[0] = 0;
}
static void feed(Telnet *t, const unsigned char *p, size_t n) {
    unsigned char b;
    for (size_t i = 0; i < n; i++) {
        assert(telnet_receive(t, p[i], &b) == TN_NONE);
    }
}
/* Check the entire station day without depending on the runner's clock. */
static void hourly_templates(void) {
    const char *profiles[] = {"rtbbs"};
    DisplayResources *catalog = NULL;
    assert(display_resources_load(&catalog, "resources/default", NULL, profiles, 1));
    for (unsigned lang = 0; lang < 2; lang++) {
        DisplayContext view = {.ui = "rtbbs", .language = lang ? "ja" : "en", .member = 1};
        char morning[256], afternoon[256], evening[256], actual[256];
        assert(display_resources_render(catalog, DISPLAY_GREETING_06, &view, morning,
                                        sizeof(morning)));
        assert(display_resources_render(catalog, DISPLAY_GREETING_12, &view, afternoon,
                                        sizeof(afternoon)));
        assert(display_resources_render(catalog, DISPLAY_GREETING_18, &view, evening,
                                        sizeof(evening)));
        assert(*morning && *afternoon && *evening);
        assert(strcmp(morning, afternoon) && strcmp(afternoon, evening) &&
               strcmp(evening, morning));
        for (unsigned hour = 0; hour < 24; hour++) {
            DisplayScreen screen = (DisplayScreen)(DISPLAY_GREETING_00 + hour);
            assert(display_resources_render(catalog, screen, &view, actual, sizeof(actual)));
            const char *expected = hour < 6 || hour >= 18 ? evening
                                   : hour < 12            ? morning
                                                          : afternoon;
            assert(!strcmp(actual, expected));
        }
    }
    display_resources_free(catalog);
}

void session_ui_adapter_test(void);
void web_view_test(void);
void web_request_test(void);
void web_update_test(void);
void session_connector_test(void);
void session_transfer_test(void);
void session_extended_test(void);
void session_menu_test(void);
void session_classic_test(void);
void session_editor_test(void);
void session_mail_test(void);
void session_reading_test(void);
void session_chat_test(void);
void session_services_test(void);
void session_vault_test(void);
typedef struct {
    Session *leaving;
    unsigned count;
    int chatting;
    MmmScreen screen;
} LeaveTrace;

static int observe_departure(void *context, const ChatEvent *event) {
    LeaveTrace *trace = context;
    if (event->kind == 'L') {
        const MmmUi *m = mmm_view(trace->leaving);
        trace->count++;
        trace->chatting = m->chatting;
        trace->screen = m->screen;
    }
    return 1;
}

/* Observe the adapter while the room broadcasts to a different member. */
static void chat_exit_routes(void) {
    static Session s;
    static Memory output;
    SessionIO io = {&output, text, NULL, NULL};
    const struct {
        const char *name;
        const char *command;
        int chatting;
        MmmScreen screen;
    } cases[] = {
        {"mmm", "/leave", 0, MAIN_SCREEN},
        {"mmm", ".", 0, MAIN_SCREEN},
        {"mmm", "/", 0, MAIN_SCREEN},
        {"mash", "/leave", 0, MAIN_SCREEN},
        {"mash", ".", 0, MAIN_SCREEN},
        {"ktbbs", "//", 0, CHAT_SCREEN},
        {"big-model", "/leave", 1, CHAT_SCREEN},
        {"wani-bbs", ".", 1, CHAT_SCREEN},
        {"wani-bbs", "/leave", 1, CHAT_SCREEN},
        {"net-cock", ".OFF", 1, CHAT_SCREEN},
        {"net-cock", ".Q", 1, CHAT_SCREEN},
        {"vs", "//", 1, CHAT_SCREEN},
        {"wwiv", "/leave", 0, MAIN_SCREEN},
        {"erika-k", "..", 0, CHAT_SCREEN},
        {"erika-k", "/LEAVE", 0, CHAT_SCREEN},
        {"erika-k", ".", 0, CHAT_SCREEN},
        {"erika-k", "/", 0, CHAT_SCREEN},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        SessionUiConfig cfg = session_ui_default();
        assert(session_ui_configure(&cfg, "FIXED", cases[i].name, cases[i].name));
        reset(&output);
        assert(session_init_ui(&s, io, 55, 0, 1, 1, 1, LANGUAGE_EN, &cfg));
        s.core.user = 1;
        MmmUi *m = mmm_state(&s);
        m->screen = CHAT_SCREEN;
        m->chatting = 1;
        LeaveTrace trace = {.leaving = &s};
        assert(chat_join(56, 2, "peer", "Peer", observe_departure, &trace));
        assert(chat_join(55, 1, "caller", "Caller", observe_departure, &trace));
        reset(&output);
        assert(session_line(&s, cases[i].command, strlen(cases[i].command), 10));
        assert(trace.count == 1 && trace.chatting == cases[i].chatting);
        assert(trace.screen == cases[i].screen && !m->chatting && m->screen == MAIN_SCREEN);
        if (s.ui_binding.active == session_ui_erika_k()) {
            assert(erika_state(&s)->prompt == ERIKA_CALL_SCREEN);
        }
        chat_disconnect(55);
        assert(trace.count == 1);
        chat_disconnect(56);
        session_dispose(&s);
    }
}

/** Validate the same complete input as the original adapter before stripping /say. */
static void busy_chat_commands(void) {
    static Session session;
    static MmmUi ui;
    static Memory output;
    session.core.active = session.core.user = session.core.pending = 1;
    session.connection.io = (SessionIO){&output, text, NULL, NULL};
    session.ui_binding.state = &ui;
    session.ui_binding.active = session_ui_mmm();
    ui.screen = CHAT_SCREEN;
    ui.language = LANGUAGE_EN;
    ui.job = JOB_MAIL;

    char full[CHAT_TEXT + 1];
    memset(full, 'x', CHAT_TEXT);
    memcpy(full, "/say ", 5);
    full[CHAT_TEXT] = 0;
    char over[CHAT_TEXT + 2];
    memcpy(over, full, CHAT_TEXT);
    strcpy(over + CHAT_TEXT, "x");
    const struct {
        const char *input;
        int valid;
    } cases[] = {
        {"hello", 1},   {"/who", 1}, {"/wire 4 Hello", 1}, {"/say /who", 1}, {full, 1},
        {over, 0},      {"", 0},     {"/other", 0},        {"/wire 4", 0},   {"/wire 0 hi", 0},
        {"bad\033", 0},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char line[sizeof(over)];
        strcpy(line, cases[i].input);
        reset(&output);
        assert(mmm_service_line(&session, line));
        assert((strstr((char *)output.data, "Request unavailable") != NULL) == cases[i].valid);
        assert((strstr((char *)output.data, "Invalid command") != NULL) == !cases[i].valid);
        assert(session.core.pending && ui.job == JOB_MAIL && ui.screen == CHAT_SCREEN);
    }
    const MmmChatMessage kinds[] = {MMM_CHAT_CALL, MMM_CHAT_SAY};
    for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
        reset(&output);
        assert(!mmm_chat_message(&session, kinds[i], ""));
        assert(!mmm_chat_message(&session, kinds[i], "\xc0\xaf"));
        assert(!mmm_chat_message(&session, kinds[i], "hello\033"));
        assert(!mmm_chat_message(&session, kinds[i], over));
        assert(!output.size);
        assert(mmm_chat_message(&session, kinds[i], full));
        assert(strstr((char *)output.data, "Request unavailable"));
        assert(session.core.pending && ui.job == JOB_MAIL && ui.screen == CHAT_SCREEN);
    }
}

/** MASH ! counts leading zeroes toward ten digits. /wire accepts longer padding. */
static void busy_telegram_lines(void) {
    static Session session;
    static Memory output;
    session.core.active = session.core.user = session.core.pending = 1;
    session.connection.io = (SessionIO){&output, text, NULL, NULL};
    const struct {
        const char *input;
        int valid;
    } cases[] = {
        {"/wire 00000000004 Keep Case", 1},
        {"/wire 4294967296 message", 0},
        {"! 0000000004 Keep Case", 1},
        {"! 00000000004 Keep Case", 0},
        {"! 4", 0},
        {"! 4 bad\033", 0},
    };
    session.ui_binding.active = session_ui_mash();
    session.ui_binding.state = calloc(1, session.ui_binding.active->state_size);
    assert(session.ui_binding.state);
    MmmUi *ui = mmm_state(&session);
    ui->language = LANGUAGE_EN;
    ui->job = JOB_MAIL;
    ui->screen = CHAT_SCREEN;
    ui->chatting = 1;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char line[64];
        strcpy(line, cases[i].input);
        reset(&output);
        mmm_ui_shared_command(&session, line);
        assert((strstr((char *)output.data, "Request unavailable") != NULL) == cases[i].valid);
        assert((strstr((char *)output.data, "Invalid command") != NULL) == !cases[i].valid);
        assert(session.core.pending && ui->job == JOB_MAIL && ui->screen == CHAT_SCREEN);
    }
    free(session.ui_binding.state);
}

/** A listed destination must still accept telegrams. WANI uses the live line.
 * Accepted input on a busy session gets only the submission error. */
static void busy_telegram_targets(void) {
    static Session s;
    static Memory output;
    const struct {
        const SessionUiAdapter *profile;
        const char *prefix;
        const char *invalid;
    } routes[] = {
        {session_ui_net_cock(), ".P", "Use .L"},
        {session_ui_vs(), "/T", "Run /W"},
        {session_ui_wani_bbs(), "/wire", "Invalid command"},
    };
    const struct {
        const char *argument;
        int listed;
        int live;
    } cases[] = {
        {"007 Keep Case", 1, 1},       {"8 muted", 0, 1}, {"9 absent", 0, 1},  {"0 zero", 0, 0},
        {"4294967296 overflow", 0, 0}, {"7", 0, 0},       {"7 bad\033", 0, 0},
    };
    s.core.active = s.core.user = s.core.pending = 1;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
        const SessionUiAdapter *profile = routes[i].profile;
        s.ui_binding.active = profile;
        s.ui_binding.state = calloc(1, profile->state_size);
        assert(s.ui_binding.state);
        MmmUi *ui = mmm_state(&s);
        ui->language = LANGUAGE_EN;
        ui->job = JOB_MAIL;
        ui->screen = CHAT_SCREEN;
        ui->chatting = 1;
        if (profile != session_ui_wani_bbs()) {
            ChatPresence *list = profile == session_ui_vs()
                                     ? &((VsUi *)s.ui_binding.state)->peers
                                     : &((NetCockUi *)s.ui_binding.state)->peers;
            list->count = 2;
            list->rows[0] =
                (ChatPresenceRow){.connection = 7, .generation = 42, .accepts_telegram = 1};
            list->rows[1] = (ChatPresenceRow){.connection = 8, .generation = 43};
        }
        for (size_t j = 0; j < sizeof(cases) / sizeof(cases[0]); j++) {
            char line[64];
            snprintf(line, sizeof(line), "%s %s", routes[i].prefix, cases[j].argument);
            reset(&output);
            if (profile == session_ui_vs()) {
                assert(vs_telegram_command(&s, vs_command(line)));
            } else if (profile == session_ui_net_cock()) {
                net_cock_line(&s, line);
            } else {
                wani_line(&s, line);
            }
            int valid = profile == session_ui_wani_bbs() ? cases[j].live : cases[j].listed;
            assert((strstr((char *)output.data, "Request unavailable") != NULL) == valid);
            assert((strstr((char *)output.data, routes[i].invalid) != NULL) == !valid);
            assert(s.core.pending && ui->job == JOB_MAIL && ui->screen == CHAT_SCREEN);
        }
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
}

/** An omitted game number lists games. Explicit zero must not reach the worker. */
static void busy_game_selection(void) {
    static Session s;
    static Memory output;
    const struct {
        const SessionUiAdapter *adapter;
        const char *command;
    } profiles[] = {
        {session_ui_big_model(), ""},
        {session_ui_wani_bbs(), "g"},
        {session_ui_net_cock(), "GAMES"},
    };
    const struct {
        const char *number;
        int submitted;
    } cases[] = {{"", 1}, {"007", 1}, {"4294967295", 1}, {"0", 0}, {"4294967296", 0}, {"7x", 0}};
    s.core.active = s.core.user = s.core.pending = 1;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        const SessionUiAdapter *ui = profiles[i].adapter;
        const char *command = profiles[i].command;
        for (size_t j = 0; j < sizeof(cases) / sizeof(cases[0]); j++) {
            s.ui_binding.active = ui;
            s.ui_binding.state = calloc(1, ui->state_size);
            assert(s.ui_binding.state);
            MmmUi *m = mmm_state(&s);
            m->language = LANGUAGE_EN;
            m->screen = *command ? MAIN_SCREEN : GAMES_SCREEN;
            m->job = JOB_MAIL;
            char line[64];
            const char *number = cases[j].number;
            snprintf(line, sizeof(line), "%s%s%s", command, *command && *number ? " " : "", number);
            reset(&output);
            ui->line(&s, line, strlen(line));
            assert((strstr((char *)output.data, "Request unavailable") != NULL) ==
                   cases[j].submitted);
            assert(output.size && s.core.pending && m->job == JOB_MAIL);
            if (ui == session_ui_big_model() && !strcmp(number, "0")) {
                assert(m->screen == BIG_MODEL_EXT_SCREEN);
            } else if (!cases[j].submitted) {
                assert(strstr((char *)output.data, "Invalid command"));
                assert(m->screen == (*command ? MAIN_SCREEN : GAMES_SCREEN));
            } else {
                assert(m->screen == GAMES_SCREEN);
            }
            free(s.ui_binding.state);
            s.ui_binding.state = NULL;
        }
    }
}

/** Reading commands are passed on intact. Only service exits stop a scan. */
static void service_navigation(void) {
    static Session s;
    static MmmUi ui;
    static Memory output;
    s.ui_binding.active = session_ui_mmm();
    s.ui_binding.state = &ui;
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = s.core.pending = 1;
    ui.language = LANGUAGE_EN;
    ui.job = JOB_MAIL;
    ui.continuous = ui.stream_paused = ui.stream_is_board = 1;
    const MmmScreen readers[] = {MAIN_SCREEN, NOTES_SCREEN, BOARD_SCREEN, INDEX_SCREEN,
                                 OPEN_SCREEN};
    for (size_t i = 0; i < sizeof(readers) / sizeof(readers[0]); i++) {
        ui.screen = readers[i];
        char line[] = "PlAy 7";
        assert(!mmm_service_line(&s, line));
        assert(!strcmp(line, "PlAy 7") && !output.size && ui.screen == readers[i]);
        assert(!mmm_service_line(&s, (char[]){"/"}) && ui.screen == readers[i]);
    }
    ui.screen = GAMES_SCREEN;
    const struct {
        const char *input;
        int valid;
    } games[] = {
        {"", 1},       {"LIST 7", 1}, {"PlAy\t007", 1}, {"4294967295", 1}, {"play", 0},
        {"play 0", 0}, {"0", 0},      {"3 7", 0},       {"4294967296", 0}, {"3x", 0},
    };
    for (size_t i = 0; i < sizeof(games) / sizeof(games[0]); i++) {
        char line[32];
        strcpy(line, games[i].input);
        reset(&output);
        assert(mmm_service_line(&s, line));
        const char *message = games[i].valid ? "Request unavailable" : "Invalid command";
        assert(strstr((char *)output.data, message) && ui.screen == GAMES_SCREEN);
    }
    reset(&output);
    assert(mmm_service_line(&s, (char[]){"?"}));
    assert(strstr((char *)output.data, "MMM / Games") && ui.screen == GAMES_SCREEN);
    assert(ui.continuous && ui.stream_paused && ui.stream_is_board);
    for (int i = 0; i < 2; i++) {
        char exit_key[] = {i ? '/' : '.', 0};
        ui.screen = NEW_SCREEN;
        ui.continuous = ui.stream_paused = ui.stream_is_board = 1;
        reset(&output);
        assert(mmm_service_line(&s, exit_key));
        assert(output.size && ui.screen == MAIN_SCREEN);
        assert(!ui.continuous && !ui.stream_paused && !ui.stream_is_board);
        assert(s.core.pending && ui.job == JOB_MAIL);
    }
}

static int menu_rendered(Session *s, DisplayScreen screen) {
    static char rendered[DISPLAY_OUTPUT_MAX];
    return !!session_display_render(s, screen, 0, rendered, sizeof(rendered));
}

/** A chat notification during editing is specific to RTBBS. */
static void editor_visibility_case(Session *s, const SessionUiAdapter *profile, unsigned flags) {
    int editing = flags & 1;
    int chatting = !!(flags & 2);
    int connector = !!(flags & 4);
    s->connection.connector_token[0] = connector ? 'X' : 0;
    if (profile == session_ui_rtbbs()) {
        rtbbs(s)->presentation.ui.enabled = 1;
        rtbbs(s)->editor.editing = editing;
        rtbbs(s)->conversation.chatting = chatting;
        assert(menu_rendered(s, DISPLAY_READER_MORE) == !connector);
        assert(menu_rendered(s, DISPLAY_TALK_SELECT) == !connector);
        assert(menu_rendered(s, DISPLAY_ONLINE_END) == (!editing || !connector));
    } else {
        MmmUi *m = mmm_state(s);
        m->language = LANGUAGE_EN;
        m->input = editing ? INPUT_BODY : INPUT_NONE;
        m->chatting = chatting;
        if (profile == session_ui_wani_bbs()) {
            assert(menu_rendered(s, DISPLAY_WANI_SIGNATURE_INSERTED) == !connector);
            assert(menu_rendered(s, DISPLAY_WANI_SIGNATURE_SAVED) == !editing);
        }
    }
    assert(menu_rendered(s, DISPLAY_MAIN_MENU) == !editing);
    assert(menu_rendered(s, DISPLAY_SHARED_BODY) == !connector);
    int overlay = profile == session_ui_rtbbs() && chatting && !connector;
    assert(menu_rendered(s, DISPLAY_CHAT_LEFT) == (!editing || overlay));
    assert(menu_rendered(s, DISPLAY_WIRE_IN) == (!editing || overlay));
}

static void editor_visibility(void) {
    static Session s;
    static Memory output;
    const SessionUiAdapter *profiles[] = {session_ui_rtbbs(), session_ui_mmm(),
                                          session_ui_wani_bbs()};
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = 1;
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        const SessionUiAdapter *profile = profiles[i];
        s.ui_binding.active = profile;
        s.ui_binding.state = calloc(1, profile->state_size);
        assert(s.ui_binding.state);
        for (unsigned flags = 0; flags < 8; flags++) {
            editor_visibility_case(&s, profile, flags);
        }
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
}

/** Role-specific resources also require a logged-in member. */
static void management_visibility(void) {
    static Session s;
    static Memory output;
    static char rendered[DISPLAY_OUTPUT_MAX];
    const SessionUiAdapter *profiles[] = {session_ui_rtbbs(), session_ui_mmm(),
                                          session_ui_wani_bbs()};
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = 1;
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        const SessionUiAdapter *profile = profiles[i];
        s.ui_binding.active = profile;
        s.ui_binding.state = calloc(1, profile->state_size);
        assert(s.ui_binding.state);
        if (profile == session_ui_rtbbs()) {
            rtbbs(&s)->presentation.ui.enabled = 1;
        } else {
            mmm_state(&s)->language = LANGUAGE_EN;
        }
        for (unsigned flags = 0; flags < 8; flags++) {
            s.core.user = flags & 1;
            s.core.admin = !!(flags & 2);
            s.core.sigop = !!(flags & 4);
            int admin = s.core.user && s.core.admin;
            int sigop = s.core.user && s.core.sigop;
            int manage = admin || sigop;
            int result = profile != session_ui_wani_bbs() || manage;
            assert(!!session_display_render(&s, DISPLAY_MANAGE_RESULT, 0, rendered,
                                            sizeof(rendered)) == result);
            assert(!!session_display_render(&s, DISPLAY_MANAGEMENT_MENU, 0, rendered,
                                            sizeof(rendered)) == manage);
            if (profile == session_ui_rtbbs()) {
                const DisplayMenuView removal = {.member_removal = 3};
                assert(!!session_display_render(&s, DISPLAY_ADMIN_MENU, 0, rendered,
                                                sizeof(rendered)) == admin);
                assert(!!session_display_render(&s, DISPLAY_SIGOP_MENU, 0, rendered,
                                                sizeof(rendered)) == sigop);
                assert(!!session_display_render(&s, DISPLAY_RTBBS_MEMBER_REMOVED, 0, rendered,
                                                sizeof(rendered)) == admin);
                assert(session_display_render_menu(&s, DISPLAY_RTBBS_MEMBER_REMOVED, &removal, 0,
                                                   rendered, sizeof(rendered)));
            }
        }
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
}

/* A dialect may be busy even when the shared menu has no active prompt. */
static void extension_routes(void) {
    static Session s;
    static VsUi state;
    static Memory output;
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.ui_binding.active = session_ui_vs();
    s.ui_binding.state = &state;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = s.core.pending = 1;
    s.core.sigop = 1;
    MmmUi *m = &state.common;
    m->language = LANGUAGE_EN;
    m->job = JOB_MAIL;
    const MmmScreen screens[] = {MAIN_SCREEN, MAIL_SCREEN, FILER_SCREEN};
    const char *markers[] = {"LN SIGNATURE", "LN GETALL", "LN BATCH"};
    for (unsigned i = 0; i < 3; i++) {
        m->screen = screens[i];
        reset(&output);
        mmm_extensions_hint(&s);
        assert(strstr((char *)output.data, "Liner Notes extensions"));
        reset(&output);
        s.ui_binding.active->line(&s, (char[]){"lN"}, 2);
        for (unsigned j = 0; j < 3; j++) {
            assert((strstr((char *)output.data, markers[j]) != NULL) == (i == j));
        }
        assert((strstr((char *)output.data, "LN MANAGE") != NULL) == (i == 0));
        reset(&output);
        char command[] = "LN manage extra";
        s.ui_binding.active->line(&s, command, strlen(command));
        assert(strstr((char *)output.data, "Invalid command"));
        assert(m->screen == screens[i] && s.core.pending && m->job == JOB_MAIL);
    }
    for (unsigned i = 0; i < 5; i++) {
        reset(&output);
        s.core.user = i != 0;
        m->screen = i == 1 ? BOARD_SCREEN : MAIN_SCREEN;
        m->input = i == 2 ? INPUT_LOGIN : INPUT_NONE;
        m->application.step = i == 3;
        state.scan = i == 4;
        mmm_extensions_hint(&s);
        assert(!output.size);
    }
}

static void management_navigation(void) {
    static Session s;
    static Memory output;
    const struct {
        const SessionUiAdapter *adapter;
        MmmScreen start;
        const char *command;
        MmmScreen denied;
    } cases[] = {
        {session_ui_mmm(), MAIN_SCREEN, "LN manage", MAIN_SCREEN},
        {session_ui_mash(), MAIN_SCREEN, "LN manage", MAIN_SCREEN},
        {session_ui_ktbbs(), MAIN_SCREEN, "LN manage", MAIN_SCREEN},
        {session_ui_big_model(), MAIN_SCREEN, "LN manage", MAIN_SCREEN},
        {session_ui_wani_bbs(), MAIN_SCREEN, "LN manage", MAIN_SCREEN},
        {session_ui_net_cock(), MAIN_SCREEN, "LN manage", MAIN_SCREEN},
        {session_ui_vs(), MAIN_SCREEN, "LN manage", MAIN_SCREEN},
        {session_ui_wwiv(), MAIN_SCREEN, "LN manage", MAIN_SCREEN},
        {session_ui_erika_k(), MAIN_SCREEN, "LN manage", MAIN_SCREEN},
        {session_ui_ktbbs(), KTBBS_EXT_SCREEN, "manage", KTBBS_EXT_SCREEN},
        {session_ui_big_model(), BIG_MODEL_EXT_SCREEN, "manage", MANAGE_SCREEN},
        {session_ui_net_cock(), MAIN_SCREEN, "ADMIN", MANAGE_SCREEN},
        {session_ui_vs(), MAIN_SCREEN, "MANAGE", MANAGE_SCREEN},
    };
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = s.core.pending = 1;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const SessionUiAdapter *ui = cases[i].adapter;
        for (unsigned role = 0; role < 4; role++) {
            s.core.admin = role & 1;
            s.core.sigop = !!(role & 2);
            s.ui_binding.active = ui;
            s.ui_binding.state = calloc(1, ui->state_size);
            assert(s.ui_binding.state);
            MmmUi *m = mmm_state(&s);
            m->language = LANGUAGE_EN;
            m->screen = cases[i].start;
            m->job = JOB_MAIL;
            char line[32];
            snprintf(line, sizeof(line), "%s", cases[i].command);
            reset(&output);
            ui->line(&s, line, strlen(line));
            assert(m->screen == (role ? MANAGE_SCREEN : cases[i].denied));
            assert(output.size && s.core.pending && m->job == JOB_MAIL);
            assert((strstr((char *)output.data, "Invalid command") != NULL) == !role);
            assert((strstr((char *)output.data, "info [BOARD]") != NULL) == !!role);
            free(s.ui_binding.state);
            s.ui_binding.state = NULL;
        }
    }
}

/* Identical completion tags must not borrow another dialect's cursor rules. */
static void board_position_actions(Session *s, const SessionUiAdapter *ui, MmmUi *m,
                                   OperationResult *result) {
    for (int action = OPEN_BOARD_MENU; action <= OPEN_NEW_OR_INDEX; action++) {
        m->action = (MmmBoardAction)action;
        int last = ui == session_ui_wwiv() ? WWIV_SCAN_BOARD : WWIV_IDLE;
        for (int scan = WWIV_IDLE; scan <= last; scan++) {
            if (ui == session_ui_wwiv()) {
                wwiv_state(s)->scan = (WwivScan)scan;
            }
            int keep =
                m->job == JOB_STREAM_READ || m->job == JOB_NOTE_DRAFT ||
                m->job == JOB_PFILE_APPEND ||
                (m->job == JOB_BOARD && (action == OPEN_NEW || action == OPEN_NEW_OR_INDEX)) ||
                (ui == session_ui_wwiv() && scan &&
                 (m->job == JOB_WWIV_BODY || m->job == JOB_POST)) ||
                (ui == session_ui_erika_k() && m->job == JOB_ERIKA_BODY);
            assert(ui->keep_position(s, result) == keep);
        }
    }
}

static void profile_board_position(void) {
    static Session s;
    static OperationResult result;
    const SessionUiAdapter *profiles[] = {
        session_ui_mmm(),       session_ui_mash(),     session_ui_ktbbs(),
        session_ui_big_model(), session_ui_wani_bbs(), session_ui_net_cock(),
        session_ui_vs(),        session_ui_wwiv(),     session_ui_erika_k(),
    };
    const MmmJob jobs[] = {JOB_BOARD,     JOB_STREAM_READ, JOB_NOTE_DRAFT, JOB_PFILE_APPEND,
                           JOB_WWIV_BODY, JOB_POST,        JOB_ERIKA_BODY, JOB_MAIL};
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        const SessionUiAdapter *ui = profiles[i];
        s.ui_binding.active = ui;
        s.ui_binding.state = calloc(1, ui->state_size);
        assert(s.ui_binding.state);
        MmmUi *m = mmm_state(&s);
        for (size_t j = 0; j < sizeof(jobs) / sizeof(jobs[0]); j++) {
            m->job = jobs[j];
            board_position_actions(&s, ui, m, &result);
        }
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
}

/** Only a failed transfer clears the pending ZMODEM start flag. */
static void failed_job_notices(void) {
    static Session s;
    static Memory output;
    static OperationResult result;
    const struct {
        const SessionUiAdapter *profile;
        MmmJob job;
        const char *notice;
    } cases[] = {
        {session_ui_mmm(), JOB_AUTH, "Authentication or registration denied"},
        {session_ui_mash(), JOB_UNLOCK, "Authentication or registration denied"},
        {session_ui_mmm(), JOB_OFF, "Could not save the sequencer"},
        {session_ui_mmm(), JOB_TRANSFER, "The operation is unavailable"},
        {session_ui_net_cock(), JOB_TRANSFER, "ZMODEM is unavailable"},
        {session_ui_wani_bbs(), JOB_WANI_PASSWORD, "Password not changed"},
        {session_ui_wani_bbs(), JOB_WANI_SIGNATURE, "Cannot insert signature"},
        {session_ui_mmm(), JOB_MANAGE, "The operation is unavailable"},
        {session_ui_mmm(), JOB_GAME, "Unknown game number"},
    };
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = s.core.pending = 1;
    s.core.board = 7;
    result.feedback.door_error = DOOR_REQUEST_UNKNOWN;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const SessionUiAdapter *profile = cases[i].profile;
        s.ui_binding.active = profile;
        s.ui_binding.state = calloc(1, profile->state_size);
        assert(s.ui_binding.state);
        MmmUi *ui = mmm_state(&s);
        ui->language = LANGUAGE_EN;
        ui->screen = MAIN_SCREEN;
        ui->job = cases[i].job;
        s.connection.zmodem_start = 1;
        reset(&output);
        mmm_result(&s, &result, (SessionResultView){.status = SESSION_RESULT_FAILED}, 50, 0);
        assert(ui->job == JOB_NONE && strstr((char *)output.data, cases[i].notice));
        assert(s.connection.zmodem_start == (cases[i].job != JOB_TRANSFER));
        if (cases[i].job == JOB_GAME) {
            reset(&output);
            s.connection.door = 1;
            ui->job = JOB_GAME;
            strcpy(result.text, "active door");
            mmm_result(&s, &result, (SessionResultView){.status = SESSION_RESULT_OK}, 50, 0);
            assert(!strcmp((char *)output.data, result.text));
            s.connection.door = 0;
        }
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
}

/** Render before entering transfer mode. The MMM family keeps its own fallback. */
static void accepted_transfer_notices(void) {
    static Session s;
    static Memory output;
    static OperationResult result;
    static const struct {
        TransferMode mode;
        unsigned protocol;
        const char *notice;
    } cases[] = {
        {ZHOST_RECEIVE_PERSONAL, PROTOCOL_XMODEM, "personal file, one text file"},
        {VAULT_RESUME_BATCH, PROTOCOL_ZMODEM, "Start ZMODEM in your terminal"},
        {MAIL_RESUME_BATCH, PROTOCOL_ZMODEM, "Start batch upload"},
        {MAIL_SEND_BATCH, PROTOCOL_YMODEM, "using the selected protocol"},
    };
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.ui_binding.active = session_ui_mmm();
    s.ui_binding.state = calloc(1, s.ui_binding.active->state_size);
    assert(s.ui_binding.state);
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = 1;
    MmmUi *ui = mmm_state(&s);
    ui->language = LANGUAGE_EN;
    ui->screen = MAIN_SCREEN;
    result.binary_enter = 1;
    for (int blocked = 0; blocked < 2; blocked++) {
        s.connection.connector_token[0] = blocked ? 'a' : 0;
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            ui->job = JOB_TRANSFER;
            s.connection.zmodem_start = 1;
            s.connection.zmodem_protocol = cases[i].protocol;
            s.connection.zmodem_receive = cases[i].mode;
            reset(&output);
            mmm_result(&s, &result, (SessionResultView){.status = SESSION_RESULT_OK}, 50, 0);
            assert(!s.connection.zmodem_start && s.connection.zmodem);
            if (blocked) {
                assert(
                    !strcmp((char *)output.data, message_text(ui->language, MSG_MENU_UNAVAILABLE)));
            } else {
                assert(strstr((char *)output.data, cases[i].notice));
            }
            s.connection.zmodem = 0;
        }
    }
    free(s.ui_binding.state);
    s.ui_binding.state = NULL;
}

/** Protocol and attachment errors precede helper availability, including fallback dialogs. */
static void transfer_preflight_notices(void) {
    static Session s;
    static Memory output;
    static MmmUi ui;
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.ui_binding.active = session_ui_mmm();
    s.ui_binding.state = &ui;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = 1;
    ui.language = LANGUAGE_EN;
    ui.screen = MAIN_SCREEN;
    for (int blocked = 0; blocked < 2; blocked++) {
        s.connection.connector_token[0] = blocked ? 'a' : 0;
        s.connection.transfer_protocol = PROTOCOL_XMODEM;
        reset(&output);
        mmm_ui_transfer(&s, VAULT_RESUME, 1, "");
        assert(strstr((char *)output.data, "Resume requires ZMODEM"));
        reset(&output);
        mmm_ui_transfer(&s, VAULT_SEND_BATCH, 1, "1");
        assert(strstr((char *)output.data, "one file at a time"));
        batch_reset(&ui.files);
        assert(batch_add(&ui.files, 7, 2) && batch_add(&ui.files, 3, 2));
        batch_downloaded(&ui.files, 7);
        reset(&output);
        mmm_ui_batch_choice(&s, 1);
        assert(strstr((char *)output.data, "one file at a time") && !ui.close_after_batch);
        batch_downloaded(&ui.files, 3);
        reset(&output);
        mmm_ui_batch_choice(&s, 1);
        assert(strstr((char *)output.data, "No pending files.") && !ui.close_after_batch);
        assert(!s.connection.zmodem_start && !s.core.pending && ui.job == JOB_NONE);
        reset(&output);
        mmm_pfile_receive(&s, "");
        assert(strstr((char *)output.data, "Use pfile -b bytes"));
        reset(&output);
        s.connection.transfer_protocol = PROTOCOL_TEXT;
        mmm_pfile_receive(&s, "");
        assert(strstr((char *)output.data, "cannot receive a personal file"));
        reset(&output);
        mmm_mail_batch_result(&s, &(OperationFeedback){0});
        assert(strstr((char *)output.data, "No attachments available"));
        OperationFeedback attachments = {.mail_batch = 1, .count = BATCH_CAPACITY};
        for (unsigned i = 0; i < attachments.count; i++) {
            attachments.ids[i] = UINT32_MAX;
        }
        reset(&output);
        s.connection.transfer_protocol = PROTOCOL_XMODEM;
        mmm_mail_batch_result(&s, &attachments);
        assert(strstr((char *)output.data, "one file at a time"));
        reset(&output);
        attachments.count++;
        mmm_mail_batch_result(&s, &attachments);
        assert(strstr((char *)output.data, "No attachments available"));
        assert(!s.connection.zmodem_start && !s.core.pending && ui.job == JOB_NONE);
    }
}

/** A busy session distinguishes accepted management syntax from a rejected command. */
static void management_commands(void) {
    static Session s;
    static Memory output;
    static const struct {
        const char *name, *argument;
        int sigop, admin;
    } cases[] = {
        {"info", "", 1, 1},          {"audit", "8", 1, 1},     {"hide", "2", 1, 1},
        {"inspect", "", 0, 0},       {"group", "3 4", 1, 1},   {"ungroup", "2", 0, 0},
        {"applications", "", 0, 1},  {"members", "", 0, 1},    {"member", "", 0, 0},
        {"approve", "9", 0, 1},      {"suspend", "bad", 0, 0}, {"reinstate", "10", 0, 1},
        {"boardset", "MiXeD", 0, 1}, {"boardset", "", 0, 0},   {"unknown", "2", 0, 0},
    };
    s.ui_binding.config = session_ui_default();
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    session_core_init(&s.core, 17, 1, 1, 1);
    s.ui_binding.active = session_ui_mmm();
    s.ui_binding.state = calloc(1, s.ui_binding.active->state_size);
    assert(s.ui_binding.state);
    MmmUi *m = mmm_state(&s);
    m->language = LANGUAGE_EN;
    m->screen = MANAGE_SCREEN;
    m->job = JOB_MAIL;
    s.core.user = 7;
    s.core.pending = 1;
    for (unsigned role = 0; role < 4; role++) {
        s.core.admin = !!(role & 1);
        s.core.sigop = !!(role & 2);
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            int handled = s.core.admin ? cases[i].admin : s.core.sigop && cases[i].sigop;
            char arg[32];
            strcpy(arg, cases[i].argument);
            reset(&output);
            assert(mmm_ui_manage_command(&s, cases[i].name, arg) == handled);
            assert(!strcmp(arg, cases[i].argument) && s.core.pending && m->job == JOB_MAIL);
            assert(handled ? strstr((char *)output.data, "Request unavailable") != NULL
                           : !output.size);
        }
    }
    free(s.ui_binding.state);
    s.ui_binding.state = NULL;
}

/** Named and interactive login must remain distinct. Only OFF -n skips a pending save. */
static void shared_member_commands(void) {
    static Session s;
    static Memory output;
    const SessionUiAdapter *profiles[] = {session_ui_mmm(), session_ui_mash()};
    s.ui_binding.config = session_ui_default();
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        session_core_init(&s.core, 17, 1, 1, 1);
        s.ui_binding.active = profiles[i];
        s.ui_binding.state = calloc(1, profiles[i]->state_size);
        assert(s.ui_binding.state);
        MmmUi *m = mmm_state(&s);
        m->language = LANGUAGE_EN;
        m->screen = MAIN_SCREEN;
        reset(&output);
        char usage[] = "login -?", interactive[] = "login", named[] = "login MiXeD";
        mmm_ui_shared_command(&s, usage);
        assert(m->input == INPUT_NONE && !m->login[0]);
        mmm_ui_shared_command(&s, interactive);
        assert(m->input == INPUT_LOGIN);
        m->input = INPUT_NONE;
        mmm_ui_shared_command(&s, named);
        assert(m->input == INPUT_PASSWORD && m->auth_op == 'a' && !strcmp(m->login, "MiXeD"));
        m->input = INPUT_NONE;
        s.core.user = 7;
        char again[] = "login Other", join[] = "register New";
        mmm_ui_shared_command(&s, again);
        mmm_ui_shared_command(&s, join);
        assert(!strcmp(m->login, "MiXeD") && m->input == INPUT_NONE && s.core.user == 7);
        assert(!m->application.step && !s.core.pending);
        m->screen = NOTES_SCREEN;
        m->depth = 2;
        m->parent = 12;
        char home[] = "/";
        mmm_ui_shared_command(&s, home);
        assert(m->screen == MAIN_SCREEN && !m->depth && !m->parent);
        m->sequence_read = 1;
        m->login_at = 21;
        m->job = JOB_MAIL;
        s.core.pending = 1;
        char invalid[] = "off now", save[] = "off", skip[] = "off -n";
        mmm_ui_shared_command(&s, invalid);
        assert(!s.core.closing);
        reset(&output);
        mmm_ui_shared_command(&s, save);
        assert(!s.core.closing && s.core.pending && m->job == JOB_MAIL);
        assert(strstr((char *)output.data, "Request unavailable"));
        mmm_ui_shared_command(&s, skip);
        assert(s.core.closing);
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
}

/** A rejected save keeps the pending job. Invalid syntax must not reach submission. */
static void busy_note_commands(void) {
    static Session session;
    static Memory output;
    const struct {
        const SessionUiAdapter *profile;
        const char *command;
        int valid;
    } cases[] = {
        {session_ui_mmm(), "draft", 1},
        {session_ui_mmm(), "draft resume", 1},
        {session_ui_mmm(), "draft drop", 0},
        {session_ui_mmm(), "draft drop confirm", 1},
        {session_ui_mmm(), "withdraw 8", 0},
        {session_ui_mmm(), "withdraw 8 Confirm", 0},
        {session_ui_mmm(), "withdraw 8 confirm", 1},
        {session_ui_mmm(), "retitle 8", 0},
        {session_ui_mmm(), "retitle 8 Mixed title", 1},
        {session_ui_mmm(), "retitle 4294967296 no", 0},
        {session_ui_mmm(), "boardlabel #4", 1},
        {session_ui_mmm(), "boardlabel #4 Mixed label", 1},
        {session_ui_mmm(), "boardlabel #0 label", 0},
        {session_ui_mmm(), "setsequencer", 1},
        {session_ui_mmm(), "setsequencer invalid", 0},
        {session_ui_mmm(), "new -n", 1},
        {session_ui_mmm(), "new -N", 0},
        {session_ui_mmm(), "scanlist set -x @Case* !#2", 1},
        {session_ui_mmm(), "scanlist reset #2", 0},
        {session_ui_mmm(), "scanlist #3", 0},
        {session_ui_mash(), "scanlist -D", 1},
        {session_ui_mash(), "scanlist set -i", 0},
        {session_ui_big_model(), "6 #3", 1},
        {session_ui_big_model(), "6 ReSeT", 1},
        {session_ui_big_model(), "6 -D", 0},
        {session_ui_big_model(), "6 set #3", 0},
        {session_ui_big_model(), "6 reset #2", 0},
    };
    session.core.active = session.core.user = session.core.pending = 1;
    session.core.board = 7;
    session.connection.io = (SessionIO){&output, text, NULL, NULL};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const SessionUiAdapter *profile = cases[i].profile;
        session.ui_binding.active = profile;
        session.ui_binding.state = calloc(1, profile->state_size);
        assert(session.ui_binding.state);
        MmmUi *ui = mmm_state(&session);
        ui->language = LANGUAGE_EN;
        ui->screen = profile == session_ui_big_model() ? TERM_SCREEN : NOTES_SCREEN;
        ui->job = JOB_MAIL;
        char line[64];
        session.core.admin = !strncmp(cases[i].command, "boardlabel ", 11);
        strcpy(line, cases[i].command);
        reset(&output);
        profile->line(&session, line, strlen(line));
        assert((strstr((char *)output.data, "Request unavailable") != NULL) == cases[i].valid);
        assert((strstr((char *)output.data, "Invalid command") != NULL) == !cases[i].valid);
        assert(session.core.board == 7 && session.core.pending && ui->job == JOB_MAIL);
        free(session.ui_binding.state);
        session.ui_binding.state = NULL;
    }
}

/* Full management names work from both the main and management screens.
 * A pending request keeps these input checks away from the worker. */
static void net_management_commands(void) {
    static Session s;
    static NetCockUi ui;
    static Memory output;
    const MmmScreen screens[] = {MAIN_SCREEN, MANAGE_SCREEN};
    static const struct {
        const char *line;
        int valid;
    } cases[] = {
        {"BCHANGE Mixed", 1}, {"BCHANGE", 0},  {"makeid 7", 1},       {"MAKEID 0", 0},
        {"UDLIST", 1},        {"udlist 9", 1}, {"UDLIST invalid", 0},
    };
    s.core.active = s.core.user = s.core.pending = 1;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.ui_binding.config = session_ui_default();
    s.ui_binding.active = session_ui_net_cock();
    s.ui_binding.state = &ui;
    ui.common.language = LANGUAGE_EN;
    ui.common.job = JOB_PREF;
    for (size_t i = 0; i < sizeof(screens) / sizeof(screens[0]); i++) {
        ui.common.screen = screens[i];
        for (unsigned role = 0; role < 4; role++) {
            s.core.admin = !!(role & 1);
            s.core.sigop = !!(role & 2);
            for (size_t j = 0; j < sizeof(cases) / sizeof(cases[0]); j++) {
                int valid = s.core.admin && cases[j].valid;
                char line[32];
                strcpy(line, cases[j].line);
                reset(&output);
                net_cock_line(&s, line);
                assert((strstr((char *)output.data, "Request unavailable") != NULL) == valid);
                assert((strstr((char *)output.data, "Invalid command") != NULL) == !valid);
                assert(ui.common.screen == screens[i] && ui.input == NC_IDLE);
                assert(ui.common.job == JOB_PREF && s.core.pending);
            }
        }
    }
    s.core.admin = 1;
    s.core.sigop = 0;
    const MmmScreen origins[] = {MAIN_SCREEN, OPEN_SCREEN, INDEX_SCREEN};
    for (size_t i = 0; i < sizeof(origins) / sizeof(origins[0]); i++) {
        ui.common.screen = origins[i];
        reset(&output);
        net_cock_line(&s, i ? (char[]){"!"} : (char[]){"ADMIN"});
        assert(ui.common.screen == MANAGE_SCREEN && output.size);
        net_cock_line(&s, (char[]){"Q"});
        assert(ui.common.screen == MAIN_SCREEN && ui.menu == NC_MAIN_MENU);
        assert(ui.common.job == JOB_PREF && s.core.pending);
    }
}

/* Unknown timestamps keep each dialect's placeholders. A NET-COCK
 * search shows names, while an ID list must not reveal the author field. */
static void dated_article_lists(void) {
    static Session s;
    static NetCockUi net;
    static WaniUi wani;
    static Memory output;
    static OperationResult r;
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = 1;
    s.core.board = 7;
    s.ui_binding.active = session_ui_net_cock();
    s.ui_binding.state = &net;
    net.common.language = LANGUAGE_EN;
    net.page = NC_LIST_IDS;
    net.selected = 4;
    r.page.kind = OPERATION_PAGE_ARTICLES;
    ArticlePage *page = &r.page.data.articles;
    page->count = 2;
    page->next = 35;
    page->rows[0] = (ArticleSummary){.id = 11, .title = "First", .author = "writer"};
    page->rows[1] =
        (ArticleSummary){.id = 34, .title = "Last", .author = "second", .created = UINT64_MAX};
    SessionResultView view = {.status = SESSION_RESULT_OK, .page = &r.page};
    const char *shown = (const char *)output.data;
    net_cock_result(&s, JOB_NET_PAGE, &r, view);
    assert(strstr(shown, "#11  --/--/-- --:--  First"));
    assert(strstr(shown, "#34  --/--/-- --:--  Last"));
    assert(!strstr(shown, "writer") && !strstr(shown, "second"));
    assert(net.list_cursor == 35 && net.selected == 4 && net.common.screen == OPEN_SCREEN);
    reset(&output);
    net_cock_result(&s, JOB_NET_FIND, &r, view);
    assert(net.page == NC_LIST_NAMES && net.list_cursor == 35 && net.selected == 4);
    assert(strstr(shown, "First  writer") && strstr(shown, "Last  second"));

    reset(&output);
    s.ui_binding.active = session_ui_wani_bbs();
    s.ui_binding.state = &wani;
    wani.common.language = LANGUAGE_EN;
    wani.view = WANI_INDEX;
    wani_result(&s, JOB_WANI_PAGE, &r, view);
    assert(strstr(shown, "--  writer") && strstr(shown, "--  second"));
    assert(!strstr(shown, "--/--/--") && wani.row_count == 2);
    puts("PASS: NET-COCK and WANI-BBS article list dates, names and continuation");
}

/* U follows a parent, I retraces the path. Neither a busy queue nor a
 * failed header lookup is allowed to consume a history entry. */
static void net_reader_history(void) {
    static Session s;
    static NetCockUi ui;
    static Memory output;
    static OperationResult r;
    s.core.active = s.core.user = 1;
    s.core.board = 7;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.ui_binding.config = session_ui_default();
    s.ui_binding.active = session_ui_net_cock();
    s.ui_binding.state = &ui;
    ui.common.language = LANGUAGE_EN;
    ui.common.screen = OPEN_SCREEN;
    ui.selected = 31;
    ui.parent = 17;
    for (unsigned depth = 0; depth <= 10; depth++) {
        assert(ui.history_count == depth);
        s.core.pending = 1;
        ui.common.job = JOB_PREF;
        for (int up = 0; up < 2; up++) {
            reset(&output);
            net_cock_line(&s, up ? (char[]){"U"} : (char[]){"i"});
            int valid = up ? depth < 10 : depth > 0;
            assert((strstr((char *)output.data, "Request unavailable") != NULL) == valid);
            assert((strstr((char *)output.data, "Invalid command") != NULL) == !valid);
            assert(ui.history_count == depth && !ui.back_action && ui.common.job == JOB_PREF);
        }
        s.core.pending = 0;
        ui.back_action = NC_HISTORY_PARENT;
        ui.pending_history = ui.selected;
        r.content =
            (OperationContent){.id = ui.parent, .parent = ui.parent - 1, .state = ARTICLE_VISIBLE};
        SessionResultView view = {.status = SESSION_RESULT_OK, .content = &r.content};
        net_cock_result(&s, JOB_NET_HEADER, &r, view);
        assert(!ui.back_action && ui.selected == r.content.id && ui.parent == r.content.parent);
        if (depth < 10) {
            assert(ui.history[depth] == ui.pending_history);
        }
    }
    assert(ui.history_count == 10);
    ui.back_action = NC_HISTORY_RETURN;
    net_cock_result(&s, JOB_NET_HEADER, &r, (SessionResultView){.status = SESSION_RESULT_FAILED});
    assert(!ui.back_action && ui.history_count == 10);
    while (ui.history_count) {
        unsigned depth = ui.history_count;
        ui.back_action = NC_HISTORY_RETURN;
        r.content.id = ui.history[depth - 1];
        net_cock_result(&s, JOB_NET_HEADER, &r,
                        (SessionResultView){.status = SESSION_RESULT_OK, .content = &r.content});
        assert(!ui.back_action && ui.history_count == depth - 1 && ui.selected == r.content.id);
    }
    assert(ui.selected == 31);
    puts("PASS: NET-COCK parent navigation and return history across ten levels");
}

/* The accepted header, displayed body and queued receipt are separate steps.
 * A busy worker must not advance the reader or consume a different job. */
static void net_reader_progress(void) {
    static Session s;
    static NetCockUi ui;
    static Memory output;
    static OperationResult r;
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.core.active = s.core.user = s.core.pending = 1;
    s.core.board = 7;
    s.ui_binding.active = session_ui_net_cock();
    s.ui_binding.state = &ui;
    ui.common.language = LANGUAGE_EN;
    ui.common.screen = OPEN_SCREEN;
    ui.common.job = JOB_PREF;
    ui.selected = 17;
    ui.last_read = 11;
    ui.list_cursor = 33;
    ui.page = NC_LIST_IDS;
    char commands[][5] = {"MORE", "A", "B", "N", "T", "E"};
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
        reset(&output);
        net_cock_line(&s, commands[i]);
        assert(strstr((char *)output.data, "Request unavailable"));
        assert(ui.page == NC_LIST_IDS && !ui.direction && ui.list_cursor == 33);
        assert(ui.selected == 17 && ui.last_read == 11 && ui.common.job == JOB_PREF);
    }

    r.content = (OperationContent){.id = 23, .parent = 5, .state = ARTICLE_CONCEALED};
    SessionResultView view = {
        .status = SESSION_RESULT_OK, .content = &r.content, .body = "reader marker"};
    reset(&output);
    net_cock_result(&s, JOB_NET_HEADER, &r, view);
    assert(!output.size && ui.selected == 17 && !ui.parent);
    ui.continuous = ui.scanning = 1;
    net_cock_result(&s, JOB_NET_BODY, &r, view);
    assert(!strstr((char *)output.data, view.body) && ui.last_read == 11);
    assert(!ui.continuous && !ui.scanning);

    reset(&output);
    r.content.state = ARTICLE_VISIBLE;
    ui.page = NC_HEADER_BODY;
    net_cock_result(&s, JOB_NET_HEADER, &r, view);
    assert(ui.selected == 23 && ui.parent == 5 && ui.last_read == 11);
    assert(strstr((char *)output.data, "Request unavailable"));
    ui.continuous = ui.scanning = 1;
    reset(&output);
    net_cock_result(&s, JOB_NET_BODY, &r, view);
    const char *body = strstr((char *)output.data, view.body);
    assert(body && strstr(body, "Request unavailable"));
    assert(ui.last_read == 23 && !ui.continuous && !ui.scanning);
    assert(s.core.pending && ui.common.job == JOB_PREF);
    puts("PASS: NET-COCK busy reader, hidden content and read receipt order");
}

/* A busy worker makes a valid reply distinguishable from a missing target.
 * Neither P nor F may substitute the other cursor, even with a numeric suffix. */
static void net_reader_keys(void) {
    static Session s;
    static NetCockUi ui;
    static Memory output;
    const MmmScreen screens[] = {OPEN_SCREEN, INDEX_SCREEN, MAIL_SCREEN};
    s.core.active = s.core.user = s.core.pending = 1;
    s.core.board = 7;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.ui_binding.config = session_ui_default();
    s.ui_binding.active = session_ui_net_cock();
    s.ui_binding.state = &ui;
    ui.common.language = LANGUAGE_EN;
    ui.common.job = JOB_PREF;
    for (size_t i = 0; i < sizeof(screens) / sizeof(screens[0]); i++) {
        ui.common.screen = screens[i];
        for (unsigned flags = 0; flags < 8; flags++) {
            ui.selected = flags & 1 ? 13 : 0;
            ui.last_read = flags & 2 ? 11 : 0;
            int selected = flags & 4;
            int valid = (selected ? ui.selected : ui.last_read) != 0;
            reset(&output);
            net_cock_line(&s, selected ? (char[]){"p 99"} : (char[]){"F 99"});
            assert((strstr((char *)output.data, "Request unavailable") != NULL) == valid);
            assert((strstr((char *)output.data, "Invalid command") != NULL) == !valid);
            assert(ui.common.screen == screens[i] && ui.input == NC_IDLE);
            assert(ui.common.job == JOB_PREF && s.core.pending && !ui.common.post_parent);
        }
        net_cock_line(&s, (char[]){"D"});
        assert(ui.input == NC_DELETE);
        net_cock_line(&s, (char[]){"Q"});
        assert(ui.input == NC_IDLE && ui.common.screen == screens[i]);
        net_cock_line(&s, i == 1 ? (char[]){"0"} : (char[]){"q"});
        assert(ui.common.screen == MAIN_SCREEN && ui.menu == NC_MAIN_MENU);
    }
    ui.common.screen = FILER_SCREEN;
    ui.in_batch = 1;
    net_cock_line(&s, (char[]){"0"});
    assert(!ui.in_batch && ui.common.screen == FILER_SCREEN);
    net_cock_line(&s, (char[]){"Q"});
    assert(ui.common.screen == MAIN_SCREEN);
    puts("PASS: NET-COCK reply targets, delete cancellation and batch return keys");
}

/* /CANCEL is special only at the recipient prompt. A direct argument
 * still goes through the usual recipient lookup. */
static void net_mail_entry(void) {
    static Session s;
    static NetCockUi ui;
    static Memory output;
    s.core.active = s.core.user = s.core.pending = 1;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.ui_binding.config = session_ui_default();
    s.ui_binding.active = session_ui_net_cock();
    s.ui_binding.state = &ui;
    ui.common.language = LANGUAGE_EN;
    ui.common.job = JOB_PREF;
    ui.selected = 19;
    ui.last_read = 15;
    ui.parent = 8;
    for (int direct = 0; direct < 2; direct++) {
        ui.common.screen = direct ? MAIN_SCREEN : MAIL_SCREEN;
        reset(&output);
        net_cock_line(&s, direct ? (char[]){"MWRITE"} : (char[]){"w"});
        assert(ui.common.screen == MAIL_SCREEN && ui.input == NC_MAIL_TO);
        net_cock_line(&s, (char[]){"/cancel"});
        assert(ui.input == NC_IDLE && !strstr((char *)output.data, "Request unavailable"));
        ui.common.screen = direct ? MAIN_SCREEN : MAIL_SCREEN;
        net_cock_line(&s, direct ? (char[]){"MW /CANCEL"} : (char[]){"W /CANCEL"});
        assert(ui.common.screen == MAIL_SCREEN && ui.input == NC_IDLE);
        assert(strstr((char *)output.data, "Request unavailable"));
        assert(ui.selected == 19 && ui.last_read == 15 && ui.parent == 8);
    }
    ui.common.screen = MAIN_SCREEN;
    net_cock_line(&s, (char[]){"MREAD 7"});
    assert(ui.common.screen == MAIL_SCREEN && ui.input == NC_IDLE);
    assert(!ui.selected && !ui.last_read && !ui.parent);
    assert(s.core.pending && ui.common.job == JOB_PREF);
}

/* A busy queue distinguishes submission from a local prompt. No delete or
 * retraction may reach it before the dialect-specific confirmation. */
static void busy_mail_selection(void) {
    static Session s;
    static Memory output;
    const struct {
        const SessionUiAdapter *adapter;
        const char *input;
        const char *answer;
        int submitted;
    } cases[] = {
        {session_ui_mmm(), "send MiX", NULL, 1},
        {session_ui_mash(), "send MiX", NULL, 1},
        {session_ui_big_model(), "W MiX", NULL, 1},
        {session_ui_wani_bbs(), "m MiX", NULL, 1},
        {session_ui_net_cock(), "W", "MiX", 1},
        {session_ui_net_cock(), "W", "/CANCEL", 0},
        {session_ui_vs(), "W MiX", NULL, 1},
        {session_ui_wwiv(), "E", "MiX", 1},
        {session_ui_erika_k(), "MW", "MiX", 1},
        {session_ui_erika_k(), "MW 12345678901234567890123456789012", NULL, 1},
        {session_ui_erika_k(), "MW 123456789012345678901234567890123", NULL, 0},
        {session_ui_erika_k(), "MX", NULL, 1},
        {session_ui_erika_k(), "UNREAD", NULL, 1},
        {session_ui_erika_k(), "SENT", NULL, 1},
        {session_ui_big_model(), "N", NULL, 1},
        {session_ui_big_model(), "R", NULL, 1},
        {session_ui_net_cock(), "L", NULL, 1},
        {session_ui_net_cock(), "A", NULL, 1},
        {session_ui_vs(), "SENT", NULL, 1},
        {session_ui_net_cock(), "R 4294967295", NULL, 1},
        {session_ui_net_cock(), "R 4294967296", NULL, 0},
        {session_ui_net_cock(), "B", NULL, 1},
        {session_ui_wani_bbs(), "=", NULL, 1},
        {session_ui_wani_bbs(), "B", NULL, 1},
        {session_ui_vs(), "7", NULL, 1},
        {session_ui_ktbbs(), "R 7", NULL, 1},
        {session_ui_ktbbs(), "K 7", "N", 0},
        {session_ui_ktbbs(), "K 7", "Y", 1},
        {session_ui_wwiv(), "D", "N", 0},
        {session_ui_wwiv(), "D", "Y", 1},
        {session_ui_erika_k(), "MKILL 7", "N", 0},
        {session_ui_erika_k(), "MKILL 7", "Y", 1},
    };
    s.core.active = s.core.user = s.core.pending = 1;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const SessionUiAdapter *ui = cases[i].adapter;
        s.ui_binding.active = ui;
        s.ui_binding.state = calloc(1, ui->state_size);
        assert(s.ui_binding.state);
        MmmUi *m = mmm_state(&s);
        m->screen = MAIL_SCREEN;
        m->language = LANGUAGE_EN;
        m->job = JOB_PREF;
        if (ui == session_ui_wwiv()) {
            wwiv_state(&s)->mail_id = 7;
        }
        char line[64];
        reset(&output);
        strcpy(line, cases[i].input);
        ui->line(&s, line, strlen(line));
        if (cases[i].answer) {
            assert(!strstr((char *)output.data, "Request unavailable"));
            strcpy(line, cases[i].answer);
            ui->line(&s, line, strlen(line));
        }
        assert((strstr((char *)output.data, "Request unavailable") != NULL) == cases[i].submitted);
        assert(s.core.pending && m->job == JOB_PREF);
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
}

/** A continuation requires a cursor and must keep its filter after refusal. */
static void busy_mail_continuation(void) {
    static Session session;
    static Memory output;
    const SessionUiAdapter *profiles[] = {session_ui_mmm(),     session_ui_mash(),
                                          session_ui_erika_k(), session_ui_wwiv(),
                                          session_ui_vs(),      session_ui_big_model()};
    session.core.active = session.core.user = session.core.pending = 1;
    session.connection.io = (SessionIO){&output, text, NULL, NULL};
    for (size_t i = 0; i < sizeof(profiles) / sizeof(*profiles); i++) {
        const SessionUiAdapter *profile = profiles[i];
        session.ui_binding.active = profile;
        session.ui_binding.state = calloc(1, profile->state_size);
        assert(session.ui_binding.state);
        MmmUi *ui = mmm_state(&session);
        ui->language = LANGUAGE_EN;
        ui->screen = MAIL_SCREEN;
        ui->job = JOB_PREF;
        ui->mail_mode = MAIL_LIST_SEARCH;
        strcpy(ui->mail_filter, "MiX");
        const uint32_t cursors[] = {0, 42, UINT32_MAX};
        for (size_t j = 0; j < sizeof(cursors) / sizeof(*cursors); j++) {
            ui->service_next = cursors[j];
            char line[8] = "more";
            if (profile == session_ui_big_model()) {
                strcpy(line, "L");
            }
            reset(&output);
            profile->line(&session, line, strlen(line));
            int submitted = strstr((char *)output.data, "Request unavailable") != NULL;
            assert(submitted == (cursors[j] != 0));
            assert(ui->service_next == cursors[j] && ui->mail_mode == MAIL_LIST_SEARCH);
            assert(!strcmp(ui->mail_filter, "MiX") && ui->job == JOB_PREF);
        }
        free(session.ui_binding.state);
        session.ui_binding.state = NULL;
    }
}

/** KTBBS closes its prompt after a valid recipient even when the worker is busy. */
static void busy_mail_recipient(void) {
    static Session session;
    static Memory output;
    static KtbbsUi ui;
    session.ui_binding.active = session_ui_ktbbs();
    session.ui_binding.state = &ui;
    session.core.active = session.core.user = session.core.pending = 1;
    session.connection.io = (SessionIO){&output, text, NULL, NULL};
    ui.shared.screen = MAIL_SCREEN;
    ui.shared.language = LANGUAGE_EN;
    ui.shared.job = JOB_PREF;
    ui.question = KT_MAIL_TO;
    char too_long[] = "123456789012345678901234567890123";
    char accepted[] = "MiX";
    session.ui_binding.active->line(&session, too_long, strlen(too_long));
    assert(ui.question == KT_MAIL_TO && !strstr((char *)output.data, "Request unavailable"));
    session.ui_binding.active->line(&session, accepted, strlen(accepted));
    assert(ui.question == KT_READY && strstr((char *)output.data, "Request unavailable"));
    assert(session.core.pending && ui.shared.job == JOB_PREF);
}

/** A new profile request updates its filter even when another job owns the queue.
 * Only KTBBS and BIG-Model clear the saved group on an unfiltered listing. */
static void busy_profile_searches(void) {
    static Session session;
    static Memory output;
    const struct {
        const SessionUiAdapter *profile;
        MmmScreen screen;
        const char *line;
        const char *filter;
        unsigned scope;
        uint32_t group;
    } cases[] = {
        {session_ui_mmm(), TERM_SCREEN, "find Case", "Case", 0, 7},
        {session_ui_mash(), TERM_SCREEN, "findfield handle MiX", "MiX", 1, 7},
        {session_ui_mmm(), TERM_SCREEN, "findfield LoCaTiOn Tokyo Bay", "Tokyo Bay", 3, 7},
        {session_ui_mash(), TERM_SCREEN, "findfield bIo 大阪 MiX", "大阪 MiX", 2, 7},
        {session_ui_mmm(), TERM_SCREEN, "ingroup 3", "", 100, 3},
        {session_ui_mash(), TERM_SCREEN, "ingroup 100", "", 100, 100},
        {session_ui_mmm(), TERM_SCREEN, "ingroup 101", "", 100, 101},
        {session_ui_mash(), TERM_SCREEN, "more", "old", 2, 7},
        {session_ui_big_model(), TERM_SCREEN, "4", "", 0, 0},
        {session_ui_ktbbs(), MAIN_SCREEN, "U Mix", "Mix", 0, 0},
        {session_ui_net_cock(), MAIN_SCREEN, "IDLIST", "", 0, 7},
        {session_ui_wwiv(), MAIN_SCREEN, "U", "", 0, 7},
        {session_ui_erika_k(), MAIN_SCREEN, "MEMB", "", 0, 7},
    };
    session.core.active = session.core.user = session.core.pending = 1;
    session.connection.io = (SessionIO){&output, text, NULL, NULL};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const SessionUiAdapter *profile = cases[i].profile;
        session.ui_binding.active = profile;
        session.ui_binding.state = calloc(1, profile->state_size);
        assert(session.ui_binding.state);
        MmmUi *ui = mmm_state(&session);
        ui->language = LANGUAGE_EN;
        ui->screen = cases[i].screen;
        ui->job = JOB_MAIL;
        ui->profile_scope = 2;
        ui->profile_group = 7;
        ui->profile_next = 14;
        strcpy(ui->profile_filter, "old");
        char line[64];
        strcpy(line, cases[i].line);
        reset(&output);
        profile->line(&session, line, strlen(line));
        assert(strstr((char *)output.data, "Request unavailable"));
        assert(ui->profile_scope == cases[i].scope && ui->profile_group == cases[i].group);
        assert(!strcmp(ui->profile_filter, cases[i].filter) && ui->profile_next == 14);
        assert(session.core.pending && ui->job == JOB_MAIL);
        free(session.ui_binding.state);
        session.ui_binding.state = NULL;
    }
}

/* A rejected stream read pauses without consuming a row. KTBBS Enter
 * advances its independent manual cursor on selection, even when busy. */
static void busy_news_reads(void) {
    static Session s;
    static Memory output;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.ui_binding.config = session_ui_default();
    s.core.active = s.core.user = s.core.pending = 1;
    s.core.board = 7;
    const SessionUiAdapter *profiles[] = {session_ui_mmm(), session_ui_mash(), session_ui_ktbbs()};
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        const SessionUiAdapter *ui = profiles[i];
        s.ui_binding.active = ui;
        s.ui_binding.state = calloc(1, ui->state_size);
        assert(s.ui_binding.state);
        MmmUi *m = mmm_state(&s);
        m->language = LANGUAGE_EN;
        m->screen = NEW_SCREEN;
        m->job = JOB_MAIL;
        m->row_count = 2;
        m->rows[0] = 36;
        m->rows[1] = 48;
        char selection[] = "2";
        reset(&output);
        ui->line(&s, selection, 1);
        assert(strstr((char *)output.data, "Request unavailable"));
        if (ktbbs_active(&s)) {
            KtbbsUi *k = s.ui_binding.state;
            assert(!k->news_at);
            char enter[] = "";
            reset(&output);
            ui->line(&s, enter, 0);
            assert(k->news_at == 1 && strstr((char *)output.data, "Request unavailable"));
        }
        m->continuous = 1;
        m->stream_at = 1;
        reset(&output);
        mmm_stream_step(&s);
        assert(strstr((char *)output.data, "Request unavailable"));
        assert(!m->continuous && m->stream_paused && m->stream_at == 1);
        assert(s.core.board == 7 && s.core.pending && m->job == JOB_MAIL);
        assert(m->screen == NEW_SCREEN && m->rows[1] == 48 && !m->stream_seen);
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
}

/** Reading another board during a scan must not change the selected board. */
static void scoped_article_reads(void) {
    static Session session;
    static WwivUi ui;
    static Memory output;
    session.core.active = session.core.user = session.core.pending = 1;
    session.core.board = 7;
    session.connection.io = (SessionIO){&output, text, NULL, NULL};
    session.ui_binding.state = &ui;
    session.ui_binding.active = session_ui_wwiv();
    ui.common.job = JOB_MAIL;
    const uint32_t boards[] = {0, 7, 42, UINT32_MAX};
    for (size_t i = 0; i < sizeof(boards) / sizeof(boards[0]); i++) {
        OperationRequest *q = mmm_scan_article_request(&session, boards[i]);
        assert(q && q->op == 'Z' && q->action == EXTRA_DIRECT);
        assert(q->scope == 1 && q->board == boards[i] && q->role_board == 7);
        assert(!q->number && !q->cursor);
        q->number = 18;
        assert(!mmm_submit(&session, q, JOB_WWIV_BODY));
        assert(!mmm_read_board_article(&session, 18, boards[i], JOB_READ));
        assert(session.core.board == 7 && session.core.pending && ui.common.job == JOB_MAIL);
    }
}

/* History continuation needs the cursor returned for that UI. A busy
 * submission must leave both the cursor and the outstanding job intact. */
static void activity_navigation(void) {
    static Session s;
    static Memory output;
    static OperationResult result;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.ui_binding.config = session_ui_default();
    s.connection.columns = 80;
    s.core.active = s.core.user = 1;
    const SessionUiAdapter *profiles[] = {session_ui_wwiv(), session_ui_erika_k()};
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        const SessionUiAdapter *ui = profiles[i];
        s.ui_binding.active = ui;
        s.ui_binding.state = calloc(1, ui->state_size);
        assert(s.ui_binding.state);
        int wwiv = ui == session_ui_wwiv();
        MmmUi *m = mmm_state(&s);
        m->screen = MAIN_SCREEN;
        m->language = LANGUAGE_EN;
        uint32_t *cursor = wwiv ? &wwiv_state(&s)->log_next : &erika_state(&s)->activity_next;
        result.page.kind = OPERATION_PAGE_USERTABLE;
        SessionResultView view = {.status = SESSION_RESULT_OK, .page = &result.page};
        for (unsigned page = 0; page < 2; page++) {
            reset(&output);
            s.core.pending = 0;
            m->job = wwiv ? JOB_WWIV_ACTIVITY : JOB_ERIKA_ACTIVITY;
            result.page.data.usertable.next = page ? 0 : 57;
            mmm_result(&s, &result, view, 10, 0);
            assert(*cursor == result.page.data.usertable.next);
            assert(strstr((char *)output.data, wwiv ? "Today's connections" : "Access log"));
            m->job = JOB_PREF;
            s.core.pending = 1;
            for (int more = 0; more <= 1; more++) {
                reset(&output);
                char line[8];
                snprintf(line, sizeof(line), "%c%s", wwiv ? 'L' : 'V', more ? " +" : "");
                ui->line(&s, line, strlen(line));
                int submitted = strstr((char *)output.data, "Request unavailable") != NULL;
                assert(submitted == (!more || !page));
                assert(s.core.pending && m->job == JOB_PREF);
                assert(*cursor == result.page.data.usertable.next);
            }
        }
        /* A password result must never advance a history cursor, even if the
         * result view still points to a session table. */
        s.core.pending = 0;
        *cursor = 31;
        for (int changed = 0; changed <= 1; changed++) {
            reset(&output);
            result.password_changed = changed;
            m->job = JOB_PASSWORD_CHANGE;
            mmm_result(&s, &result, view, 11, 0);
            assert(*cursor == 31 && m->job == JOB_NONE);
            assert((strstr((char *)output.data, "Password changed.") != NULL) == changed);
        }
        result.password_changed = 0;
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
}

/** A busy worker must not commit a post or replace the selected board during a scan. */
static void busy_wwiv_reader(void) {
    static Session s;
    static Memory output;
    static WwivUi ui;
    s.core.active = s.core.user = s.core.pending = 1;
    s.core.board = 7;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.ui_binding.config = session_ui_default();
    s.ui_binding.active = session_ui_wwiv();
    s.ui_binding.state = &ui;
    ui.common.job = JOB_MAIL;
    ui.common.screen = NEW_SCREEN;
    ui.common.article = 82;
    ui.common.post_parent = 19;
    ui.common.note_board = 6;
    ui.scan = WWIV_SCAN_ALL;
    ui.reading_board = 42;
    ui.title_next = 90;
    ui.cursor = 81;
    strcpy(ui.filter, "test");
    char more[] = "MORE", reply[] = "REPLY";
    wwiv_line(&s, more);
    wwiv_line(&s, reply);
    assert(!ui.title_list && ui.common.post_parent == 19 && ui.common.note_board == 6);
    assert(ui.scan == WWIV_SCAN_ALL && ui.reading_board == 42 && ui.common.article == 82);
    assert(ui.title_next == 90 && ui.cursor == 81 && !strcmp(ui.filter, "test"));
    ui.scan_boards[0] = 55;
    ui.scan_count = 1;
    char advance[] = "B";
    wwiv_line(&s, advance);
    assert(ui.reading_board == 55 && ui.scan_index == 1);
    assert(!ui.common.article && !ui.title_next && !ui.cursor && !ui.filter[0]);
    assert(ui.scan == WWIV_IDLE && ui.common.screen == MAIN_SCREEN);
    ui.common.article = 63;
    ui.title_next = 75;
    ui.cursor = 64;
    strcpy(ui.filter, "again");
    char current[] = "Q";
    wwiv_line(&s, current);
    assert(ui.reading_board == 7 && s.core.board == 7);
    assert(!ui.common.article && !ui.title_next && !ui.cursor && !ui.filter[0]);
    assert(ui.scan == WWIV_IDLE && ui.common.screen == MAIN_SCREEN);
    assert(s.core.pending && ui.common.job == JOB_MAIL);
}

/** Reject oversized fields before dispatch, even when another request is pending. */
static void article_search_limits(void) {
    static Session session;
    static Memory output;
    const SessionUiAdapter *ui = session_ui_vs();
    session.core.active = session.core.user = session.core.pending = 1;
    session.core.board = 7;
    session.connection.io = (SessionIO){&output, text, NULL, NULL};
    session.ui_binding.active = ui;
    session.ui_binding.state = calloc(1, ui->state_size);
    assert(session.ui_binding.state);
    mmm_state(&session)->job = JOB_MAIL;
    const MmmFindField fields[] = {MMM_FIND_AUTHOR, MMM_FIND_TEXT};
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        char term[82];
        size_t limit = fields[i] == MMM_FIND_AUTHOR ? 32 : 80;
        memset(term, 'a', limit + 1);
        term[limit + 1] = 0;
        reset(&output);
        assert(!mmm_find_board_articles(&session, fields[i], term, 9, JOB_VS_PAGE));
        assert(!output.size);
        term[limit] = 0;
        assert(!mmm_find_board_articles(&session, fields[i], term, 9, JOB_VS_PAGE));
        assert(output.size && session.core.pending && session.core.board == 7);
        assert(mmm_state(&session)->job == JOB_MAIL);
    }
    free(session.ui_binding.state);
    session.ui_binding.state = NULL;
}

/* A download key may use the selected file only when the ID is omitted.
 * Invalid explicit numbers must not change the selected protocol. */
static void file_selection_protocol(void) {
    static Session s;
    static Memory output;
    const struct {
        const SessionUiAdapter *ui;
        const char *command;
        uint32_t selected;
        unsigned protocol;
    } cases[] = {
        {session_ui_vs(), "XD", 0, PROTOCOL_ZMODEM},
        {session_ui_vs(), "XD", 7, PROTOCOL_XMODEM},
        {session_ui_vs(), "XD 0", 7, PROTOCOL_ZMODEM},
        {session_ui_vs(), "YD 4294967295", 0, PROTOCOL_YMODEM},
        {session_ui_vs(), "YD 4294967296", 7, PROTOCOL_ZMODEM},
        {session_ui_ktbbs(), "x", 0, PROTOCOL_XMODEM},
        {session_ui_ktbbs(), "Y", 0, PROTOCOL_YMODEM},
        {session_ui_ktbbs(), "Z", 0, PROTOCOL_ZMODEM},
        {session_ui_ktbbs(), "M", 0, PROTOCOL_MLINK},
        {session_ui_ktbbs(), "G", 0, PROTOCOL_ZMODEM},
        {session_ui_net_cock(), "X", 0, PROTOCOL_ZMODEM},
        {session_ui_net_cock(), "x", 7, PROTOCOL_XMODEM},
        {session_ui_net_cock(), "xx", 7, PROTOCOL_ZMODEM},
        {session_ui_net_cock(), "M", 7, PROTOCOL_ZMODEM},
        {session_ui_net_cock(), "G", 7, PROTOCOL_ZMODEM},
        {session_ui_net_cock(), "Y", 7, PROTOCOL_YMODEM},
        {session_ui_net_cock(), "X 0", 7, PROTOCOL_ZMODEM},
        {session_ui_net_cock(), "X 4294967295", 0, PROTOCOL_XMODEM},
        {session_ui_net_cock(), "X 4294967296", 7, PROTOCOL_ZMODEM},
    };
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.core.active = s.core.user = s.core.pending = 1;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const SessionUiAdapter *ui = cases[i].ui;
        s.ui_binding.active = ui;
        void *state = calloc(1, ui->state_size);
        assert(state);
        s.ui_binding.state = state;
        mmm_state(&s)->screen = FILER_SCREEN;
        mmm_state(&s)->job = JOB_PREF;
        mmm_state(&s)->selected_file = cases[i].selected;
        s.connection.transfer_protocol = PROTOCOL_ZMODEM;
        char line[32];
        strcpy(line, cases[i].command);
        reset(&output);
        ui->line(&s, line, strlen(line));
        assert(s.connection.transfer_protocol == cases[i].protocol);
        if (ui == session_ui_ktbbs()) {
            int direction = strcmp(cases[i].command, "G") != 0;
            assert(((KtbbsUi *)state)->upload_protocol == direction);
        }
        assert(s.core.pending && mmm_view(&s)->job == JOB_PREF);
        free(state);
        s.ui_binding.state = NULL;
    }
}

/* A valid date selects a new filter even when the queue is busy. An invalid
 * date must leave the previous filter and directory intact. */
static void file_news_selection(void) {
    static Session session;
    static Memory output;
    const struct {
        const SessionUiAdapter *adapter;
        const char *line;
        int valid;
    } cases[] = {
        {session_ui_ktbbs(), "N 24/02/29", 1},
        {session_ui_ktbbs(), "N 23/02/29", 0},
        {session_ui_wani_bbs(), "down 2024-02-29", 1},
        {session_ui_wani_bbs(), "summary 2024-02-29", 1},
        {session_ui_wani_bbs(), "down 2024/02/29", 0},
        {session_ui_vs(), "NF 2024/02/29", 1},
        {session_ui_vs(), "NF 2024-02-30", 0},
    };
    session.core.active = session.core.user = session.core.pending = 1;
    session.connection.io = (SessionIO){&output, text, NULL, NULL};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const SessionUiAdapter *adapter = cases[i].adapter;
        int vs = adapter == session_ui_vs();
        session.ui_binding.active = adapter;
        session.ui_binding.state = calloc(1, adapter->state_size);
        assert(session.ui_binding.state);
        MmmUi *m = mmm_state(&session);
        m->screen = vs ? MAIN_SCREEN : FILER_SCREEN;
        m->job = JOB_MAIL;
        m->file_action = VAULT_CMD_IN;
        m->service_next = 7;
        strcpy(m->file_path, "TOOLS");
        strcpy(m->file_filter, "old");
        char line[64];
        strcpy(line, cases[i].line);
        reset(&output);
        adapter->line(&session, line, strlen(line));
        assert(m->file_action == (cases[i].valid ? VAULT_CMD_NEWS : VAULT_CMD_IN));
        assert(!strcmp(m->file_filter, cases[i].valid ? "2024-02-29" : "old"));
        assert(!strcmp(m->file_path, vs && cases[i].valid ? "" : "TOOLS"));
        assert(m->screen == (vs && !cases[i].valid ? MAIN_SCREEN : FILER_SCREEN));
        if (adapter == session_ui_ktbbs()) {
            const KtbbsUi *k = session.ui_binding.state;
            assert(k->question == (cases[i].valid ? KT_READY : KT_FILE_NEWS));
        }
        assert(m->job == JOB_MAIL && session.core.pending && m->service_next == 7);
        free(session.ui_binding.state);
        session.ui_binding.state = NULL;
    }
}

/* A list needs one terminator for the whole page, including the footer. */
static void list_capacity(Session *s) {
    const DisplayListRow rows[] = {{.id = 9, .title = "first.txt", .description = "First"},
                                   {.id = 11, .title = "last.txt", .description = "Last"}};
    const DisplayListView view = {.next = 13};
    char expected[2048], actual[2048];
    assert(session_display_render_list(s, DISPLAY_FILE_ROWS, view, rows, 2, 0, expected,
                                       sizeof(expected)));
    const char *first = strstr(expected, "first.txt");
    assert(first && strstr(first, "last.txt"));
    size_t length = strlen(expected);
    assert(length + 1 < sizeof(actual));
    memset(actual, '!', sizeof(actual));
    assert(!session_display_render_list(s, DISPLAY_FILE_ROWS, view, rows, 2, 0, actual, length));
    assert(actual[length] == '!');
    assert(session_display_render_list(s, DISPLAY_FILE_ROWS, view, rows, 2, 0, actual, length + 1));
    assert(!strcmp(actual, expected) && actual[length + 1] == '!');
}

static void list_delivery(void) {
    static Session s;
    static Memory output;
    static const DoorListing games = {
        .games = {{.id = 2, .title = "First game"}, {.id = 6, .title = "Next game"}}, .count = 2};
    const ConnectionSummary admin[] = {{.id = 33, .login = "Alpha"}, {.id = 71, .login = "Beta"}};
    const ChatPresenceRow peers[] = {{.connection = 33, .login = "Alpha"},
                                     {.connection = 71, .login = "Beta", .accepts_telegram = 1}};
    SessionIO io = {&output, text, NULL, NULL};
    const char *body = (const char *)output.data;
    for (int lang = LANGUAGE_JA; lang < LANGUAGE_COUNT; lang++) {
        SessionUiConfig cfg = session_ui_default();
        assert(session_ui_configure(&cfg, "FIXED", "rtbbs", "rtbbs"));
        assert(session_init_ui(&s, io, 33, 4, 1, 1, 1, (Language)lang, &cfg));
        s.core.user = 2;
        list_capacity(&s);
        reset(&output);
        assert(!session_display_emit_admin_connections(&s, admin, 2) && !output.size);
        s.core.admin = 1;
        assert(!session_display_emit_admin_connections(&s, NULL, CONNECTION_MAX + 1));
        assert(!output.size && session_display_emit_admin_connections(&s, admin, 2));
        assert(strstr(body, "Alpha") && strstr(strstr(body, "Alpha"), "Beta"));
        reset(&output);
        assert(session_display_emit_doors(&s, &games, 1));
        assert(strstr(body, "First game") && strstr(strstr(body, "First game"), "Next game"));
        session_dispose(&s);

        cfg = session_ui_default();
        assert(session_ui_configure(&cfg, "FIXED", "erika-k", "erika-k"));
        assert(session_init_ui(&s, io, 33, 4, 1, 1, 1, (Language)lang, &cfg));
        s.core.user = 2;
        reset(&output);
        assert(!session_display_emit_peers(&s, NULL, CONNECTION_MAX + 1, NULL));
        assert(!output.size && session_display_emit_peers(&s, peers, 2, NULL));
        assert(strstr(body, "Alpha") && strstr(strstr(body, "Alpha"), "Beta"));
        session_dispose(&s);
    }
}

/* The vault shares file data, not the screen that owns its continuation. */
static void vault_page_output(void) {
    static Session s;
    static Memory output;
    static BoardResult result;
    const SessionUiAdapter *profiles[] = {session_ui_rtbbs(), session_ui_mmm(), session_ui_mash(),
                                          session_ui_wwiv()};
    SessionIO io = {&output, text, NULL, NULL};
    result.page.kind = OPERATION_PAGE_FILES;
    result.page.vault.kind = VAULT_LIST_SEARCH;
    strcpy(result.page.vault.argument, "MiXeD");
    VaultQueryFiles *files = &result.page.data.files;
    files->count = 1;
    files->next = 78;
    files->rows[0] = (VaultEntry){
        .id = 18, .size = 321, .ascii = 1, .name = "Doc.txt", .description = "Sample @RESET@"};
    files->downloads[0] = UINT64_C(4294967297);
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        for (int lang = LANGUAGE_JA; lang < LANGUAGE_COUNT; lang++) {
            SessionUiConfig config = session_ui_default();
            assert(session_ui_configure(&config, "FIXED", profiles[i]->name, profiles[i]->name));
            assert(session_init_ui(&s, io, 146, 4, 1, 1, 1, (Language)lang, &config));
            s.core.user = 2;
            reset(&output);
            if (profiles[i] == session_ui_rtbbs()) {
                rtbbs(&s)->presentation.pager_enabled = 0;
                assert(session_rtbbs_vault_display(&s, &result.page));
                const Ui *ui = &rtbbs(&s)->presentation.ui;
                assert(ui->view == UI_FILES && ui->next == 78 &&
                       ui->file_mode == VAULT_LIST_SEARCH);
                assert(!strcmp(ui->file_query, "MiXeD"));
                assert(strstr((char *)output.data, "ASCII 4294967297 Sample @RESET@"));
            } else if (wwiv_active(&s)) {
                mmm_state(&s)->service_next = 32;
                SessionResultView view = {.status = SESSION_RESULT_OK, .page = &result.page};
                wwiv_pds_result(&s, JOB_FILES, &result, view);
                assert(wwiv_state(&s)->file_next == 78 && mmm_view(&s)->service_next == 32);
            } else {
                mmm_file_result(&s, &result, &result.page, 0);
                assert(mmm_view(&s)->service_next == 78);
            }
            assert(strstr((char *)output.data, "321") && strstr((char *)output.data, "Doc.txt"));
            session_dispose(&s);
        }
    }
}

/* RTBBS always shows the final cursor. The shared mail screen only shows a
 * continuation for attachment pages that have more rows. */
static void check_mail_page(Session *s, Memory *output, BoardResult *result, int classic,
                            int files) {
    memset(result, 0, sizeof(*result));
    result->mail_action = files ? 'I' : 'L';
    result->page.kind = files ? OPERATION_PAGE_MAIL_FILES : OPERATION_PAGE_MAIL;
    if (files) {
        MailFilePage *page = &result->page.data.mail_files;
        page->count = 1;
        page->rows[0] = (MailFileInfo){.id = 27, .size = 166, .name = "sample.txt"};
    } else {
        MailPage *page = &result->page.data.mail;
        page->count = page->unread = 1;
        page->next = result->mail_next = 75;
        page->rows[0] =
            (MailSummary){.id = 15, .from = "Alice", .to = "Bob", .title = "Note @RESET@"};
    }
    SessionResultView view = {.status = SESSION_RESULT_OK, .page = &result->page};
    reset(output);
    if (classic) {
        rtbbs(s)->mail_state.mail_pending = 1;
        assert(session_impl_mail_result(s, result, view));
    } else {
        mmm_mail_result(s, result, view);
        assert(mmm_view(s)->service_next == 75);
    }
    const char *body = (const char *)output->data;
    if (files) {
        assert(strstr(body, "sample.txt") && strstr(body, "166"));
        assert((strstr(body, "MAIL FILES 0") != NULL) == classic);
        assert(!strstr(body, "files 0"));
    } else {
        assert(strstr(body, "Alice") && strstr(body, "Bob") && strstr(body, "Note @RESET@"));
        assert(strstr(body, classic ? "75" : "#15 *"));
    }
}

static void mail_page_output(void) {
    static Session s;
    static Memory output;
    static BoardResult result;
    SessionUiConfig full = session_ui_default();
    assert(session_display_configure(&full, "resources/default", NULL));
    const SessionUiAdapter *profiles[] = {session_ui_rtbbs(), session_ui_mmm(), session_ui_mash(),
                                          session_ui_ktbbs()};
    SessionIO io = {&output, text, NULL, NULL};
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        for (int lang = LANGUAGE_JA; lang < LANGUAGE_COUNT; lang++) {
            SessionUiConfig config = session_ui_default();
            int classic = profiles[i] == session_ui_rtbbs();
            assert(session_ui_configure(&config, "FIXED", profiles[i]->name, profiles[i]->name));
            assert(session_init_ui(&s, io, 145, 4, 1, 1, 1, (Language)lang, &config));
            assert(s.ui_binding.active == profiles[i]);
            s.core.user = 2;
            if (classic) {
                rtbbs(&s)->presentation.pager_enabled = 0;
            }
            for (int files = 0; files < 2; files++) {
                check_mail_page(&s, &output, &result, classic, files);
            }
            session_dispose(&s);
        }
    }
}

/* The two prompts differ on empty descriptions. An invalid entry keeps the old text. */
static void filer_upload_prompts(void) {
    static Session session;
    static Memory output;
    session.core.active = 1;
    session.core.user = 1;
    session.core.pending = 1;
    session.connection.io = (SessionIO){&output, text, NULL, NULL};
    session.connection.zmodem_available = 1;
    session.connection.binary_allowed = 1;
    WwivUi *wwiv = calloc(1, sizeof(*wwiv));
    NetCockUi *net = calloc(1, sizeof(*net));
    assert(wwiv && net);
    wwiv->common.screen = FILER_SCREEN;
    net->common.screen = FILER_SCREEN;
    wwiv->common.language = LANGUAGE_EN;
    net->common.language = LANGUAGE_EN;
    static const struct {
        size_t length;
        char last;
        int valid;
    } cases[] = {{0, 0, 1}, {240, 'z', 1}, {241, 'z', 0}, {5, '|', 0}, {5, 127, 0}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        char value[242] = {0};
        size_t n = cases[i].length;
        if (n) {
            memset(value, 'X', n);
            value[n - 1] = cases[i].last;
        }
        session.ui_binding.active = session_ui_wwiv();
        session.ui_binding.state = wwiv;
        wwiv->question = WWIV_NO_QUESTION;
        strcpy(wwiv->upload_text, "old");
        reset(&output);
        wwiv_pds_line(&session, (WwivCommand){"U", value});
        assert(wwiv->question == (cases[i].valid ? WWIV_PROTOCOL : WWIV_NO_QUESTION));
        assert(!strcmp(wwiv->upload_text, cases[i].valid ? value : "old"));

        session.ui_binding.active = session_ui_net_cock();
        session.ui_binding.state = net;
        net->input = NC_VAULT_UPLOAD;
        strcpy(net->upload_description, "old");
        reset(&output);
        net_cock_line(&session, value);
        int accepted = n && cases[i].valid;
        assert(net->input == (accepted ? NC_IDLE : NC_VAULT_UPLOAD));
        assert(!strcmp(net->upload_description, accepted ? value : "old"));
        assert(!session.connection.zmodem_start && session.core.pending);
    }
    session.ui_binding.state = NULL;
    free(net);
    free(wwiv);
}

/* A bare D/P opens a question. Only a prompted Q cancels it. Calendar
 * validity belongs to the worker, so even ten non-date bytes reach the queue. */
static void wwiv_pds_answers(Session *session, WwivUi *ui, Memory *output) {
    static const struct {
        char key;
        const char *value;
        int submits;
    } cases[] = {{'D', "17", 1},         {'D', "4294967296", 0}, {'D', "Q", 0},
                 {'P', "2024-02-29", 1}, {'P', "abcdefghij", 1}, {'P', "short", 0},
                 {'P', "Q", 0}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        char raw[32];
        strcpy(raw, cases[i].value);
        WwivCommand command = {{cases[i].key, 0}, raw};
        for (int prompt = 0; prompt <= 1; prompt++) {
            ui->question = WWIV_NO_QUESTION;
            ui->target_id = 8;
            reset(output);
            if (prompt) {
                command.argument = "";
                wwiv_pds_line(session, command);
                assert(ui->question == (cases[i].key == 'D' ? WWIV_FILE_ID : WWIV_FILE_DATE));
                assert(wwiv_pds_question(session, wwiv_command(raw), raw));
            } else {
                wwiv_pds_line(session, command);
            }
            int download = cases[i].key == 'D' && cases[i].submits;
            assert(ui->question == (download ? WWIV_PROTOCOL : WWIV_NO_QUESTION));
            assert(ui->target_id == (download ? 17u : 8u));
            assert((strstr((char *)output->data, "Request unavailable") != NULL) ==
                   cases[i].submits);
            assert((output->size == 0) == (prompt && !strcmp(raw, "Q")));
            assert(session->core.pending && ui->common.job == JOB_MAIL);
        }
    }
}

/* WWIV selects the protocol before checking XMODEM metadata. Only valid
 * combined arguments reach the busy queue. No transfer may start there. */
static void wwiv_upload_answers(void) {
    static Session session;
    static Memory output;
    session.ui_binding.config = session_ui_default();
    assert(session_display_configure(&session.ui_binding.config, "resources/default", NULL));
    session.core.active = 1;
    session.core.user = 1;
    session.core.pending = 1;
    session.connection.io = (SessionIO){&output, text, NULL, NULL};
    session.connection.zmodem_available = 1;
    session.connection.binary_allowed = 1;
    session.ui_binding.active = session_ui_wwiv();
    WwivUi *ui = calloc(1, sizeof(*ui));
    assert(ui);
    session.ui_binding.state = ui;
    ui->common.screen = FILER_SCREEN;
    ui->common.language = LANGUAGE_EN;
    ui->common.job = JOB_MAIL;
    wwiv_pds_answers(&session, ui, &output);
    ui->target_id = 0;
    ui->file_upload = 1;
    static const struct {
        char key;
        const char *argument;
        size_t description;
        unsigned protocol;
        int submits;
    } cases[] = {
        {'Q', "", 0, PROTOCOL_ZMODEM, 0},
        {'Y', "A|1", 0, PROTOCOL_ZMODEM, 0},
        {'Y', "", 240, PROTOCOL_YMODEM, 1},
        {'X', "A|1", 236, PROTOCOL_XMODEM, 1},
        {'X', "A|1", 237, PROTOCOL_XMODEM, 0},
        {'X', "|1", 0, PROTOCOL_XMODEM, 0},
        {'X', "A|0", 0, PROTOCOL_XMODEM, 0},
        {'X', "A|1|2", 0, PROTOCOL_XMODEM, 0},
        {'X', "A|4294967295", 0, PROTOCOL_XMODEM, 1},
        {'X', "A|4294967296", 0, PROTOCOL_XMODEM, 0},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        char argument[32];
        strcpy(argument, cases[i].argument);
        WwivCommand command = {{cases[i].key, 0}, argument};
        ui->question = WWIV_PROTOCOL;
        memset(ui->upload_text, 'x', cases[i].description);
        ui->upload_text[cases[i].description] = 0;
        session.connection.transfer_protocol = PROTOCOL_ZMODEM;
        reset(&output);
        assert(wwiv_pds_question(&session, command, argument));
        assert((strstr((char *)output.data, "Request unavailable") != NULL) == cases[i].submits);
        assert(ui->question == WWIV_NO_QUESTION && ui->common.job == JOB_MAIL);
        assert(session.connection.transfer_protocol == cases[i].protocol);
        assert(session.core.pending && !session.connection.zmodem_start);
        assert(!strcmp(argument, cases[i].argument));
    }
    session.ui_binding.state = NULL;
    free(ui);
}

/* A parent lookup must not replace a pending path or navigate on rejection. */
static void busy_parent_lookup(void) {
    static Session session;
    static Memory output;
    const SessionUiAdapter *profiles[] = {session_ui_wani_bbs(), session_ui_vs()};
    const char *paths[] = {"", "Tools", "Tools/Docs", "Tools/Docs/Help"};
    session.core.active = session.core.user = session.core.pending = 1;
    session.connection.io = (SessionIO){&output, text, NULL, NULL};
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        const SessionUiAdapter *profile = profiles[i];
        session.ui_binding.active = profile;
        session.ui_binding.state = calloc(1, profile->state_size);
        assert(session.ui_binding.state);
        MmmUi *m = mmm_state(&session);
        m->screen = FILER_SCREEN;
        m->language = LANGUAGE_EN;
        m->job = JOB_MAIL;
        m->file_action = VAULT_CMD_IN;
        m->service_next = 9;
        strcpy(m->requested_path, "previous");
        for (size_t j = 0; j < sizeof(paths) / sizeof(paths[0]); j++) {
            strcpy(m->file_path, paths[j]);
            char line[16];
            strcpy(line, profile == session_ui_vs() ? "." : "cd ..");
            reset(&output);
            profile->line(&session, line, strlen(line));
            assert(strstr((char *)output.data, "Request unavailable"));
            assert(!strcmp(m->file_path, paths[j]) && !strcmp(m->requested_path, "previous"));
            assert(m->file_action == VAULT_CMD_IN && m->service_next == 9);
            assert(m->screen == FILER_SCREEN && session.core.pending && m->job == JOB_MAIL);
        }
        free(session.ui_binding.state);
        session.ui_binding.state = NULL;
    }
}

/** A busy session keeps the last accepted directory and page cursors. */
static void busy_file_pages(void) {
    static Session session;
    static WwivUi ui;
    static Memory output;
    session.core.active = session.core.user = session.core.pending = 1;
    session.connection.io = (SessionIO){&output, text, NULL, NULL};
    session.ui_binding.state = &ui;
    session.ui_binding.active = session_ui_wwiv();
    ui.common.job = JOB_MAIL;
    strcpy(ui.common.requested_path, "old");
    ui.dir_count = 2;
    ui.dir_next = 77;
    ui.dir_base = 9;
    ui.file_next = 33;
    wwiv_pds_line(&session, (WwivCommand){"*", ""});
    assert(ui.dir_count == 2 && ui.dir_next == 77 && ui.dir_base == 9 && !ui.file_next_is_dirs);
    wwiv_pds_line(&session, (WwivCommand){"S", "Keep Case"});
    assert(ui.file_next == 33 && !strcmp(ui.common.file_filter, "Keep Case"));
    ui.file_next_is_dirs = 1;
    wwiv_pds_line(&session, (WwivCommand){"L", ""});
    assert(ui.file_next_is_dirs && ui.file_next == 33);
    int previous = ui.common.file_action;
    mmm_file_enter(&session, "new");
    assert(!strcmp(ui.common.requested_path, "old") && ui.common.file_action == previous);
    assert(ui.common.job == JOB_MAIL && session.core.pending);
}

/** @brief Distinguish a cursor prefix from a complete audit number, including failure outputs. */
static void numeric_arguments(void) {
    const char input[] = "0002147483647 next";
    const char *rest = input;
    uint32_t number = 99;
    assert(session_impl_number_arg(input, &number, &rest));
    assert(number == 2147483647u && rest == input + 13);
    const char *invalid[] = {"", "0", " 1", "+1", "-1", "2147483648", "4294967296", "12345678901"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        number = 99;
        rest = input;
        assert(!session_impl_number_arg(invalid[i], &number, &rest));
        assert(number == 99 && rest == input);
    }

    assert(session_impl_audit_number("0004294967295", &number) && number == UINT32_MAX);
    assert(!session_impl_audit_number("0", &number) && number == UINT32_MAX);
    assert(!session_impl_audit_number("12x", &number) && number == UINT32_MAX);
    assert(!session_impl_audit_number("4294967296", &number) && number == UINT32_MAX);
}

void session_results_test(void);
int session_operations_test(const char *directory, int verify, uint32_t article, uint32_t mail);
int session_disabled_test(const char *directory, const char *feature);
/* Only the common screen is needed to select a frame. Adapter-specific
 * prompts and menu suppression do not participate in this decision. */
static void native_menu_panels(void) {
    static Session session;
    static MmmUi ui;
    session.ui_binding.state = &ui;
    session.ui_binding.active = session_ui_mmm();
    ui.screen = MAIL_SCREEN;
    session.connection.columns = 59;
    assert(mmm_native_panel(&session) == DISPLAY_PANEL_MAIL_COMPACT);
    session.connection.columns = 60;
    assert(mmm_native_panel(&session) == DISPLAY_PANEL_MAIL);
    ui.screen = FILER_SCREEN;
    session.connection.columns = 0;
    assert(mmm_native_panel(&session) == DISPLAY_PANEL_FILES);
    session.connection.columns = 40;
    assert(mmm_native_panel(&session) == DISPLAY_PANEL_FILES_COMPACT);
    session.ui_binding.active = session_ui_ktbbs();
    assert(mmm_native_panel(&session) == DISPLAY_PANEL_KT_FILE);
    ui.screen = TERM_SCREEN;
    assert(mmm_native_panel(&session) == DISPLAY_SCREEN_COUNT);
    session.ui_binding.active = session_ui_big_model();
    assert(mmm_native_panel(&session) == DISPLAY_PANEL_BIG_SETTINGS);
    session.ui_binding.active = session_ui_mash();
    assert(mmm_native_panel(&session) == DISPLAY_SCREEN_COUNT);
    session.ui_binding.active = session_ui_mmm();
    ui.screen = MANAGE_SCREEN;
    assert(mmm_native_panel(&session) == DISPLAY_SCREEN_COUNT);
    ui.screen = (MmmScreen)-1;
    assert(mmm_native_panel(&session) == DISPLAY_SCREEN_COUNT);
}

static void service_prompts(void) {
    const DisplayScreen fallback = DISPLAY_COMMAND_PROMPT;
    assert(mmm_service_prompt(OPEN_SCREEN, fallback) == DISPLAY_READER_PROMPT);
    assert(mmm_service_prompt(MAIL_SCREEN, fallback) == DISPLAY_MAIL_PROMPT);
    assert(mmm_service_prompt(FILER_SCREEN, fallback) == DISPLAY_VAULT_PROMPT);
    assert(mmm_service_prompt(CHAT_SCREEN, fallback) == DISPLAY_CHAT_PROMPT);
    assert(mmm_service_prompt(GAMES_SCREEN, fallback) == DISPLAY_GAME_PROMPT);
    assert(mmm_service_prompt(MANAGE_SCREEN, fallback) == DISPLAY_MANAGE_PROMPT);
    /* These routes differ between VS and NET-COCK. */
    assert(mmm_service_prompt(BOARD_SCREEN, fallback) == fallback);
    assert(mmm_service_prompt(INDEX_SCREEN, DISPLAY_MAIN_PROMPT) == DISPLAY_MAIN_PROMPT);
    assert(mmm_service_prompt(NEW_SCREEN, fallback) == fallback);
    assert(mmm_service_prompt((MmmScreen)-1, fallback) == fallback);
}

/* A busy queue records an attempted submission without starting a worker.
 * An invalid length leaves the form intact. Only cancellation or submitting
 * an account request discards it, never a board unlock request. */
static void password_prompt_routes(void) {
    static Session s;
    static Memory output;
    static MmmUi ui;
    s.core.active = s.core.pending = 1;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.ui_binding.state = &ui;
    s.ui_binding.active = session_ui_mmm();
    ui.language = LANGUAGE_EN;
    ui.job = JOB_MAIL;
    const char operations[] = {'a', 'g', '('};
    const struct {
        size_t bytes;
        int cancel;
        int valid;
    } cases[] = {{0, 0, 0}, {7, 0, 0}, {8, 0, 1}, {128, 0, 1}, {129, 0, 0}, {7, 1, 0}};
    for (size_t i = 0; i < sizeof(operations); i++) {
        int board = operations[i] == '(';
        s.core.user = board;
        ui.auth_op = board ? 'a' : operations[i];
        for (size_t j = 0; j < sizeof(cases) / sizeof(cases[0]); j++) {
            char value[130];
            size_t n = cases[j].bytes;
            memset(value, 'z', n);
            value[n] = 0;
            int cancel = cases[j].cancel;
            if (cancel) {
                strcpy(value, "/CANCEL");
            }
            ui.input = board ? INPUT_BOARD_PASSWORD : INPUT_PASSWORD;
            strcpy(ui.application.body, "HANDLE|test\n");
            reset(&output);
            s.ui_binding.active->line(&s, value, n);
            const char *reply = (const char *)output.data;
            int valid = cases[j].valid;
            assert((strstr(reply, "Request unavailable") != NULL) == valid);
            assert((strstr(reply, "Password must be") != NULL) == (!valid && !cancel));
            assert(!strstr(reply, "zzzzzzz") && !strstr(reply, "HANDLE|"));
            assert((!*ui.application.body) == (cancel || (!board && valid)));
            assert(ui.input == INPUT_NONE && ui.job == JOB_MAIL && s.core.pending);
        }
    }
}

/* Exercise the real adapter input paths without submitting an account change. */
static void password_cancel(Session *s, void (*input)(Session *, char *), char *old_value,
                            char *new_value) {
    char old_line[129], new_line[129], cancel[] = "/CANCEL";
    const char empty[129] = {0};
    memset(old_line, 'a', 128);
    memset(new_line, 'b', 128);
    old_line[128] = new_line[128] = 0;
    input(s, old_line);
    assert(!memcmp(old_line, empty, sizeof(old_line)));
    assert(strlen(old_value) == 128 && !new_value[0]);
    input(s, new_line);
    assert(!memcmp(new_line, empty, sizeof(new_line)));
    assert(strlen(new_value) == 128 && strcmp(old_value, new_value));
    input(s, cancel);
    assert(!memcmp(cancel, empty, sizeof(cancel)));
    assert(!memcmp(old_value, empty, sizeof(old_line)));
    assert(!memcmp(new_value, empty, sizeof(new_line)));
    assert(!s->core.pending);
}

/* A secret line reaches the selected dialect and restores its prompt. */
static void password_via_adapter(Session *s, char *line) {
    const SessionUiAdapter *adapter = s->ui_binding.active;
    Memory *output = s->connection.io.context;
    reset(output);
    assert(adapter->snapshot(s).secret);
    adapter->line(s, line, strlen(line));
    assert(output->size && !strstr((char *)output->data, "aaaaaaaa") &&
           !strstr((char *)output->data, "bbbbbbbb"));
}

/* A failed confirmation and an unchanged replacement end the dialog locally. */
static void password_rejected(Session *s, const MmmPasswordChange *change, int repeat) {
    char old[] = "aaaaaaaa", replacement[] = "bbbbbbbb", rejected[] = "aaaaaaaa";
    const MmmPasswordChange empty = {0};
    const char cleared[sizeof(old)] = {0};
    password_via_adapter(s, old);
    assert(!memcmp(old, cleared, sizeof(old)));
    if (repeat) {
        password_via_adapter(s, replacement);
        assert(!memcmp(replacement, cleared, sizeof(replacement)));
    }
    password_via_adapter(s, rejected);
    assert(!memcmp(rejected, cleared, sizeof(rejected)));
    assert(!memcmp(change, &empty, sizeof(empty)));
    assert(!s->core.pending && !s->ui_binding.active->snapshot(s).secret);
}

/* Exercise the private prompts routed through each adapter's line callback. */
static void password_private_prompts(void) {
    static Session s;
    static Memory output;
    s.core.active = s.core.user = 1;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};

    BigModelUi *big = calloc(1, sizeof(*big));
    assert(big);
    s.ui_binding.active = session_ui_big_model();
    s.ui_binding.state = big;
    for (int repeat = 0; repeat <= 1; repeat++) {
        big->input = BIG_MODEL_OLD_PASSWORD;
        password_rejected(&s, &big->change, repeat);
        assert(big->input == BIG_MODEL_READY);
    }
    big->input = BIG_MODEL_OLD_PASSWORD;
    password_cancel(&s, password_via_adapter, big->change.old_password, big->change.new_password);
    assert(big->input == BIG_MODEL_READY && !s.ui_binding.active->snapshot(&s).secret);
    s.ui_binding.state = NULL;
    free(big);

    WaniUi *wani = calloc(1, sizeof(*wani));
    assert(wani);
    s.ui_binding.active = session_ui_wani_bbs();
    s.ui_binding.state = wani;
    for (int repeat = 0; repeat <= 1; repeat++) {
        wani->password_step = 1;
        password_rejected(&s, &wani->change, repeat);
        assert(wani->password_step == 0);
    }
    wani->password_step = 1;
    password_cancel(&s, password_via_adapter, wani->change.old_password, wani->change.new_password);
    assert(!wani->password_step && !s.ui_binding.active->snapshot(&s).secret);
    s.ui_binding.state = NULL;
    free(wani);

    NetCockUi *net = calloc(1, sizeof(*net));
    assert(net);
    s.ui_binding.active = session_ui_net_cock();
    s.ui_binding.state = net;
    for (int repeat = 0; repeat <= 1; repeat++) {
        net->input = NC_PASSWORD_OLD;
        password_rejected(&s, &net->change, repeat);
        assert(net->input == NC_IDLE);
    }
    net->input = NC_PASSWORD_OLD;
    password_cancel(&s, password_via_adapter, net->change.old_password, net->change.new_password);
    assert(net->input == NC_IDLE && !s.ui_binding.active->snapshot(&s).secret);
    s.ui_binding.state = NULL;
    free(net);
}

static void password_cancellation(void) {
    static Session s;
    WwivUi *w = calloc(1, sizeof(*w));
    assert(w);
    s.ui_binding.state = w;
    w->password = 'o';
    password_cancel(&s, wwiv_password, w->change.old_password, w->change.new_password);
    assert(!w->password);
    static Memory output;
    s.core.active = s.core.user = 1;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.ui_binding.active = session_ui_wwiv();
    for (int repeat = 0; repeat <= 1; repeat++) {
        w->password = 'o';
        password_rejected(&s, &w->change, repeat);
        assert(w->password == 0);
    }
    w->password = 'o';
    password_cancel(&s, password_via_adapter, w->change.old_password, w->change.new_password);
    assert(!w->password && !s.ui_binding.active->snapshot(&s).secret);
    s.ui_binding.active = NULL;
    s.ui_binding.state = NULL;
    free(w);

    ErikaUi *e = calloc(1, sizeof(*e));
    assert(e);
    s.ui_binding.state = e;
    e->prompt = ERIKA_PASS_OLD;
    password_cancel(&s, erika_password, e->change.old_password, e->change.new_password);
    assert(e->prompt == ERIKA_IDLE);
    s.ui_binding.active = session_ui_erika_k();
    for (int repeat = 0; repeat <= 1; repeat++) {
        e->prompt = ERIKA_PASS_OLD;
        password_rejected(&s, &e->change, repeat);
        assert(e->prompt == ERIKA_IDLE);
    }
    e->prompt = ERIKA_PASS_OLD;
    password_cancel(&s, password_via_adapter, e->change.old_password, e->change.new_password);
    assert(e->prompt == ERIKA_IDLE && !s.ui_binding.active->snapshot(&s).secret);
    s.ui_binding.active = NULL;
    s.ui_binding.state = NULL;
    free(e);
}

static void adapter_logout_reset(void) {
    static Session s;
    const SessionUiAdapter *adapters[] = {session_ui_wani_bbs(), session_ui_net_cock(),
                                          session_ui_vs()};
    for (size_t i = 0; i < sizeof(adapters) / sizeof(adapters[0]); i++) {
        const SessionUiAdapter *adapter = adapters[i];
        size_t size = adapter->state_size;
        assert(size > sizeof(MmmUi));
        unsigned char *state = malloc(size);
        assert(state);
        memset(state, 0x55, size);
        s.ui_binding.active = adapter;
        s.ui_binding.state = state;
        mmm_state(&s)->language = LANGUAGE_EN;
        adapter->cleanup(&s, SESSION_UI_LOGOUT, 0);
        assert(mmm_view(&s)->language == LANGUAGE_EN);
        mmm_state(&s)->language = (Language)0;
        for (size_t j = 0; j < size; j++) {
            assert(!state[j]);
        }
        s.ui_binding.state = NULL;
        free(state);
    }
}

/** RTBBS checks the login spelling before requesting a password. */
static void account_name_prompts(void) {
    static Session s;
    static Memory output;
    SessionIO io = {&output, text, NULL, NULL};
    const struct {
        const char *name;
        int accepted;
    } cases[] = {
        {"a", 1},
        {"0123456789abcdefghij_klmnopqr-st", 1},
        {"0123456789abcdefghij_klmnopqr-st0", 0},
        {"Upper", 0},
        {"a.b", 0},
        {"a b", 0},
        {"a/b", 0},
        {"a:", 0},
        {"a@", 0},
        {"a[", 0},
    };
    const char *verbs[] = {"LOGIN", "REGISTER"};
    for (unsigned v = 0; v < 2; v++) {
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            char line[64];
            snprintf(line, sizeof(line), "%s %s", verbs[v], cases[i].name);
            reset(&output);
            session_init(&s, io, 55, 0, 1, 1, 0, LANGUAGE_EN);
            reset(&output);
            assert(session_impl_account_command(&s, line));
            if (cases[i].accepted) {
                assert(rtbbs(&s)->auth.password_mode == (v ? 'g' : 'a'));
                assert(!strcmp(rtbbs(&s)->auth.login, cases[i].name));
                assert(!strcmp((char *)output.data, "PASSWORD\r\n"));
            } else {
                assert(!rtbbs(&s)->auth.password_mode && !rtbbs(&s)->auth.login[0]);
                assert(!strcmp((char *)output.data, "ERR username\r\n"));
            }
            assert(!s.core.user && !s.core.pending);
            session_dispose(&s);
        }
    }
}

/* Profile fields must be validated at the same step in each application.
 * Cancel aliases and confirmation keys are still terminal conventions. */
static void registration_answers(void) {
    static Session s;
    static Memory output;
    SessionIO io = {&output, text, NULL, NULL};
    const char *profiles[] = {"rtbbs", "mmm", "mash"};
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        SessionUiConfig cfg = session_ui_default();
        assert(session_ui_configure(&cfg, "FIXED", profiles[i], profiles[i]));
        reset(&output);
        assert(session_init_ui(&s, io, 55, 0, 1, 1, 1, LANGUAGE_EN, &cfg));
        ApplicationForm *form = i ? &mmm_state(&s)->application : &rtbbs(&s)->auth.application;
        application_form_begin(form);
        assert(session_line(&s, "Y", 1, 10));
        assert(session_line(&s, "E", 1, 11));
        assert(session_line(&s, "", 0, 12));
        assert(session_line(&s, "", 0, 13));
        assert(!strcmp(application_form_field(form), "BIRTHDAY"));
        assert(session_line(&s, "2001-02-29", 10, 14));
        assert(form->step == 5 && !strstr(form->body, "2001"));
        assert(session_line(&s, "2000-02-29", 10, 15));
        assert(session_line(&s, "", 0, 16));
        assert(!strcmp(application_form_field(form), "HANDLE"));
        char handle[82];
        memset(handle, 'a', sizeof(handle) - 1);
        handle[81] = 0;
        assert(session_line(&s, handle, 81, 17) && form->step == 7);
        handle[80] = 0;
        assert(session_line(&s, handle, 80, 18) && form->step == 8);
        assert(strstr(form->body, "REALNAME|Y\nKANA|E\n") && strstr(form->body, "2000-02-29"));
        assert(session_line(&s, "/CANCEL", 7, 19));
        assert(!form->step && !*form->body && !s.core.pending);
        /* RTBBS folds command case. MMM and MASH keep mixed and lower case as field data. */
        application_form_begin(form);
        assert(session_line(&s, "/Cancel", 7, 20));
        if (!i) {
            assert(!form->step && !*form->body);
            application_form_begin(form);
        } else {
            assert(form->step == 2 && !strcmp(form->body, "REALNAME|/Cancel\n"));
        }
        assert(session_line(&s, "/cancel", 7, 21));
        if (!i) {
            assert(!form->step && !*form->body);
            application_form_begin(form);
        } else {
            assert(form->step == 3 && strstr(form->body, "KANA|/cancel\n"));
        }
        for (int j = form->step; j <= (int)APPLICATION_FORM_FIELDS; j++) {
            assert(session_line(&s, "", 0, 22));
        }
        assert(session_line(&s, "yes", 3, 23));
        assert(form->step == (int)APPLICATION_FORM_FIELDS + 1 && !session_secret(&s));
        assert(session_line(&s, "e", 1, 24));
        assert(form->step == 1 && !*form->body);
        for (unsigned j = 0; j < APPLICATION_FORM_FIELDS; j++) {
            assert(session_line(&s, "", 0, 25));
        }
        assert(session_line(&s, "y", 1, 26));
        assert(!form->step && session_secret(&s) && !s.core.pending);
        session_dispose(&s);
    }
}

/* A guest choice only affects this connection. Both command families
 * must respect policy, including when the requested UI is already active. */
static void guest_ui_commands(void) {
    static Session s;
    static Memory output;
    SessionIO io = {&output, text, NULL, NULL};
    const char *profiles[] = {"rtbbs", "mmm", "mash"};
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        for (int members_only = 0; members_only <= 1; members_only++) {
            SessionUiConfig cfg = session_ui_default();
            const char *policy = members_only ? "MEMBERS" : "ALL";
            assert(session_ui_configure(&cfg, policy, profiles[i], "rtbbs,mmm,mash"));
            reset(&output);
            assert(session_init_ui(&s, io, 55, 0, 1, 1, 1, LANGUAGE_EN, &cfg));
            assert(session_line(&s, "UI CANCEL", 9, 10));
            assert(!s.ui_binding.explicit_choice);
            assert(session_line(&s, "UI RESET", 8, 11));
            assert(!strcmp(session_ui_name(&s), profiles[i]));
            assert(s.ui_binding.explicit_choice == !members_only);
            assert(session_line(&s, "UI 2", 4, 12));
            assert(!strcmp(session_ui_name(&s), members_only ? profiles[i] : "mmm"));
            assert(session_line(&s, "UI RESET", 8, 13));
            assert(!strcmp(session_ui_name(&s), profiles[i]));
            assert(!s.core.user && !s.core.pending && !s.ui_binding.preferred[0]);
            session_dispose(&s);
        }
    }
}

static void adapter_switch_readiness(void) {
    static Session s;
    WwivUi *w = calloc(1, sizeof(*w));
    assert(w);
    s.ui_binding.active = session_ui_wwiv();
    s.ui_binding.state = w;
    w->common.screen = MAIN_SCREEN;
    assert(s.ui_binding.active->can_leave(&s));
    w->question = WWIV_FILE_ID;
    assert(!s.ui_binding.active->can_leave(&s));
    w->question = WWIV_NO_QUESTION;
    w->common.screen = MAIL_SCREEN;
    assert(!s.ui_binding.active->can_leave(&s));
    w->common.screen = MAIN_SCREEN;
    w->common.application.step = 1;
    assert(!s.ui_binding.active->can_leave(&s));
    s.ui_binding.state = NULL;
    free(w);

    ErikaUi *e = calloc(1, sizeof(*e));
    assert(e);
    s.ui_binding.active = session_ui_erika_k();
    s.ui_binding.state = e;
    e->shared.screen = MAIN_SCREEN;
    e->restore_settings = 1;
    assert(!s.ui_binding.active->can_leave(&s));
    e->restore_settings = 0;
    e->advance = 1;
    assert(!s.ui_binding.active->can_leave(&s));
    e->advance = 0;
    assert(s.ui_binding.active->can_leave(&s));
    s.ui_binding.state = NULL;
    free(e);
}

/** Rendering a service menu must not submit a request or move to another screen. */
static void expect_service_menu(Session *s, Memory *output, MmmScreen screen, const char *label) {
    reset(output);
    mmm_state(s)->screen = screen;
    mmm_menu(s, 1);
    assert(strstr((const char *)output->data, label));
    assert(mmm_view(s)->screen == screen && !s->core.pending);
}

/* The report renderer splits long lines into 4096-byte template inputs.
 * A split preserves the character and adds no break of its own. */
static void report_boundaries(Session *s, Memory *output) {
    reset(output);
    s->connection.columns = 0;
    mmm_manage_result(s, "\r\nFirst\rSecond\n\rLast");
    assert(!strcmp((char *)output->data, "\r\nFirst\r\nSecond\r\n\r\nLast"));
    reset(output);
    mmm_manage_result(s, "last\r");
    assert(!strcmp((char *)output->data, "last\r\n"));
    reset(output);
    mmm_manage_result(s, "");
    assert(!output->size);
    char report[4200];
    for (size_t start = 4093; start <= 4096; start++) {
        memset(report, 'a', start);
        strcpy(report + start, "𠮷\r\n\r\nend");
        reset(output);
        s->connection.columns = 0;
        mmm_manage_result(s, report);
        assert(output->size == strlen(report));
        assert(!memcmp(output->data, report, output->size));
        s->connection.columns = 80;
        reset(output);
        mmm_manage_result(s, report);
        /* The stock renderer inserts CRLF after 79 cells. */
        size_t wraps = start / 79;
        assert(output->size == strlen(report) + wraps * 2);
        for (size_t i = 0; i < wraps; i++) {
            assert(!memcmp(output->data + 81 * i, report, 79));
            assert(!memcmp(output->data + 81 * i + 79, "\r\n", 2));
        }
        assert(!strcmp((char *)output->data + 81 * wraps, report + 79 * wraps));
        assert(!s->core.pending && mmm_view(s)->screen == MANAGE_SCREEN);
    }
}

/* Run last because this installs the stock catalog for the rest of the process. */
static void service_menu_routes(void) {
    static Session s;
    static Memory output;
    const struct {
        const SessionUiAdapter *ui;
        const char *files;
    } cases[] = {
        {session_ui_mmm(), "MMM / File library"},
        {session_ui_mash(), "MASH | File library"},
        {session_ui_ktbbs(), "KTBBS | Files"},
        {session_ui_big_model(), "BIG-Model | Program library"},
        {session_ui_net_cock(), "NET-COCK | Program board"},
        {session_ui_vs(), "VS | File board"},
        {session_ui_wwiv(), "[PDS]"},
    };
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = 1;
    s.core.board = 7;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        s.ui_binding.active = cases[i].ui;
        s.ui_binding.state = calloc(1, cases[i].ui->state_size);
        assert(s.ui_binding.state);
        mmm_state(&s)->language = LANGUAGE_EN;
        s.core.admin = s.core.sigop = 0;
        expect_service_menu(&s, &output, FILER_SCREEN, cases[i].files);
        expect_service_menu(&s, &output, TALK_SCREEN, "Line conference");
        expect_service_menu(&s, &output, MANAGE_SCREEN, "Invalid command");
        s.core.sigop = 1;
        expect_service_menu(&s, &output, MANAGE_SCREEN, "info [BOARD]");
        s.core.sigop = 0;
        s.core.admin = 1;
        expect_service_menu(&s, &output, MANAGE_SCREEN, "info [BOARD]");
        report_boundaries(&s, &output);
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
    puts("PASS: service menus retain file dialects and distinguish member and staff access");
}

/** Only a directory result commits the requested path. Text uses its own cursor. */
static void filer_result_cursors(void) {
    static Session s;
    static Memory output;
    static MmmUi ui;
    static OperationResult result;
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = 1;
    s.ui_binding.active = session_ui_mmm();
    s.ui_binding.state = &ui;
    ui.language = LANGUAGE_EN;
    ui.screen = FILER_SCREEN;
    strcpy(ui.file_path, "old");
    strcpy(ui.requested_path, "next");
    ui.service_next = 21;
    result.feedback.page_next = 88;
    result.feedback.changed_file_action = VAULT_CMD_DELETE;
    mmm_file_result(&s, &result, NULL, 0);
    assert(ui.service_next == 21 && output.size && !strstr((char *)output.data, "FILE DELETED"));
    reset(&output);
    result.feedback.page_found = 1;
    result.feedback.changed_file_id = 39;
    mmm_file_result(&s, &result, NULL, 0);
    assert(ui.service_next == 88 && strstr((char *)output.data, "FILE DELETED 39"));

    reset(&output);
    OperationPage *page = &result.page;
    page->kind = OPERATION_PAGE_FILE_TEXT;
    OperationFileText *file = &page->data.file_text;
    file->next = 854;
    file->size = sizeof(file->text) + 1;
    mmm_file_result(&s, &result, page, 0);
    assert(!output.size && ui.service_next == 88);
    file->size = sizeof(file->text);
    memset(file->text, 'x', file->size);
    mmm_file_result(&s, &result, page, 0);
    assert(ui.service_next == 854 && output.size == file->size + 2);
    assert(!memcmp(output.data, file->text, file->size));
    assert(!memcmp(output.data + file->size, "\r\n", 2));
    assert(!strcmp(ui.file_path, "old"));

    reset(&output);
    memset(page, 0, sizeof(*page));
    page->kind = OPERATION_PAGE_FILE_CHILDREN;
    page->data.file_children.next = 56;
    mmm_file_result(&s, &result, page, 0);
    assert(ui.service_next == 56 && !strcmp(ui.file_path, "next"));
    assert(strstr((char *)output.data, "[next]"));

    /* Only an explicit selection consumes the detail as a batch result.
     * A repeated selection refreshes the size without losing the receipt. */
    reset(&output);
    memset(page, 0, sizeof(*page));
    page->kind = OPERATION_PAGE_FILE_DETAIL;
    VaultEntry *entry = &page->data.file_detail.entry;
    entry->id = 42;
    entry->size = 12;
    strcpy(entry->name, "notes.txt");
    mmm_file_result(&s, &result, page, 0);
    assert(!ui.files.count && strstr((char *)output.data, "notes.txt"));
    mmm_file_result(&s, &result, page, 1);
    assert(ui.files.count == 1 && ui.files.ids[0] == 42 && ui.files.sizes[0] == 12);
    batch_downloaded(&ui.files, 42);
    entry->size = UINT32_MAX;
    mmm_file_result(&s, &result, page, 1);
    assert(ui.files.count == 1 && ui.files.sizes[0] == UINT32_MAX && ui.files.done[0]);
    assert(ui.service_next == 56 && !strcmp(ui.file_path, "next"));
}

static void wwiv_directory_page(Session *s, BoardResult *result) {
    static WwivUi ui;
    s->ui_binding.active = session_ui_wwiv();
    s->ui_binding.state = &ui;
    ui.common.language = LANGUAGE_EN;
    memset(result, 0, sizeof(*result));
    result->page.kind = OPERATION_PAGE_FILE_BOARDS;
    VaultQueryBoards *boards = &result->page.data.file_boards;
    boards->count = sizeof(boards->rows) / sizeof(boards->rows[0]);
    assert(boards->count == 8);
    boards->next = 42;
    for (unsigned i = 1; i < boards->count; i++) {
        snprintf(boards->rows[i].name, sizeof(boards->rows[i].name), "group%u", i + 1);
    }
    VaultBoard *last = &boards->rows[7];
    memset(last->name, 'p', 48);
    last->name[48] = 0;
    memset(last->display, 'L', 80);
    last->display[80] = 0;
    wwiv_pds_result(s, JOB_FILES, result, (SessionResultView){.page = &result->page});
    assert(ui.dir_count == 8 && ui.dir_next == 42);
    assert(!*ui.dirs[0] && !strcmp(ui.labels[0], "/"));
    assert(!strcmp(ui.labels[1], "group2"));
    assert(!strcmp(ui.dirs[7], last->name) && !strcmp(ui.labels[7], last->display));
    s->ui_binding.state = NULL;
}

/** Exercise a whole directory page, including the last numbered choice. */
static void directory_pages(void) {
    static Session s;
    static Memory output;
    static BoardResult result;
    result.page.kind = OPERATION_PAGE_FILE_CHILDREN;
    result.feedback.file_children = 1;
    VaultQueryChildren *page = &result.page.data.file_children;
    page->count = sizeof(page->rows) / sizeof(page->rows[0]);
    for (unsigned i = 0; i < page->count; i++) {
        snprintf(page->rows[i].name, sizeof(page->rows[i].name), "group%u", i + 1);
        strcpy(page->rows[i].display, "Guide");
    }
    const SessionUiAdapter *profiles[] = {session_ui_rtbbs(), session_ui_mmm(), session_ui_ktbbs()};
    s.ui_binding.config = session_ui_default();
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = 1;
    const char *shown = (const char *)output.data;
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        reset(&output);
        s.ui_binding.active = profiles[i];
        s.ui_binding.state = calloc(1, profiles[i]->state_size);
        assert(s.ui_binding.state);
        if (profiles[i] == session_ui_rtbbs()) {
            rtbbs(&s)->presentation.ui.enabled = 1;
            assert(session_impl_vault_children_result(&s, &result, 1));
            assert(strstr(shown, "CHILD 15 group15|Guide"));
            assert(strstr(shown, "END CHILDREN NEXT 0"));
        } else {
            MmmUi *m = mmm_state(&s);
            m->language = LANGUAGE_EN;
            m->screen = FILER_SCREEN;
            page->next = 93;
            mmm_file_result(&s, &result, &result.page, 0);
            assert(strstr(shown, "[/]") && m->service_next == 93);
            if (ktbbs_active(&s)) {
                const KtbbsUi *k = s.ui_binding.state;
                assert(k->file_board_count == 15 && !strcmp(k->file_boards[14], "group15"));
                assert(strstr(shown, "15  group15  Guide"));
                memset(page->rows[14].name, 'p', 48);
                page->rows[14].name[48] = 0;
                ktbbs_remember_file_children(&s, page);
                assert(k->file_board_count == 15 &&
                       !strcmp(k->file_boards[14], page->rows[14].name));
                page->count++;
                ktbbs_remember_file_children(&s, page);
                assert(!k->file_board_count);
                assert(!session_display_emit_vault_children(&s, page, (DisplayListView){0}, 1));
                page->count--;
            } else {
                assert(strstr(shown, "\r\ngroup15  Guide"));
            }
        }
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
    reset(&output);
    wwiv_directory_page(&s, &result);
}

/* Slash commands apply only during composition. In a replacement prompt
 * the next line is literal, and // has a separate confirmation alphabet. */
static void vs_edit_prompts(void) {
    static Session s;
    static Memory output;
    static VsUi ui;
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = 1;
    s.ui_binding.active = session_ui_vs();
    s.ui_binding.state = &ui;
    MmmUi *m = &ui.common;
    m->language = LANGUAGE_EN;
    ui.posting = 1;
    m->input = INPUT_TITLE;
    assert(!vs_editor(&s, (char[]){"/CAN"}));
    assert(ui.posting && m->input == INPUT_TITLE);
    m->input = INPUT_BODY;
    strcpy(m->body, "first\r\nsecond\r\n");
    assert(!vs_editor(&s, (char[]){" /CAN"}));
    assert(vs_editor(&s, (char[]){"/h"}));
    assert(vs_editor(&s, (char[]){"/unknown"}));
    assert(m->input == INPUT_BODY && ui.posting);
    assert(vs_editor(&s, (char[]){"/title Ignore:MiXeD:Case"}));
    assert(!strcmp(m->title, "MiXeD:Case") && m->input == INPUT_EDITOR);
    assert(!vs_editor(&s, (char[]){"Q"}) && ui.posting);
    assert(!vs_editor(&s, (char[]){"q"}) && !ui.posting);
    ui.posting = 1;
    assert(vs_editor(&s, (char[]){"/O:1"}));
    assert(ui.input == VS_EDITOR_REPLACE && ui.edit_line == 1);
    reset(&output);
    assert(vs_editor(&s, (char[]){"two\nlines"}));
    assert(ui.input == VS_IDLE && m->input == INPUT_EDITOR && ui.posting);
    assert(!strcmp(m->body, "first\r\nsecond\r\n"));
    assert(strstr((char *)output.data, "Invalid command"));
    assert(vs_editor(&s, (char[]){"/O:3"}));
    assert(ui.input == VS_IDLE);
    assert(vs_editor(&s, (char[]){"/o 2"}));
    assert(ui.input == VS_EDITOR_REPLACE && ui.edit_line == 2);
    assert(vs_editor(&s, (char[]){"/CAN"}));
    assert(ui.input == VS_IDLE && !strcmp(m->body, "first\r\n/CAN\r\n"));
    assert(vs_editor(&s, (char[]){"/D:1"}));
    assert(!strcmp(m->body, "/CAN\r\n") && m->insert_at == 1);
    assert(vs_editor(&s, (char[]){"/I:2"}));
    assert(m->input == INPUT_BODY && m->insert_at == 2);
    assert(vs_editor(&s, (char[]){"//"}));
    assert(ui.input == VS_EDITOR_MENU && m->input == INPUT_EDITOR);
    assert(vs_editor(&s, (char[]){"/ABT"}));
    assert(vs_editor(&s, (char[]){" "}));
    assert(ui.input == VS_EDITOR_MENU && ui.posting);
    reset(&output);
    assert(vs_editor(&s, (char[]){"l"}));
    assert(ui.input == VS_EDITOR_MENU && strstr((char *)output.data, "/CAN\r\n"));
    assert(vs_editor(&s, (char[]){"a"}));
    assert(ui.input == VS_IDLE && m->input == INPUT_BODY && ui.posting);
    assert(vs_editor(&s, (char[]){"/new"}));
    assert(!*m->body && m->insert_at == 1);
    reset(&output);
    assert(vs_editor(&s, (char[]){"/LN"}));
    assert(!output.size && m->input == INPUT_EDITOR && ui.input == VS_IDLE);
    assert(vs_editor(&s, (char[]){"/I:1"}));
    assert(m->input == INPUT_BODY && m->insert_at == 1);
    assert(vs_editor(&s, (char[]){"/L"}));
    assert(!output.size && m->input == INPUT_BODY);
    assert(vs_editor(&s, (char[]){"//"}));
    assert(vs_editor(&s, (char[]){"N"}));
    assert(ui.input == VS_IDLE && !ui.posting && m->input == INPUT_NONE);
    puts("PASS: VS literal replacement, slash commands and confirmation menu");
}

static void draft_list_output(void) {
    static Session s;
    static Memory output;
    static SessionRtbbsState rt;
    static VsUi ui;
    const char body[] = "first\r\nsecond\r\n";
    const char numbered[] = "1 first\r\n2 second\r\n";
    s.ui_binding.config = session_ui_default();
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.core.active = s.core.user = 1;
    s.ui_binding.active = session_ui_rtbbs();
    s.ui_binding.state = &rt;
    SessionEditor *editor = &rt.editor;
    editor->editing = editor->editor_numbers = editor->editor_line = 1;
    editor->editor_input = RT_EDITOR_IDLE;
    strcpy(editor->draft.body, body);
    editor->undo_available = 1;
    strcpy(editor->undo_body, "saved\r\n");
    assert(session_impl_editor_count(&s) == 2 && editor->undo_available);
    assert(!strcmp(editor->undo_body, "saved\r\n"));
    memset(editor->draft.title, 'X', sizeof(editor->draft.title));
    assert(!session_impl_editor_count(&s));
    editor->draft.title[0] = 0;
    session_impl_undo_clear(&s);
    char list[] = "L";
    assert(session_impl_editor_input(&s, list));
    assert(!strcmp((char *)output.data, numbered));
    assert(!strcmp(editor->draft.body, body) && !editor->undo_available);

    s.ui_binding.active = session_ui_vs();
    s.ui_binding.state = &ui;
    MmmUi *m = &ui.common;
    m->input = INPUT_BODY;
    strcpy(m->body, body);
    reset(&output);
    char plain[] = "/L";
    assert(vs_editor(&s, plain));
    assert(!strcmp((char *)output.data, body) && m->input == INPUT_BODY);
    reset(&output);
    char numbers[] = "/LN";
    assert(vs_editor(&s, numbers));
    assert(!strcmp((char *)output.data, numbered) && m->input == INPUT_BODY);
    reset(&output);
    m->input = INPUT_EDITOR;
    char last[] = "l2";
    mmm_ui_editor(&s, last);
    assert(!strcmp((char *)output.data, "2 second\r\n"));
    assert(!m->undo && !strcmp(m->body, body) && s.core.active);
    output.fail = 1;
    mmm_ui_editor(&s, last);
    assert(!s.core.active && !m->undo && !strcmp(m->body, body));
}

static void shared_editor_commands(void) {
    static Session s;
    static Memory output;
    static MmmUi ui;
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.ui_binding.state = &ui;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = 1;
    ui.language = LANGUAGE_EN;
    const char body[] = "one\r\ntwo\r\none\r\n";
    for (int mash = 0; mash <= 1; mash++) {
        s.ui_binding.active = mash ? session_ui_mash() : session_ui_mmm();
        ui.input = INPUT_EDITOR;
        strcpy(ui.body, body);
        ui.insert_at = 1;
        ui.numbered = 1;
        reset(&output);
        mmm_ui_editor(&s, (char[]){"i 2x"});
        assert(ui.input == INPUT_EDITOR && ui.insert_at == 2 && ui.numbered && output.size);
        mmm_ui_editor(&s, (char[]){"i5"});
        assert(ui.input == INPUT_EDITOR && ui.insert_at == 5);
        mmm_ui_editor(&s, (char[]){"i4294967296"});
        assert(ui.input == INPUT_EDITOR && ui.insert_at == 5);
        mmm_ui_editor(&s, (char[]){"d1 extra"});
        mmm_ui_editor(&s, (char[]){"r 1 one"});
        mmm_ui_editor(&s, (char[]){"l!2"});
        assert(!strcmp(ui.body, body) && !ui.undo && ui.input == INPUT_EDITOR);
        reset(&output);
        mmm_ui_editor(&s, (char[]){"p2,$"});
        assert(!strcmp((char *)output.data, "two\r\none\r\n"));
        mmm_ui_editor(&s, (char[]){"r!2 one  Two Words"});
        assert(!strcmp(ui.body, " Two Words\r\ntwo\r\n Two Words\r\n"));
        assert(ui.undo && !strcmp(ui.undo_body, body));
        mmm_ui_editor(&s, (char[]){"d!2"});
        assert(!strcmp(ui.body, "two\r\n"));
        mmm_ui_editor(&s, (char[]){"i\t1"});
        assert(ui.input == INPUT_BODY && !ui.numbered && ui.insert_at == 1);
        ui.input = INPUT_EDITOR;
        mmm_ui_editor(&s, (char[]){"a"});
        assert(ui.input == INPUT_BODY && ui.numbered && ui.insert_at == 2);
        ui.input = INPUT_EDITOR;
        mmm_ui_editor(&s, (char[]){"u"});
        assert(ui.input == INPUT_BODY && !ui.numbered && ui.insert_at == 2);
        assert(s.core.active);
        mmm_clear_composition(&ui);
    }
}

/** A quiet BBS still answers help. PDS and pending questions override its location. */
static void wwiv_screen_priority(void) {
    static Session s;
    static WwivUi ui;
    static Memory output;
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.ui_binding.active = session_ui_wwiv();
    s.ui_binding.state = &ui;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 40;
    s.core.active = s.core.user = 1;
    s.core.board = 27;
    ui.common.language = LANGUAGE_EN;
    ui.common.screen = MAIN_SCREEN;
    ui.quiet = 1;
    strcpy(ui.common.board_title, "Board");
    wwiv_menu(&s, 0);
    assert(!output.size);
    wwiv_help(&s, "");
    assert(strstr((char *)output.data, "[BBS]"));
    reset(&output);
    assert(wwiv_prompt(&s) && !strcmp((char *)output.data, "[27][Board]: "));
    ui.common.screen = FILER_SCREEN;
    ui.dir_selected = 21;
    strcpy(ui.dir_label, "PDS DIRECTORY");
    reset(&output);
    wwiv_menu(&s, 0);
    assert(strstr((char *)output.data, "[PDS]"));
    reset(&output);
    assert(wwiv_prompt(&s) && !strcmp((char *)output.data, "(21)-(PDS DIRECTORY): "));
    ui.question = WWIV_PROTOCOL;
    reset(&output);
    assert(wwiv_prompt(&s) && strstr((char *)output.data, "Protocol"));
    ui.common.input = INPUT_PASSWORD;
    reset(&output);
    assert(!wwiv_prompt(&s) && !output.size);
    ui.seen_article = 7;
    assert(wwiv_prompt(&s) && !output.size);
    assert(s.core.board == 27 && ui.dir_selected == 21 && ui.question == WWIV_PROTOCOL);
}

/** Editor input precedes paging. Paging precedes questions, even in expert mode. */
static void ktbbs_screen_priority(void) {
    static Session s;
    static KtbbsUi ui;
    static Memory output;
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.ui_binding.active = session_ui_ktbbs();
    s.ui_binding.state = &ui;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 40;
    s.core.active = s.core.user = 1;
    s.core.board = 27;
    ui.shared.language = LANGUAGE_EN;
    ui.shared.screen = MAIN_SCREEN;
    ui.expert = 1;
    ktbbs_menu(&s, 0);
    assert(!output.size);
    ktbbs_help(&s, "");
    assert(strstr((char *)output.data, "KTBBS | Main"));
    reset(&output);
    assert(ktbbs_prompt(&s) && !strcmp((char *)output.data, "MAIN> "));
    ui.question = KT_READ_ID;
    reset(&output);
    assert(ktbbs_prompt(&s) && strstr((char *)output.data, "Article #"));
    char body[] = "pending";
    ui.page.body = body;
    reset(&output);
    assert(ktbbs_prompt(&s) && strstr((char *)output.data, "More"));
    ui.shared.input = INPUT_PASSWORD;
    reset(&output);
    assert(!ktbbs_prompt(&s) && !output.size);
    ui.shared.input = INPUT_BODY;
    assert(ktbbs_prompt(&s) && output.size && !strstr((char *)output.data, "More"));
    assert(ui.page.body == body && !ui.page.offset && ui.question == KT_READ_ID);
    ui.page.body = NULL;
}

/* VS keeps file search and batch selection inside the vault. Only the
 * outer Q returns home. A busy worker must retain its original job. */
static void vs_file_submenus(void) {
    static Session s;
    static VsUi ui;
    static Memory output;
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.ui_binding.active = session_ui_vs();
    s.ui_binding.state = &ui;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = s.core.pending = 1;
    ui.common.language = LANGUAGE_EN;
    ui.common.screen = FILER_SCREEN;
    ui.common.job = JOB_PREF;
    vs_line(&s, (char[]){"f"});
    assert(ui.input == VS_FINDER && strstr((char *)output.data, "File finder"));
    vs_line(&s, (char[]){"s MixCase.Zip"});
    assert(!strcmp(ui.common.file_filter, "MixCase.Zip"));
    vs_line(&s, (char[]){"q"});
    assert(ui.input == VS_IDLE && ui.common.screen == FILER_SCREEN);
    reset(&output);
    vs_line(&s, (char[]){"more"});
    assert(strstr((char *)output.data, "Invalid command or argument"));
    reset(&output);
    vs_line(&s, (char[]){"r 0"});
    assert(strstr((char *)output.data, "Invalid command or argument"));

    vs_line(&s, (char[]){"B"});
    assert(ui.input == VS_BATCH && strstr((char *)output.data, "File batch"));
    reset(&output);
    vs_line(&s, (char[]){""});
    assert(strstr((char *)output.data, "Batch list is empty"));
    BatchSelection *files = &ui.common.files;
    assert(batch_add(files, 42, 2) && batch_add(files, 17, 2));
    batch_downloaded(files, 17);
    reset(&output);
    vs_line(&s, (char[]){"l"});
    const char *first = strstr((char *)output.data, "#42 pending");
    assert(first && strstr(first, "#17 done"));
    vs_line(&s, (char[]){"D 42x"});
    vs_line(&s, (char[]){"CLEAR"});
    assert(files->count == 2 && ui.input == VS_BATCH);
    vs_line(&s, (char[]){"D 42"});
    assert(files->count == 1 && files->ids[0] == 17 && files->done[0]);
    vs_line(&s, (char[]){"C"});
    assert(!files->count && ui.input == VS_BATCH);
    vs_line(&s, (char[]){"Q"});
    assert(ui.input == VS_IDLE && ui.common.screen == FILER_SCREEN);
    vs_line(&s, (char[]){"Q"});
    assert(ui.common.screen == MAIN_SCREEN && ui.common.job == JOB_PREF && s.core.pending);
}

/* NET-COCK frames the selection with a menu. WWIV totals every selected
 * file, including completed downloads, without wrapping at 32 bits. */
static void batch_list_presentations(void) {
    static Session s;
    static Memory output;
    static NetCockUi net;
    static WwivUi wwiv;
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = 1;
    s.ui_binding.active = session_ui_net_cock();
    s.ui_binding.state = &net;
    net.common.screen = FILER_SCREEN;
    net.common.language = LANGUAGE_EN;
    net.in_batch = 1;
    net_cock_line(&s, (char[]){"?"});
    const char *empty = strstr((char *)output.data, "Batch list is empty");
    assert(empty && strstr(empty, "Batch download"));

    BatchSelection *files = &net.common.files;
    assert(batch_add_sized(files, 42, 2, UINT32_MAX) && batch_add_sized(files, 17, 2, 13));
    batch_downloaded(files, 17);
    reset(&output);
    net_cock_line(&s, (char[]){"L"});
    const char *heading = strstr((char *)output.data, "Batch selection");
    assert(heading && !strstr(heading, "Batch list is empty"));
    const char *first = strstr(heading, "#42  pending");
    assert(first && !strstr(first, "4294967295"));
    const char *last = strstr(first, "#17  done");
    assert(last && strstr(last, "Batch download") && net.in_batch);

    /* Only a complete D and a positive decimal argument remove one entry. */
    BatchSelection initial = *files;
    net_cock_line(&s, (char[]){"DEL 42"});
    net_cock_line(&s, (char[]){"D 0"});
    net_cock_line(&s, (char[]){"D 42x"});
    assert(files->count == 2);
    net_cock_line(&s, (char[]){"d 00042"});
    assert(files->count == 1 && files->ids[0] == 17 && files->done[0] && files->sizes[0] == 13);
    net_cock_line(&s, (char[]){"c extra"});
    assert(!files->count && net.in_batch && !s.core.pending);

    s.ui_binding.active = session_ui_wwiv();
    s.ui_binding.state = &wwiv;
    wwiv.common.screen = FILER_SCREEN;
    wwiv.common.language = LANGUAGE_EN;
    wwiv.pds_batch = 1;
    reset(&output);
    wwiv_pds_line(&s, (WwivCommand){"", ""});
    assert(strstr((char *)output.data, "0 selected, 0 bytes"));
    wwiv.common.files = initial;
    reset(&output);
    wwiv_pds_line(&s, (WwivCommand){"L", ""});
    first = strstr((char *)output.data, "#42  4294967295 B  pending");
    assert(first && !strstr(first, "Batch download"));
    last = strstr(first, "#17  13 B  done");
    assert(last && strstr(last, "2 selected, 4294967308 bytes"));
    assert(wwiv.pds_batch && !s.core.pending);
    assert(wwiv.common.files.count == 2 && !wwiv.common.files.done[0] && wwiv.common.files.done[1]);
    files = &wwiv.common.files;
    wwiv_pds_line(&s, (WwivCommand){"D", "4294967296"});
    wwiv_pds_line(&s, (WwivCommand){"CANCEL", ""});
    assert(files->count == 2);
    wwiv_pds_line(&s, (WwivCommand){"D", "17"});
    assert(files->count == 1 && files->ids[0] == 42 && files->sizes[0] == UINT32_MAX);
    wwiv_pds_line(&s, (WwivCommand){"C", "extra"});
    assert(!files->count && wwiv.pds_batch && !s.core.pending);
}

/** Quiet mode permits requested help. Automatic reading and password input suppress it. */
static void vs_screen_priority(void) {
    static Session s;
    static VsUi ui;
    static Memory output;
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.ui_binding.active = session_ui_vs();
    s.ui_binding.state = &ui;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 40;
    s.core.active = s.core.user = 1;
    s.core.board = 27;
    ui.common.language = LANGUAGE_EN;
    ui.common.screen = NEW_SCREEN;
    ui.quiet = 1;
    ui.await_start = 1;
    vs_menu(&s, 0);
    assert(!output.size);
    vs_help(&s, "");
    assert(strstr((char *)output.data, "News board"));
    reset(&output);
    assert(vs_prompt(&s) && strstr((char *)output.data, "News board>"));
    ui.automatic = 1;
    reset(&output);
    vs_help(&s, "");
    assert(vs_prompt(&s) && !output.size);
    ui.automatic = 0;
    ui.input = VS_DIRECT_MENU;
    vs_help(&s, "");
    assert(strstr((char *)output.data, "Direct writing"));
    reset(&output);
    ui.common.input = INPUT_PASSWORD;
    vs_help(&s, "");
    assert(!vs_prompt(&s) && !output.size);
    ui.common.input = INPUT_EDITOR;
    ui.input = VS_EDITOR_MENU;
    assert(vs_prompt(&s) && strstr((char *)output.data, "Submit"));
    assert(ui.await_start && ui.quiet && ui.common.screen == NEW_SCREEN && s.core.board == 27);
}

/** Q leaves the body editor first. Only the confirmation menu attempts a save. */
static void net_cock_busy_draft(void) {
    static Session s;
    static NetCockUi ui;
    static Memory output;
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.ui_binding.active = session_ui_net_cock();
    s.ui_binding.state = &ui;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = s.core.pending = 1;
    s.core.board = 27;
    MmmUi *m = &ui.common;
    m->language = LANGUAGE_EN;
    m->input = INPUT_EDITOR;
    m->job = JOB_PREF;
    m->note_board = 13;
    m->post_parent = 21;
    m->note_draft_revision = 6;
    m->mail_parent = 83;
    m->mail_revision = 4;
    m->attachments = (MailAttachments){.count = 1, .ids = {7}};
    strcpy(m->body, "MiXeD\r\n");
    for (int mail = 0; mail <= 1; mail++) {
        m->screen = mail ? MAIL_SCREEN : BOARD_SCREEN;
        m->mail_to = mail ? 42 : 0;
        m->title[0] = 0;
        reset(&output);
        mmm_editor_line(&s, (char[]){"Q"});
        assert(strstr((char *)output.data, "Invalid command"));
        assert(!strstr((char *)output.data, "Request unavailable"));
        strcpy(m->title, "Title");
        ui.input = NC_BODY_EDIT;
        reset(&output);
        mmm_editor_line(&s, (char[]){"q"});
        assert(ui.input == NC_IDLE && output.size);
        assert(!strstr((char *)output.data, "Request unavailable"));
        reset(&output);
        mmm_editor_line(&s, (char[]){"Q"});
        assert(strstr((char *)output.data, "Request unavailable"));
        assert(s.core.pending && m->job == JOB_PREF && m->input == INPUT_EDITOR);
        assert(m->note_board == 13 && m->post_parent == 21 && m->note_draft_revision == 6);
        assert(m->mail_parent == 83 && m->mail_revision == 4 && s.core.board == 27);
        assert(m->attachments.count == 1 && m->attachments.ids[0] == 7);
        assert(!strcmp(m->title, "Title") && !strcmp(m->body, "MiXeD\r\n"));
    }
    assert(!net_cock_editor(&s, (char[]){"attach 8"}));
    assert(!net_cock_editor(&s, (char[]){"detach 7"}));
}

/** Numbering follows user privileges. The editor takes precedence over batch input. */
static void net_cock_screen_priority(void) {
    static Session s;
    static NetCockUi ui;
    static Memory output;
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.ui_binding.active = session_ui_net_cock();
    s.ui_binding.state = &ui;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 40;
    s.core.active = s.core.user = 1;
    s.core.board = 27;
    ui.common.language = LANGUAGE_EN;
    ui.common.screen = MAIN_SCREEN;
    ui.menu = NC_MAIN_MENU;
    net_cock_menu(&s, 0);
    assert(strstr((char *)output.data, "6.  Disconnect"));
    assert(!strstr((char *)output.data, "Board management"));
    reset(&output);
    s.core.admin = 1;
    net_cock_menu(&s, 0);
    assert(strstr((char *)output.data, "5.  Board management"));
    assert(strstr((char *)output.data, "9.  Disconnect"));
    reset(&output);
    s.core.admin = 0;
    ui.mode = 1;
    net_cock_menu(&s, 0);
    assert(!output.size);
    net_cock_help(&s, "");
    assert(strstr((char *)output.data, "BREAD"));
    reset(&output);
    ui.input = NC_BOARD_SELECT;
    assert(net_cock_prompt(&s) && strstr((char *)output.data, "Board>"));
    reset(&output);
    ui.in_batch = 1;
    assert(net_cock_prompt(&s) && strstr((char *)output.data, "Batch>"));
    reset(&output);
    ui.common.input = INPUT_PASSWORD;
    assert(!net_cock_prompt(&s) && !output.size);
    ui.common.input = INPUT_EDITOR;
    ui.input = NC_BODY_EDIT;
    assert(net_cock_prompt(&s) && strstr((char *)output.data, "Editor (w: confirm)>"));
    assert(ui.mode && ui.in_batch && ui.input == NC_BODY_EDIT && s.core.board == 27);
}

/** Private questions override the directory prompt without changing the displayed path. */
static void wani_screen_priority(void) {
    static Session s;
    static WaniUi ui;
    static Memory output;
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.ui_binding.active = session_ui_wani_bbs();
    s.ui_binding.state = &ui;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 40;
    s.core.active = s.core.user = 1;
    s.core.board = 27;
    ui.common.language = LANGUAGE_EN;
    ui.common.screen = BOARD_SCREEN;
    ui.view = WANI_INDEX;
    assert(wani_prompt(&s) && strstr((char *)output.data, "/board/27 index>"));
    reset(&output);
    ui.view = WANI_PAGES;
    assert(wani_prompt(&s) && strstr((char *)output.data, "/board/27 pages>"));
    reset(&output);
    ui.view = WANI_ARTICLE;
    assert(wani_prompt(&s) && strstr((char *)output.data, "/board/27 read>"));
    reset(&output);
    ui.topic_step = 1;
    ui.password_step = 1;
    assert(wani_prompt(&s) && strstr((char *)output.data, "Current password>"));
    assert(!strstr((char *)output.data, "/board"));
    reset(&output);
    ui.password_step = 0;
    assert(wani_prompt(&s) && strstr((char *)output.data, "Topic text>"));
    reset(&output);
    ui.topic_step = 0;
    ui.topic.next = 1;
    wani_help(&s, "topic");
    assert(strstr((char *)output.data, "topic more"));
    reset(&output);
    ui.common.screen = FILER_SCREEN;
    strcpy(ui.common.file_path, "abc");
    assert(wani_prompt(&s) && strstr((char *)output.data, "/pool/abc>"));
    assert(ui.view == WANI_ARTICLE && ui.topic.next == 1 && s.core.board == 27);
}

/** Only MASH menus claim the station slot. Chat keeps ordinary commands as text. */
static void mash_service_priority(void) {
    static Session s;
    static MmmUi ui;
    static Memory output;
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.ui_binding.active = session_ui_mash();
    s.ui_binding.state = &ui;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = s.core.pending = 1;
    ui.language = LANGUAGE_EN;
    ui.job = JOB_MAIL;
    const struct {
        MmmScreen start;
        const char *line;
        MmmScreen end;
        const char *notice;
    } cases[] = {
        {MAIN_SCREEN, "11", MAIN_SCREEN, "site-local download"},
        {MAIN_SCREEN, "4", TERM_SCREEN, "Profiles: profile"},
        {MAIN_SCREEN, "6", MASH_OTHERS_SCREEN, NULL},
        {MASH_OTHERS_SCREEN, "11", MASH_OTHERS_SCREEN, "Invalid command"},
        {MASH_OTHERS_SCREEN, "/", MAIN_SCREEN, NULL},
        {NOTES_SCREEN, "pPrOf -?", NOTES_SCREEN, "pprof [ID]"},
        {BOARD_SCREEN, "readnews -?", BOARD_SCREEN, "readnews [-n]"},
        {BOARD_SCREEN, "readnews -bad", BOARD_SCREEN, "Invalid command"},
        {BOARD_SCREEN, "sets -?", BOARD_SCREEN, "sets [YYYY-MM-DD|reset]"},
        {BOARD_SCREEN, "sets -? ", BOARD_SCREEN, "setsequencer [YYYY-MM-DD|reset]"},
        {CHAT_SCREEN, "! -?", CHAT_SCREEN, "! CONNECTION TEXT"},
        {CHAT_SCREEN, "$ -?", CHAT_SCREEN, "$ [TEXT]"},
        {CHAT_SCREEN, "others", CHAT_SCREEN, "Request unavailable"},
        {CHAT_SCREEN, "/w", CHAT_SCREEN, "Request unavailable"},
        {TERM_SCREEN, "others", TERM_SCREEN, "Invalid command"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char line[64];
        strcpy(line, cases[i].line);
        reset(&output);
        ui.screen = cases[i].start;
        ui.chatting = ui.screen == CHAT_SCREEN;
        mmm_ui_shared_command(&s, line);
        assert(ui.screen == cases[i].end);
        assert(!cases[i].notice || strstr((char *)output.data, cases[i].notice));
        assert(s.core.pending && ui.job == JOB_MAIL && !ui.topics && !ui.sequence_override);
    }
}

/** MMM uses its compact guide. MASH adds service commands and role-dependent help. */
static void shared_screen_priority(void) {
    static Session s;
    static MmmUi ui;
    static Memory output;
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.ui_binding.active = session_ui_mmm();
    s.ui_binding.state = &ui;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = 1;
    s.core.board = 27;
    ui.language = LANGUAGE_EN;
    ui.screen = MAIN_SCREEN;
    s.core.sigop = 1;
    s.ui_binding.active->help(&s, "");
    assert(strstr((char *)output.data, "Number or command."));
    assert(!strstr((char *)output.data, "manage: board"));
    reset(&output);
    s.ui_binding.active = session_ui_mash();
    s.ui_binding.active->help(&s, "");
    assert(strstr((char *)output.data, "manual: quick guide"));
    assert(strstr((char *)output.data, "manage: board"));
    reset(&output);
    s.core.sigop = 0;
    s.ui_binding.active->help(&s, "");
    assert(!strstr((char *)output.data, "manage: board"));
    reset(&output);
    ui.input = INPUT_RESPONSE;
    ui.first_digit = 7;
    mmm_prompt(&s);
    assert(strstr((char *)output.data, "Response number> 7"));
    reset(&output);
    application_form_begin(&ui.application);
    mmm_prompt(&s);
    assert(strstr((char *)output.data, "REALNAME") && !strstr((char *)output.data, "Response"));
    reset(&output);
    ui.input = INPUT_PASSWORD;
    mmm_prompt(&s);
    assert(strstr((char *)output.data, "Password>") && !strstr((char *)output.data, "REALNAME"));
    reset(&output);
    s.core.pending = 1;
    mmm_prompt(&s);
    assert(!output.size && ui.first_digit == 7 && ui.application.step == 1);
}

/** Slash editing changes the last line only. Unclaimed text belongs to the shared editor. */
static void wwiv_slash_commands(void) {
    static Session s;
    static WwivUi ui;
    static Memory output;
    s.ui_binding.config = session_ui_default();
    s.ui_binding.active = session_ui_wwiv();
    s.ui_binding.state = &ui;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.core.active = s.core.user = 1;
    MmmUi *m = &ui.common;
    m->input = INPUT_TITLE;
    assert(!wwiv_editor(&s, (char[]){"/ABT"}));
    m->input = INPUT_BODY;
    strcpy(m->body, "first\r\nlast\r\n");
    char invalid[] = "/SU/last/new/extra";
    assert(wwiv_editor(&s, invalid));
    assert(!strcmp(invalid, "/SU/last/new/extra") && !m->undo);
    assert(!wwiv_editor(&s, (char[]){" /SU/last/new/"}));
    assert(!wwiv_editor(&s, (char[]){"/CLR extra"}));
    assert(!wwiv_editor(&s, (char[]){"?"}));
    assert(wwiv_editor(&s, (char[]){"/sU/last/New Text/"}));
    assert(!strcmp(m->body, "first\r\nNew Text\r\n"));
    assert(!strcmp(m->undo_body, "first\r\nlast\r\n"));
    assert(wwiv_editor(&s, (char[]){"/SU/New //"}));
    assert(!strcmp(m->body, "first\r\nText\r\n"));
    assert(wwiv_editor(&s, (char[]){"/li"}) && m->input == INPUT_BODY);
    assert(wwiv_editor(&s, (char[]){"/ex"}) && m->input == INPUT_EDITOR);
    assert(wwiv_editor(&s, (char[]){"?"}));
    ui.sysop_mail = 1;
    assert(!wwiv_editor(&s, (char[]){"/DRAFT"}) && ui.sysop_mail);
    assert(!wwiv_editor(&s, (char[]){"Q"}) && ui.sysop_mail);
    assert(!wwiv_editor(&s, (char[]){"q"}) && !ui.sysop_mail);
    ui.sysop_mail = 1;
    assert(wwiv_editor(&s, (char[]){"/ABT"}));
    assert(!ui.sysop_mail && m->input == INPUT_NONE && !*m->body && !m->undo);
}

static void shared_draft_buffers(void) {
    static Session s;
    static WwivUi ui;
    static Memory output;
    s.ui_binding.config = session_ui_default();
    s.ui_binding.active = session_ui_wwiv();
    s.ui_binding.state = &ui;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.core.active = s.core.user = 1;
    MmmUi *m = mmm_state(&s);
    m->input = INPUT_EDITOR;
    strcpy(m->title, "Title");
    strcpy(m->body, "first\r\nsecond\r\n");
    char replace[] = "/RL final";
    assert(wwiv_editor(&s, replace));
    assert(!strcmp(m->title, "Title") && !strcmp(m->body, "first\r\nfinal\r\n"));
    assert(m->undo && !strcmp(m->undo_title, "Title") &&
           !strcmp(m->undo_body, "first\r\nsecond\r\n"));
    mmm_clear_composition(m);
    assert(!m->title[0] && !m->body[0] && !m->undo);
    assert(!m->undo_title[0] && !m->undo_body[0]);
}

/** A failed delivery or save must leave the draft recoverable. Successful
 * completion exits the editor and also clears its undo and attachment state. */
static void composition_completion(void) {
    static Session s;
    static Memory output;
    static OperationResult result;
    s.ui_binding.config = session_ui_default();
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.core.active = s.core.user = 1;
    const struct {
        const SessionUiAdapter *ui;
        MmmJob job;
    } cases[] = {{session_ui_wwiv(), JOB_WWIV_SYSOP_MAIL},
                 {session_ui_erika_k(), JOB_ERIKA_SYSOP_MAIL},
                 {session_ui_net_cock(), JOB_NET_DRAFT_SAVE}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const SessionUiAdapter *ui = cases[i].ui;
        s.ui_binding.active = ui;
        s.ui_binding.state = calloc(1, ui->state_size);
        assert(s.ui_binding.state);
        MmmUi *m = mmm_state(&s);
        m->input = INPUT_EDITOR;
        m->post_parent = 7;
        m->note_draft_revision = 31;
        m->undo = 1;
        strcpy(m->title, "title");
        strcpy(m->body, "message");
        strcpy(m->undo_body, "earlier");
        m->attachments = (MailAttachments){.count = 1, .ids = {79}};
        if (ui == session_ui_wwiv()) {
            wwiv_state(&s)->sysop_mail = 1;
        } else if (ui == session_ui_erika_k()) {
            erika_state(&s)->sysop_mail = 1;
        }
        for (int ok = 0; ok <= 1; ok++) {
            SessionResultView view = {.status = ok ? SESSION_RESULT_OK : SESSION_RESULT_FAILED};
            m->job = cases[i].job;
            ui->result(&s, &result, view, 11, 0);
            assert(m->input == (ok ? INPUT_NONE : INPUT_EDITOR));
            assert(m->post_parent == (ok ? 0u : 7u));
            assert(m->note_draft_revision == (ok ? 0u : 31u));
            assert(!strcmp(m->body, ok ? "" : "message"));
            assert(!strcmp(m->title, ok ? "" : "title"));
            assert(m->undo == !ok && !strcmp(m->undo_body, ok ? "" : "earlier"));
            assert(m->attachments.count == (ok ? 0u : 1u));
            assert(m->attachments.ids[0] == (ok ? 0u : 79u));
        }
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
}

/** Only the owner of a draft decides when to clear its contents and undo state. */
static void editor_transitions(void) {
    static Session s;
    static SessionRtbbsState ui;
    static Memory output;
    static BoardResult result;
    s.ui_binding.config = session_ui_default();
    s.ui_binding.active = session_ui_rtbbs();
    s.ui_binding.state = &ui;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.core.active = s.core.user = 1;
    SessionEditor *editor = &ui.editor;
    editor->editor_at = 7;
    editor->editor_input = RT_EDITOR_REPLACE;
    editor->editor_numbers = editor->editor_line = 1;
    strcpy(result.draft_body, "guide");
    result.feedback.file_guide = 1;
    assert(session_impl_vault_edit_result(&s, &result, 0));
    assert(editor->editing && editor->editor_at == 1 && editor->editor_input == RT_EDITOR_IDLE);
    assert(editor->draft.op == 'Y' && !strcmp(editor->draft.body, "guide"));
    editor->editor_confirm = editor->editor_upload = editor->editor_upload_question = 1;
    editor->undo_available = 1;
    result.feedback.file_guide = 0;
    result.feedback.file_updated = 1;
    assert(!session_impl_vault_edit_result(&s, &result, 0));
    assert(!editor->editing && !editor->editor_upload && !editor->editor_confirm);
    assert(!editor->editor_upload_question && !editor->draft.body[0] && editor->undo_available);
    result.service_action = '8';
    result.service_number = 1;
    assert(!session_impl_buffer_result(&s, &result, 0));
    assert(editor->editing && !editor->undo_available && editor->draft.op == ')');
    assert(!session_impl_vault_edit_result(&s, &result, 0));
    assert(editor->editing && !strcmp(editor->draft.body, "guide"));
    editor->undo_available = 1;
    result.service_action = '0';
    assert(!session_impl_buffer_result(&s, &result, 0));
    assert(!editor->editing && !editor->undo_available && !editor->draft.body[0]);
    assert(editor->editor_numbers && editor->editor_line);
}

/** An acknowledgement is not a new listing, even when it has no continuation. */
static void topic_continuation(Session *s, ConferenceReply *page) {
    MmmTopicCursor cursor = {0};
    const DisplayScreen posted = DISPLAY_TOPIC_POST_NOTICE;
    const DisplayScreen deleted = DISPLAY_TOPIC_DELETE_NOTICE;
    page->action = TOPIC_HISTORY;
    page->next = 77;
    assert(mmm_topic_begin_page(s, &cursor, page, posted, deleted));
    assert(cursor.action == TOPIC_HISTORY && cursor.next == 77);
    const ConferenceAction notices[] = {TOPIC_SEEN, TOPIC_POST, TOPIC_DELETE};
    page->next = 0;
    for (size_t i = 0; i < sizeof(notices) / sizeof(notices[0]); i++) {
        page->action = notices[i];
        assert(!mmm_topic_begin_page(s, &cursor, page, posted, deleted));
        assert(cursor.action == TOPIC_HISTORY && cursor.next == 77);
    }
    page->action = TOPIC_UNREAD;
    page->count = 0;
    assert(mmm_topic_begin_page(s, &cursor, page, posted, deleted));
    assert(cursor.action == TOPIC_UNREAD && !cursor.next);
}

/* TALK keeps the unread acknowledgement separate from its page cursor. */
static void conference_room_errors(Session *s, Memory *output, ConferenceReply *page, MmmUi *m) {
    const char *shown = (const char *)output->data;
    const struct {
        ConferenceStatus status;
        const char *message;
        unsigned room;
    } errors[] = {
        {CONFERENCE_DENIED, "Conference access denied", 7},
        {CONFERENCE_STORAGE, "storage operation failed", 7},
        {CONFERENCE_MISSING, "not found", 0},
        {CONFERENCE_INVALID, "Invalid conference input", 0},
    };
    for (size_t j = 0; j < sizeof(errors) / sizeof(errors[0]); j++) {
        reset(output);
        m->conference_room = 7;
        m->conference_automatic = 1;
        page->status = errors[j].status;
        mmm_conference_result(s, page);
        assert(!m->conference_automatic && m->conference_room == errors[j].room);
        assert(strstr(shown, errors[j].message));
    }
}

static void conference_pages(void) {
    static Session s;
    static Memory output;
    static ConferenceReply page;
    const SessionUiAdapter *profiles[] = {session_ui_mmm(), session_ui_mash()};
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = 1;
    s.ui_binding.config = session_ui_default();
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        s.ui_binding.active = profiles[i];
        s.ui_binding.state = calloc(1, profiles[i]->state_size);
        assert(s.ui_binding.state);
        MmmUi *m = mmm_state(&s);
        m->language = LANGUAGE_EN;
        m->screen = TALK_SCREEN;
        const char *shown = (const char *)output.data;
        reset(&output);
        page.action = CONFERENCE_LIST;
        page.status = CONFERENCE_OK;
        page.next = 8;
        page.count = 1;
        page.rows.rooms[0] = (ConferenceRoom){.id = 7, .title = "sample room"};
        mmm_conference_result(&s, &page);
        assert(strstr(shown, "sample room") && strstr(shown, "more: next rooms"));
        assert(m->conference_next == 8 && !m->conference_mark);

        m->conference_room = 7;
        page.action = CONFERENCE_UNREAD;
        page.position = 22;
        page.next = 23;
        page.rows.lines[0] =
            (ConferenceLine){.room = 7, .id = 22, .time = 123, .name = "tester", .text = "line"};
        for (int automatic = 0; automatic <= 1; automatic++) {
            reset(&output);
            m->conference_automatic = automatic;
            mmm_conference_result(&s, &page);
            assert(strstr(shown, "[7 #22 123 tester] line"));
            assert((strstr(shown, "more: next lines") != NULL) == !automatic);
            assert(m->conference_mark == 22 && m->conference_next == 23);
        }
        reset(&output);
        page.count = page.next = 0;
        mmm_conference_result(&s, &page);
        assert(!strstr(shown, "No conference lines") && m->conference_mark == 22);
        assert(!m->conference_next && m->conference_automatic);
        mmm_conference_tick(&s);
        assert(!m->conference_automatic && strstr(shown, "Use A"));
        page.action = CONFERENCE_POSITION;
        mmm_conference_result(&s, &page);
        assert(m->conference_mark == 22);
        page.action = CONFERENCE_SEEN;
        mmm_conference_result(&s, &page);
        assert(!m->conference_mark && strstr(shown, "Read through #22"));
        page.action = CONFERENCE_HISTORY;
        mmm_conference_result(&s, &page);
        assert(strstr(shown, "No conference lines"));

        conference_room_errors(&s, &output, &page, m);
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
    puts("PASS: MMM and MASH conference paging, scan acknowledgement and room recovery");
}

/** Shared prompt flags also cover the separate KTBBS confirmation state. */
static void check_prompt_flags(Session *s) {
    static const struct {
        MmmPrompt input;
        int secret, editing;
    } cases[] = {
        {INPUT_NONE, 0, 0},           {INPUT_LOGIN, 0, 0},         {INPUT_PASSWORD, 1, 0},
        {INPUT_BOARD_PASSWORD, 1, 0}, {INPUT_TITLE, 0, 1},         {INPUT_BODY, 0, 1},
        {INPUT_EDITOR, 0, 1},         {INPUT_NOTE, 0, 0},          {INPUT_RESPONSE, 0, 0},
        {INPUT_FIND, 0, 0},           {INPUT_FILE_PASSWORD, 1, 0}, {INPUT_KTBBS_CONFIRM, 0, 1},
    };
    MmmUi *m = mmm_state(s);
    MmmPrompt saved = m->input;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        m->input = cases[i].input;
        SessionUiSnapshot view = s->ui_binding.active->snapshot(s);
        assert(view.secret == cases[i].secret && view.editing == cases[i].editing);
        assert(m->input == cases[i].input);
    }
    m->input = saved;
}

/** The initial identification line is also used by non-menu clients. */
static void check_station_entry(const Memory *output, int initial, int greet, int news) {
    const char *data = (const char *)output->data;
    const char *probe = "RTBBS-PROBE 4294967295\r\n";
    assert(!!strstr(data, "RTBBS-PROBE") == initial);
    if (initial) {
        assert(!strncmp(data, probe, strlen(probe)));
        data += strlen(probe);
        assert(!strstr(data, "RTBBS-PROBE"));
    }
    const char *banner = strstr(data, "Bulletin Board System");
    const char *welcome = strstr(data, "Welcome to ");
    const char *notice = strstr(data, "No station news.");
    assert(!!banner == greet && !!welcome == greet && !!notice == news);
    if (greet) {
        assert(banner < welcome);
    }
    if (news) {
        assert(welcome && welcome < notice);
    }
}

static void rtbbs_station_entry(void) {
    static Session s;
    static SessionRtbbsState ui;
    static Memory output;
    s.ui_binding.config = session_ui_default();
    s.ui_binding.active = session_ui_rtbbs();
    s.ui_binding.state = &ui;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = 1;
    s.core.id = 4294967295UL;
    for (int menu = 0; menu <= 1; menu++) {
        for (int initial = 1; initial >= 0; initial--) {
            reset(&output);
            s.ui_binding.active->enter(&s, initial, menu, LANGUAGE_EN);
            check_station_entry(&output, initial, initial && menu, initial && menu);
            if (!menu) {
                assert(output.size == (initial ? strlen("RTBBS-PROBE 4294967295\r\n") : 0));
            }
        }
    }
}

/* A local TOPIC parser and a password-specific busy notice are independent.
 * Only an initial Erika connection includes the station greeting. */
static void profile_entry_and_notices(void) {
    static Session s;
    static Memory output;
    const SessionUiAdapter *profiles[] = {
        session_ui_mmm(),       session_ui_mash(),     session_ui_ktbbs(),
        session_ui_big_model(), session_ui_wani_bbs(), session_ui_net_cock(),
        session_ui_vs(),        session_ui_wwiv(),     session_ui_erika_k(),
    };
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        const SessionUiAdapter *ui = profiles[i];
        memset(&s, 0, sizeof(s));
        s.ui_binding.config = session_ui_default();
        s.ui_binding.active = ui;
        s.ui_binding.state = calloc(1, ui->state_size);
        assert(s.ui_binding.state);
        s.connection.io = (SessionIO){&output, text, NULL, NULL};
        s.connection.columns = 80;
        s.core.active = 1;
        s.core.id = 4294967295UL;
        for (int initial = 1; initial >= 0; initial--) {
            reset(&output);
            ui->enter(&s, initial, 1, LANGUAGE_EN);
            check_station_entry(&output, initial, initial && ui == session_ui_erika_k(), 0);
        }
        check_prompt_flags(&s);
        s.core.user = s.core.pending = 1;
        MmmUi *m = mmm_state(&s);
        m->job = JOB_MAIL;
        int special = ui == session_ui_wani_bbs() || ui == session_ui_net_cock();
        for (int password = 0; password <= 1; password++) {
            reset(&output);
            OperationRequest *q = mmm_request(&s, password ? 'k' : '!');
            assert(q && !mmm_submit(&s, q, JOB_PASSWORD_CHANGE));
            const char *notice =
                special && password ? "Password not changed." : "Request unavailable.";
            assert(strstr((char *)output.data, notice));
        }
        reset(&output);
        char line[] = "TOPIC";
        ui->line(&s, line, strlen(line));
        int local = special || ui == session_ui_vs();
        assert(strstr((char *)output.data,
                      local ? "Request unavailable" : "TOPIC is currently unavailable"));
        assert(m->job == JOB_MAIL && s.core.pending);
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
}

/* A refused subscription or mode request must not replace the active job. */
static void busy_board_settings(void) {
    static Session s;
    static Memory output;
    const struct {
        const SessionUiAdapter *ui;
        const char *command;
        MmmScreen screen;
    } cases[] = {
        {session_ui_net_cock(), "BSET 19 Y", MAIN_SCREEN},
        {session_ui_wani_bbs(), "subscriptions", MAIN_SCREEN},
        {session_ui_vs(), "A 19 OFF", NOTES_SCREEN},
    };
    s.core.active = s.core.user = s.core.pending = 1;
    s.core.board = 23;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const SessionUiAdapter *ui = cases[i].ui;
        s.ui_binding.active = ui;
        s.ui_binding.state = calloc(1, ui->state_size);
        assert(s.ui_binding.state);
        MmmUi *m = mmm_state(&s);
        m->screen = cases[i].screen;
        m->language = LANGUAGE_EN;
        m->job = JOB_MAIL;
        char line[32];
        strcpy(line, cases[i].command);
        reset(&output);
        ui->line(&s, line, strlen(line));
        assert(strstr((char *)output.data, "Request unavailable"));
        assert(s.core.pending && s.core.board == 23 && m->job == JOB_MAIL);
        assert(m->screen == cases[i].screen);
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
}

/* NET-COCK and VS accept the same TOPIC actions after dialect-specific
 * tokenization. A refused request must leave the continuation intact. */
static void busy_topic_commands(void) {
    static Session s;
    static Memory output;
    const SessionUiAdapter *profiles[] = {session_ui_net_cock(), session_ui_vs()};
    const struct {
        const char *line;
        unsigned next;
        int submit;
    } cases[] = {
        {"TOPIC", 0, 1},         {"TOPIC aLl", 0, 1},           {"TOPIC mOrE", 0, 0},
        {"TOPIC more", 42, 1},   {"TOPIC MOREX", 42, 0},        {"TOPIC -W", 0, 0},
        {"TOPIC -w MiX", 42, 1}, {"TOPIC -d 7", 42, 1},         {"TOPIC -d 0", 42, 0},
        {"TOPIC -D 7x", 42, 0},  {"TOPIC -D 4294967296", 0, 0},
    };
    s.core.active = s.core.user = s.core.pending = 1;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        const SessionUiAdapter *ui = profiles[i];
        s.ui_binding.active = ui;
        s.ui_binding.state = calloc(1, ui->state_size);
        assert(s.ui_binding.state);
        MmmUi *m = mmm_state(&s);
        m->screen = MAIN_SCREEN;
        m->language = LANGUAGE_EN;
        m->job = JOB_MAIL;
        int net = ui == session_ui_net_cock();
        MmmTopicCursor *cursor =
            net ? &((NetCockUi *)s.ui_binding.state)->topic : &((VsUi *)s.ui_binding.state)->topic;
        for (size_t j = 0; j < sizeof(cases) / sizeof(cases[0]); j++) {
            char line[64];
            strcpy(line, cases[j].line);
            cursor->next = cases[j].next;
            cursor->action = TOPIC_HISTORY;
            reset(&output);
            ui->line(&s, line, strlen(line));
            const char *usage = net ? "TOPIC [ALL" : "Invalid command";
            assert(strstr((char *)output.data, cases[j].submit ? "Request unavailable" : usage));
            assert(cursor->next == cases[j].next && cursor->action == TOPIC_HISTORY);
            assert(s.core.pending && m->job == JOB_MAIL && m->screen == MAIN_SCREEN);
        }
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
}

typedef struct {
    const SessionUiAdapter *ui;
    MmmJob job;
    void (*receive)(Session *, MmmJob, const OperationResult *, SessionResultView);
} TopicProfile;

/* Close while the first line is being sent, after the page was accepted. */
typedef struct {
    Session *session;
    Memory *output;
} TopicDisconnect;

static int disconnect_topic(void *context, const char *p, size_t n) {
    TopicDisconnect *sink = context;
    sink->session->core.closing = 1;
    return text(sink->output, p, n);
}

static void topic_interruption(Session *s, const TopicProfile *profile, OperationResult *result,
                               MmmTopicCursor *saved, Memory *output) {
    ConferenceReply *page = &result->page.data.conference;
    SessionResultView view = {.status = SESSION_RESULT_OK, .page = &result->page};
    /* A failed or missing page must not acknowledge a stale unread position. */
    page->action = TOPIC_UNREAD;
    page->position = 42;
    page->next = 77;
    page->count = 1;
    TopicDisconnect sink = {s, output};
    s->connection.io = (SessionIO){&sink, disconnect_topic, NULL, NULL};
    reset(output);
    s->core.closing = 0;
    profile->receive(s, profile->job, result, view);
    assert(s->core.closing && strstr((const char *)output->data, "first row"));
    assert(!strstr((const char *)output->data, "Request unavailable"));
    assert(saved->action == TOPIC_UNREAD && saved->next == 77);
    assert(s->core.pending && mmm_view(s)->job == JOB_MAIL);
    s->connection.io = (SessionIO){output, text, NULL, NULL};
    s->core.closing = 0;
    if (profile->job != JOB_WANI_TOPIC) {
        *saved = (MmmTopicCursor){.action = TOPIC_HISTORY, .next = 97};
        reset(output);
        SessionResultView missing = {.status = SESSION_RESULT_OK};
        profile->receive(s, profile->job, result, missing);
        result->page.kind = OPERATION_PAGE_MMM_SCANLIST;
        profile->receive(s, profile->job, result, view);
        result->page.kind = OPERATION_PAGE_CONFERENCE;
        assert(!output->size && saved->action == TOPIC_HISTORY && saved->next == 97);
        assert(s->core.pending && mmm_view(s)->job == JOB_MAIL);
    }
}

/* Busy requests expose a second submission without running the worker. */
static void wani_latest_topic(Session *s, OperationResult *result, MmmTopicCursor *saved,
                              Memory *output) {
    ConferenceReply *page = &result->page.data.conference;
    SessionResultView view = {.status = SESSION_RESULT_OK, .page = &result->page};
    /* TOPIC $ consumes one entry, even when the reverse page has more. */
    WaniUi *u = s->ui_binding.state;
    for (unsigned flags = 0; flags < 4; flags++) {
        s->core.closing = !!(flags & 1);
        u->topic_latest = 1;
        page->action = TOPIC_REVERSE;
        page->count = flags & 2 ? 2 : 0;
        page->next = 77;
        page->position = 0;
        reset(output);
        wani_result(s, JOB_WANI_TOPIC, result, view);
        const char *shown = (const char *)output->data;
        assert((strstr(shown, "first row") != NULL) == !!page->count);
        assert(!strstr(shown, "second row"));
        int mark = !s->core.closing && page->count;
        assert((strstr(shown, "Request unavailable") != NULL) == mark);
        assert(!u->topic_latest && saved->action == TOPIC_REVERSE);
        assert(saved->next == (s->core.closing ? 77 : 0));
        assert(s->core.pending && mmm_view(s)->job == JOB_MAIL);
    }
}

static void topic_page_matrix(Session *s, const TopicProfile *profile, OperationResult *result,
                              MmmTopicCursor *saved, Memory *output) {
    ConferenceReply *page = &result->page.data.conference;
    SessionResultView view = {.status = SESSION_RESULT_OK, .page = &result->page};
    for (unsigned flags = 0; flags < 16; flags++) {
        page->next = flags & 4 ? 0 : 77;
        page->action = flags & 1 ? TOPIC_UNREAD : TOPIC_HISTORY;
        page->count = flags & 2 ? 2 : 0;
        page->position = flags & 4 ? 42 : 0;
        s->core.closing = !!(flags & 8);
        reset(output);
        profile->receive(s, profile->job, result, view);
        const char *shown = (const char *)output->data;
        const char *first = strstr(shown, "first row");
        const char *second = strstr(shown, "second row");
        if (page->count) {
            assert(first && second && first < second);
        } else {
            assert(!first && !second);
        }
        assert(saved->action == page->action && saved->next == page->next);
        if (profile->job == JOB_NET_TOPIC) {
            assert((strstr(shown, "No topic entries.") != NULL) == !page->count);
        } else if (profile->job == JOB_VS_TOPIC && !page->count) {
            assert(!output->size);
        }
        int cursor = profile->job == JOB_WANI_TOPIC ? !!page->position : !!page->count;
        int mark = !s->core.closing && page->action == TOPIC_UNREAD && cursor;
        assert((strstr(shown, "Request unavailable") != NULL) == mark);
        assert(s->core.pending && mmm_view(s)->job == JOB_MAIL);
    }
}

static void topic_pages(void) {
    static Session s;
    static Memory output;
    static OperationResult result;
    const TopicProfile profiles[] = {
        {session_ui_net_cock(), JOB_NET_TOPIC, net_cock_result},
        {session_ui_vs(), JOB_VS_TOPIC, vs_result},
        {session_ui_wani_bbs(), JOB_WANI_TOPIC, wani_result},
    };
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.pending = s.core.user = 1;
    s.ui_binding.config = session_ui_default();
    result.page.kind = OPERATION_PAGE_CONFERENCE;
    ConferenceReply *page = &result.page.data.conference;
    page->rows.lines[0] = (ConferenceLine){.id = 41, .name = "alice", .text = "first row"};
    page->rows.lines[1] = (ConferenceLine){.id = 42, .name = "bob", .text = "second row"};
    SessionResultView view = {.status = SESSION_RESULT_OK, .page = &result.page};
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        s.ui_binding.active = profiles[i].ui;
        s.ui_binding.state = calloc(1, profiles[i].ui->state_size);
        assert(s.ui_binding.state);
        mmm_state(&s)->language = LANGUAGE_EN;
        mmm_state(&s)->job = JOB_MAIL;
        if (profiles[i].job == JOB_VS_TOPIC) {
            s.core.closing = 0;
            topic_continuation(&s, page);
        }
        MmmTopicCursor *saved;
        if (profiles[i].job == JOB_NET_TOPIC) {
            saved = &((NetCockUi *)s.ui_binding.state)->topic;
        } else if (profiles[i].job == JOB_VS_TOPIC) {
            saved = &((VsUi *)s.ui_binding.state)->topic;
        } else {
            saved = &((WaniUi *)s.ui_binding.state)->topic;
        }
        *saved = (MmmTopicCursor){.action = TOPIC_HISTORY, .next = 97};
        s.core.closing = 0;
        page->count = 2;
        page->next = 11;
        page->position = 42;
        const ConferenceAction actions[] = {TOPIC_SEEN, TOPIC_POST, TOPIC_DELETE};
        for (size_t j = 0; j < sizeof(actions) / sizeof(actions[0]); j++) {
            page->action = actions[j];
            reset(&output);
            profiles[i].receive(&s, profiles[i].job, &result, view);
            const char *notice = (const char *)output.data;
            assert((strstr(notice, "Topic posted.") != NULL) == (actions[j] == TOPIC_POST));
            assert((strstr(notice, "Topic deleted.") != NULL) == (actions[j] == TOPIC_DELETE));
            assert(!strstr(notice, "first row") && !strstr(notice, "Request unavailable"));
            assert(saved->action == TOPIC_HISTORY && saved->next == 97);
            assert(s.core.pending && mmm_view(&s)->job == JOB_MAIL);
        }
        topic_page_matrix(&s, &profiles[i], &result, saved, &output);
        topic_interruption(&s, &profiles[i], &result, saved, &output);
        if (profiles[i].job == JOB_WANI_TOPIC) {
            wani_latest_topic(&s, &result, saved, &output);
        }
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
    puts("PASS: TOPIC row order, unread follow-up and separate WANI position rule");
}

/* The temporary file belongs to this session. The editor may quote it
 * or append it verbatim, but a rejected insertion must leave the draft intact. */
static void wani_personal_editor(void) {
    static Session s;
    static WaniUi ui;
    static Memory output;
    MmmUi *m = &ui.common;
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.ui_binding.active = session_ui_wani_bbs();
    s.ui_binding.state = &ui;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = 1;
    m->language = LANGUAGE_EN;
    m->screen = MAIN_SCREEN;
    m->input = INPUT_TITLE;
    ui.returning = 1;
    strcpy(ui.reply_title, "Re: MiXeD");
    mmm_editor_line(&s, (char[]){""});
    assert(!ui.returning && m->input == INPUT_BODY && !strcmp(m->title, ui.reply_title));
    mmm_editor_line(&s, (char[]){"R"});
    mmm_editor_line(&s, (char[]){"\004"});
    assert(m->input == INPUT_EDITOR && !strcmp(m->body, "R\r\n"));
    mmm_editor_line(&s, (char[]){"S"});
    assert(!strcmp(m->pfile, "R\r\n") && strstr((char *)output.data, "Personal file replaced"));
    reset(&output);
    mmm_editor_line(&s, (char[]){"F"});
    assert(strstr((char *)output.data, "Personal file: 3 bytes"));
    mmm_editor_line(&s, (char[]){"R"});
    mmm_editor_line(&s, (char[]){"Y"});
    assert(!strcmp(m->body, "R\r\nR\r\n> R\r\n") && !strcmp(m->pfile, "R\r\n"));
    mmm_editor_line(&s, (char[]){"K"});
    assert(!m->pfile[0]);
    reset(&output);
    mmm_editor_line(&s, (char[]){"Y"});
    assert(strstr((char *)output.data, "Cannot insert personal file"));
    assert(!strcmp(m->body, "R\r\nR\r\n> R\r\n"));
    mmm_editor_line(&s, (char[]){"Q"});
    assert(ui.editor_cancel);
    mmm_editor_line(&s, (char[]){"n"});
    assert(!ui.editor_cancel && m->input == INPUT_EDITOR && *m->body);
    mmm_editor_line(&s, (char[]){"S"});
    mmm_editor_line(&s, (char[]){"q"});
    mmm_editor_line(&s, (char[]){"Y"});
    assert(!ui.editor_cancel && m->input == INPUT_NONE && !*m->body);
    assert(!strcmp(m->pfile, "R\r\nR\r\n> R\r\n"));
    reset(&output);
    wani_line(&s, (char[]){"files"});
    assert(strstr((char *)output.data, "Personal file: 11 / 10240 bytes"));
    assert(!s.core.pending);
}

/* Shortcuts belong to the current directory. Keep the pending operation intact. */
static void wani_service_shortcuts(void) {
    static Session s;
    static Memory output;
    WaniUi *u = calloc(1, sizeof(*u));
    assert(u);
    s.core.user = s.core.active = s.core.pending = 1;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.ui_binding.config = session_ui_default();
    s.ui_binding.active = session_ui_wani_bbs();
    s.ui_binding.state = u;
    u->common.language = LANGUAGE_EN;
    u->common.job = JOB_MAIL;
    u->common.screen = FILER_SCREEN;
    char find[] = "F MiXeD Name", list[] = "l";
    reset(&output);
    wani_line(&s, find);
    assert(u->common.file_action == VAULT_CMD_SEARCH);
    assert(!strcmp(u->common.file_filter, "MiXeD Name"));
    wani_line(&s, list);
    assert(u->common.file_action == VAULT_CMD_IN);
    u->common.screen = MAIL_SCREEN;
    char kill[] = "K 2 confirm", lowercase[] = "k 2 confirm", missing[] = "K 2";
    reset(&output);
    wani_line(&s, kill);
    assert(strstr((char *)output.data, "Request unavailable."));
    reset(&output);
    wani_line(&s, lowercase);
    assert(output.size && !strstr((char *)output.data, "Request unavailable."));
    reset(&output);
    wani_line(&s, missing);
    assert(output.size && !strstr((char *)output.data, "Request unavailable."));
    assert(s.core.pending && u->common.job == JOB_MAIL);
    s.ui_binding.state = NULL;
    free(u);
}

/** A manual change must not consume the pending scan or replace an outstanding job. */
static void busy_sequence_updates(void) {
    static Session s;
    static Memory output;
    static NetCockUi net;
    static WaniUi wani;
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = s.core.pending = 1;
    s.core.previous_login = UINT64_C(4294967297);
    s.core.board = 27;
    const struct {
        int is_net;
        const char *command;
        int valid;
    } cases[] = {{1, "PMOVE T", 1},
                 {1, "PMOVE L", 1},
                 {1, "PMOVE D 2024-02-29", 1},
                 {1, "PMOVE D 2023-02-29", 0},
                 {0, "seqset reset", 1},
                 {0, "seqset 2024-02-29", 1},
                 {0, "seqset 2023-02-29", 0}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        reset(&output);
        s.ui_binding.active = cases[i].is_net ? session_ui_net_cock() : session_ui_wani_bbs();
        s.ui_binding.state = cases[i].is_net ? (void *)&net : (void *)&wani;
        MmmUi *m = mmm_state(&s);
        m->job = JOB_MAIL;
        m->language = LANGUAGE_EN;
        m->screen = MAIN_SCREEN;
        net.until = wani.until = 91;
        char line[32];
        strcpy(line, cases[i].command);
        s.ui_binding.active->line(&s, line, strlen(line));
        assert((strstr((char *)output.data, "Request unavailable") != NULL) == cases[i].valid);
        assert(net.until == 91 && wani.until == 91);
        assert(s.core.board == 27 && s.core.pending && m->job == JOB_MAIL);
    }
}

/** The index maps displayed ordinals to persistent IDs. A continuation
 * outside a requested range must not offer the next page. */
static void wani_reader_pages(void) {
    static Session s;
    static Memory output;
    static WaniUi u;
    static OperationResult r;
    s.ui_binding.config = session_ui_default();
    assert(session_display_configure(&s.ui_binding.config, "resources/default", NULL));
    s.ui_binding.active = session_ui_wani_bbs();
    s.ui_binding.state = &u;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = s.core.pending = 1;
    s.core.board = 7;
    u.common.language = LANGUAGE_EN;
    u.common.job = JOB_MAIL;
    u.mode = WANI_VIEW_MNOTES;
    u.view = WANI_PAGES;
    u.root = 4;
    u.page_ordinal = 9;
    u.range_active = 1;
    u.range_end = 17;
    r.page.kind = OPERATION_PAGE_ARTICLES;
    ArticlePage *page = &r.page.data.articles;
    page->next = 40;
    page->count = 3;
    SessionResultView view = {.status = SESSION_RESULT_OK, .page = &r.page};
    for (int down = 0; down <= 1; down++) {
        u.descending = down;
        page->rows[0] = (ArticleSummary){.id = down ? 39 : 7, .title = "Inside"};
        page->rows[1] = (ArticleSummary){.id = 17, .title = "Boundary"};
        page->rows[2] = (ArticleSummary){.id = down ? 7 : 39, .title = "Outside"};
        reset(&output);
        wani_result(&s, JOB_WANI_PAGE, &r, view);
        assert(u.common.screen == INDEX_SCREEN && !u.common.next && u.page_ordinal == 9);
        assert(u.row_count == 2 && u.row_ids[0] == page->rows[0].id && u.row_ids[1] == 17);
        assert(strstr((char *)output.data, "Inside") && strstr((char *)output.data, "Boundary"));
        assert(!strstr((char *)output.data, "Outside"));
        reset(&output);
        wani_line(&s, (char[]){"10"});
        assert(strstr((char *)output.data, "Request unavailable"));
        reset(&output);
        wani_line(&s, (char[]){"11"});
        assert(strstr((char *)output.data, "Invalid command"));
    }
    u.range_active = 0;
    wani_result(&s, JOB_WANI_PAGE, &r, view);
    assert(u.row_count == 3 && u.common.next == 40);
    u.read_first = 1;
    reset(&output);
    wani_result(&s, JOB_WANI_PAGE, &r, view);
    assert(!u.row_count && u.view == WANI_PAGES && u.root == 4);
    assert(s.core.pending && u.common.job == JOB_MAIL);
    assert(strstr((char *)output.data, "Request unavailable"));
    puts("PASS: WANI-BBS ordinal mapping, bidirectional ranges and busy first-page read");
}

/** A pending operation must not collapse the four case-sensitive scan exits. */
static void wani_scan_exits(void) {
    static Session s;
    static Memory output;
    const struct {
        const char *key;
        int next;
        int mark;
    } cases[] = {{"Q", 1, 1}, {"q", 1, 0}, {"Z", 0, 1}, {"z", 0, 1}, {"!", 1, 1}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        for (int body = 0; body <= 1; body++) {
            memset(&s, 0, sizeof(s));
            reset(&output);
            s.connection.io = (SessionIO){&output, text, NULL, NULL};
            s.connection.columns = 80;
            s.core.active = s.core.user = s.core.pending = 1;
            s.ui_binding.config = session_ui_default();
            s.ui_binding.active = session_ui_wani_bbs();
            WaniUi *u = calloc(1, sizeof(*u));
            assert(u);
            s.ui_binding.state = u;
            u->common.screen = body ? OPEN_SCREEN : INDEX_SCREEN;
            u->common.job = JOB_MAIL;
            u->view = body ? WANI_ARTICLE : WANI_INDEX;
            u->mode = WANI_VIEW_MNOTES;
            u->unread = u->range_active = u->traversal = u->scan_mark = 1;
            u->scan_count = 1;
            u->scan[0] = 42;
            u->until = 100;
            strcpy(u->query, "test");
            char line[8];
            strcpy(line, cases[i].key);
            wani_line(&s, line);
            assert(s.core.pending && u->common.job == JOB_MAIL);
            assert(u->until == (!strcmp(cases[i].key, "z") ? 0u : 100u));
            if (body && (!strcmp(cases[i].key, "Q") || !strcmp(cases[i].key, "q"))) {
                assert(u->view == WANI_ARTICLE && u->common.screen == OPEN_SCREEN);
                assert(!u->unread && u->range_active && !strcmp(u->query, "test"));
                assert(u->traversal && u->scan_mark && !u->scan_at && !u->opening);
            } else {
                assert(u->view == WANI_HOME_BOARD && u->common.screen == BOARD_SCREEN);
                assert(!u->range_active && !*u->query && u->scan_mark == cases[i].mark);
                assert(u->traversal == cases[i].next && u->opening == cases[i].next);
                assert(u->scan_at == (unsigned)cases[i].next && u->unread == cases[i].next);
            }
            free(u);
            s.ui_binding.state = NULL;
        }
    }
}

/** Reset the path even when busy. KTBBS also clears the previous choices. */
static void busy_board_root(void) {
    static Session s;
    static Memory output;
    const struct {
        const SessionUiAdapter *profile;
        const char *command;
    } cases[] = {
        {session_ui_mmm(), "notes"},      {session_ui_mash(), "bbs"},
        {session_ui_mash(), "map"},       {session_ui_ktbbs(), "R"},
        {session_ui_wani_bbs(), "b"},     {session_ui_wani_bbs(), "cd /board"},
        {session_ui_net_cock(), "BREAD"}, {session_ui_net_cock(), "BWRITE"},
        {session_ui_vs(), "B"},           {session_ui_vs(), "B 5"},
        {session_ui_erika_k(), "1"},      {session_ui_erika_k(), "BM"},
        {session_ui_erika_k(), "MA"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const SessionUiAdapter *profile = cases[i].profile;
        memset(&s, 0, sizeof(s));
        reset(&output);
        s.connection.io = (SessionIO){&output, text, NULL, NULL};
        s.connection.columns = 80;
        s.core.active = s.core.user = s.core.pending = 1;
        s.core.board = 27;
        s.ui_binding.config = session_ui_default();
        s.ui_binding.active = profile;
        s.ui_binding.state = calloc(1, profile->state_size);
        assert(s.ui_binding.state);
        MmmUi *m = mmm_state(&s);
        m->screen = MAIN_SCREEN;
        m->job = JOB_MAIL;
        m->depth = 2;
        m->parent = 10;
        m->row_count = 2;
        m->next = 77;
        if (erika_active(&s)) {
            erika_state(&s)->thread_id = 82;
            erika_state(&s)->map = 1;
        }
        char line[32];
        strcpy(line, cases[i].command);
        profile->line(&s, line, strlen(line));
        assert(!m->depth && !m->parent && s.core.board == 27);
        assert(s.core.pending && m->job == JOB_MAIL);
        if (ktbbs_active(&s)) {
            assert(m->screen == NOTES_SCREEN && !m->row_count && !m->next);
        } else {
            assert(m->screen == MAIN_SCREEN && m->row_count == 2 && m->next == 77);
        }
        if (erika_active(&s)) {
            assert(erika_view(&s)->map == !strcmp(cases[i].command, "MA"));
            assert(erika_view(&s)->thread_id == (!strcmp(cases[i].command, "1") ? 82u : 0u));
        }
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
}

/** A pending request does not reverse a completed parent navigation. */
static void board_parent_commands(void) {
    static Session s;
    static Memory output;
    const struct {
        const SessionUiAdapter *profile;
        const char *key;
        KtbbsQuestion question;
    } cases[] = {
        {session_ui_mmm(), ".", KT_READY},       {session_ui_mash(), ".", KT_READY},
        {session_ui_ktbbs(), "0", KT_READY},     {session_ui_ktbbs(), "0", KT_ARTICLE_BOARD},
        {session_ui_big_model(), "0", KT_READY}, {session_ui_wani_bbs(), "cd ..", KT_READY},
        {session_ui_net_cock(), "Q", KT_READY},  {session_ui_vs(), ".", KT_READY},
        {session_ui_erika_k(), "", KT_READY},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const SessionUiAdapter *profile = cases[i].profile;
        memset(&s, 0, sizeof(s));
        reset(&output);
        s.connection.io = (SessionIO){&output, text, NULL, NULL};
        s.connection.columns = 80;
        s.core.active = s.core.user = s.core.pending = 1;
        s.core.board = 14;
        s.ui_binding.config = session_ui_default();
        s.ui_binding.active = profile;
        s.ui_binding.state = calloc(1, profile->state_size);
        assert(s.ui_binding.state);
        MmmUi *m = mmm_state(&s);
        m->screen = ktbbs_active(&s) ? BOARD_SCREEN : NOTES_SCREEN;
        if (ktbbs_active(&s)) {
            ((KtbbsUi *)m)->question = cases[i].question;
        }
        m->parent = 47;
        m->depth = 2;
        m->ancestors[1] = 9;
        char line[32];
        strcpy(line, cases[i].key);
        profile->line(&s, line, strlen(line));
        assert(m->depth == 1 && m->parent == 9 && s.core.board == 14);
        assert(s.core.pending && m->job == JOB_NONE);
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
}

static void erika_file_commands(void) {
    static Session s;
    static ErikaUi ui;
    static Memory output;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = s.core.pending = 1;
    s.ui_binding.active = session_ui_erika_k();
    s.ui_binding.state = &ui;
    MmmUi *m = &ui.shared;
    m->screen = MAIN_SCREEN;
    m->language = LANGUAGE_EN;
    m->job = JOB_MAIL;
    m->service_next = 17;
    strcpy(m->file_path, "TOOLS");
    strcpy(m->requested_path, "old");
    erika_line(&s, (char[]){"UNLOCK Other"});
    assert(m->screen == MAIN_SCREEN && m->input != INPUT_FILE_PASSWORD);
    erika_line(&s, (char[]){"FM Other"});
    assert(m->screen == MAIN_SCREEN && m->service_next == 17);
    erika_line(&s, (char[]){"2"});
    assert(m->screen == FILER_SCREEN && !m->service_next && m->job == JOB_MAIL);
    assert(!strcmp(m->file_path, "TOOLS") && !strcmp(m->requested_path, "old"));
    erika_line(&s, (char[]){"unlock MiXeD"});
    assert(m->input == INPUT_FILE_PASSWORD && !strcmp(m->requested_path, "MiXeD"));
    m->input = INPUT_NONE;
    m->screen = MAIN_SCREEN;
    m->service_next = 23;
    erika_line(&s, (char[]){"fx"});
    assert(m->screen == FILER_SCREEN && m->service_next == 23);
    erika_line(&s, (char[]){"FKILL 0"});
    assert(ui.prompt == ERIKA_IDLE);
    erika_line(&s, (char[]){"FKILL 31"});
    assert(ui.prompt == ERIKA_DELETE_FILE && ui.target == 31 && m->job == JOB_MAIL);
}

/** A forum slot is local. In the index the same digits identify a thread. */
static void erika_board_commands(void) {
    static Session s;
    static ErikaUi ui;
    static Memory output;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = s.core.pending = 1;
    s.core.board = 27;
    s.ui_binding.active = session_ui_erika_k();
    s.ui_binding.state = &ui;
    MmmUi *m = &ui.shared;
    m->language = LANGUAGE_EN;
    m->job = JOB_MAIL;
    m->screen = NOTES_SCREEN;
    m->row_count = 2;
    m->rows[1] = 63;
    assert(!erika_board_line(&s, erika_k_command((char[]){"3"})));
    assert(!erika_board_line(&s, erika_k_command((char[]){"2 extra"})));
    assert(erika_board_line(&s, erika_k_command((char[]){"2"})));
    assert(m->screen == NOTES_SCREEN && s.core.board == 27);
    assert(erika_board_line(&s, erika_k_command((char[]){"00"})));
    assert(m->screen == INDEX_SCREEN && ui.unread);
    assert(!erika_board_line(&s, erika_k_command((char[]){"00"})));
    ui.thread_id = 82;
    ui.thread_board = 27;
    ui.reading = ERIKA_READING_SCAN;
    strcpy(ui.body, "old");
    const char *invalid[] = {"BR 0", "BR 2 3 4", "BR 2 4294967296", "BR 4294967296"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        char line[32];
        strcpy(line, invalid[i]);
        reset(&output);
        assert(erika_board_line(&s, erika_k_command(line)));
        assert(strstr((char *)output.data, "Invalid command"));
        assert(m->screen == INDEX_SCREEN && ui.reading == ERIKA_READING_SCAN);
        assert(ui.thread_id == 82 && !strcmp(ui.body, "old"));
    }
    assert(erika_board_line(&s, erika_k_command((char[]){"2"})));
    assert(m->screen == OPEN_SCREEN && !ui.thread_id && !*ui.body);
    assert(erika_board_line(&s, erika_k_command((char[]){"BR 2 3"})));
    assert(m->screen == OPEN_SCREEN && ui.reading == ERIKA_READING_NONE);
    ui.thread_id = 82;
    ui.thread_board = 11;
    assert(!erika_board_line(&s, erika_k_command((char[]){"APPEND"})));
    ui.thread_board = 27;
    assert(erika_board_line(&s, erika_k_command((char[]){"APPEND"})));
    assert(!erika_board_line(&s, erika_k_command((char[]){"BKILL 0"})));
    assert(ui.prompt == ERIKA_IDLE);
    assert(erika_board_line(&s, erika_k_command((char[]){"BKILL 4"})));
    assert(ui.prompt == ERIKA_DELETE_ARTICLE && ui.target == 4);
    assert(s.core.board == 27 && s.core.pending && m->job == JOB_MAIL);
}

static void erika_board_modes(void) {
    static Session s;
    static Memory output;
    static OperationResult result;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = 1;
    s.core.board = 14;
    s.ui_binding.config = session_ui_default();
    s.ui_binding.active = session_ui_erika_k();
    s.ui_binding.state = calloc(1, s.ui_binding.active->state_size);
    assert(s.ui_binding.state);
    result.page.kind = OPERATION_PAGE_BOARDS;
    ArticleBoardsPage *page = &result.page.data.boards;
    page->count = 1;
    page->rows[0] = (ArticleBoardRow){.id = 41, .title = "General", .depth = 2};
    SessionResultView view = {.status = SESSION_RESULT_OK, .page = &result.page};
    MmmUi *m = mmm_state(&s);
    m->language = LANGUAGE_EN;
    static const struct {
        uint32_t parent;
        int map;
        const char *heading, *label;
    } cases[] = {{0, 0, "Boards / Forums", "[1] General"},
                 {0, 1, "Board map", "[1]     General"},
                 {4, 0, "Forum | Boards", "[1] General"},
                 {4, 1, "Forum | Boards", "[1] General"}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        reset(&output);
        m->job = JOB_BOARDS;
        m->screen = NOTES_SCREEN;
        m->parent = cases[i].parent;
        erika_state(&s)->map = cases[i].map;
        MmmBoardListing listing = mmm_board_listing(&s);
        assert(listing.map == cases[i].map);
        assert(listing.flat == (cases[i].map && !cases[i].parent));
        assert(!listing.track_groups);
        mmm_result(&s, &result, view, 50, 0);
        assert(strstr((char *)output.data, cases[i].heading));
        assert(strstr((char *)output.data, cases[i].label));
        assert(m->row_count == 1 && m->rows[0] == 41 && s.core.board == 14);
    }
    free(s.ui_binding.state);
    s.ui_binding.state = NULL;
}

/** Changing board pages updates selection slots but never selects a board. */
static void board_page_counts(Session *s, Memory *output, OperationResult *result, MmmUi *m) {
    ArticleBoardsPage *page = &result->page.data.boards;
    SessionResultView view = {.status = SESSION_RESULT_OK, .page = &result->page};
    for (int count = 2; count >= 0; count--) {
        reset(output);
        m->job = JOB_BOARDS;
        page->count = (unsigned)count;
        page->next = count ? 77 : 0;
        mmm_result(s, result, view, 50, 0);
        assert(m->job == JOB_NONE && m->parent == 4 && s->core.board == 14);
        assert(!s->core.pending && !s->core.closing);
        if (wwiv_active(s)) {
            assert(wwiv_state(s)->board_next == page->next);
            assert(m->next == 89 && !m->row_count && m->screen == MAIN_SCREEN);
        } else {
            assert(m->row_count == page->count && m->next == page->next);
            for (unsigned row = 0; row < page->count; row++) {
                assert(m->rows[row] == page->rows[row].id);
            }
            assert(m->listed_groups == (net_cock_active(s) && count == 2));
        }
    }
}

static void board_pages(void) {
    static Session s;
    static Memory output;
    static OperationResult result;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.core.active = s.core.user = 1;
    s.core.board = 14;
    s.ui_binding.config = session_ui_default();
    result.page.kind = OPERATION_PAGE_BOARDS;
    ArticleBoardsPage *page = &result.page.data.boards;
    page->rows[0] = (ArticleBoardRow){.id = 41, .title = "General"};
    page->rows[1] = (ArticleBoardRow){.id = 97, .title = "Group", .has_children = 1};
    const SessionUiAdapter *profiles[] = {
        session_ui_mmm(),       session_ui_mash(),     session_ui_ktbbs(),
        session_ui_big_model(), session_ui_wani_bbs(), session_ui_net_cock(),
        session_ui_vs(),        session_ui_wwiv(),     session_ui_erika_k(),
    };
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        s.ui_binding.active = profiles[i];
        s.ui_binding.state = calloc(1, profiles[i]->state_size);
        assert(s.ui_binding.state);
        MmmUi *m = mmm_state(&s);
        m->language = LANGUAGE_EN;
        m->screen = NOTES_SCREEN;
        m->parent = 4;
        m->next = 89;
        if (erika_active(&s)) {
            erika_state(&s)->map = 1;
        }
        MmmBoardListing child = mmm_board_listing(&s);
        assert(!child.flat && child.map == erika_active(&s));
        assert(child.track_groups == net_cock_active(&s));
        m->parent = 0;
        MmmBoardListing root = mmm_board_listing(&s);
        assert(root.flat == (ktbbs_active(&s) || wwiv_active(&s) || erika_active(&s)));
        assert(root.map == child.map && root.track_groups == child.track_groups);
        m->parent = 4;
        board_page_counts(&s, &output, &result, m);
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
    puts("PASS: board page slots, NET-COCK groups and independent WWIV continuation");
}

/* With no helper, valid input reaches the availability notice. An over-limit
 * final digit has a size hint, but another digit makes it a syntax error. */
static void personal_size_notices(void) {
    static Session s;
    static Memory output;
    const SessionUiAdapter *profiles[] = {session_ui_mmm(), session_ui_mash(),
                                          session_ui_wani_bbs()};
    const struct {
        unsigned protocol;
        const char *argument;
        const char *notice;
    } cases[] = {
        {PROTOCOL_XMODEM, "", "Use pfile -b bytes"},
        {PROTOCOL_XMODEM, "0", "ZMODEM is unavailable"},
        {PROTOCOL_XMODEM_1K, "00010240", "ZMODEM is unavailable"},
        {PROTOCOL_XMODEM_SUM, "10241", "Use pfile -b bytes"},
        {PROTOCOL_XMODEM, "102409", "Use pfile -b bytes"},
        {PROTOCOL_XMODEM, "102410", "Invalid command"},
        {PROTOCOL_XMODEM, "10241x", "Invalid command"},
        {PROTOCOL_XMODEM, "-1", "Invalid command"},
        {PROTOCOL_ZMODEM, "0", "Invalid command"},
        {PROTOCOL_YMODEM, "", "ZMODEM is unavailable"},
        {PROTOCOL_TEXT, "x", "cannot receive a personal file"},
    };
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.ui_binding.config = session_ui_default();
    s.core.active = s.core.user = 1;
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        s.ui_binding.active = profiles[i];
        s.ui_binding.state = calloc(1, profiles[i]->state_size);
        assert(s.ui_binding.state);
        mmm_state(&s)->language = LANGUAGE_EN;
        for (size_t j = 0; j < sizeof(cases) / sizeof(cases[0]); j++) {
            reset(&output);
            s.connection.transfer_protocol = cases[j].protocol;
            mmm_pfile_receive(&s, cases[j].argument);
            assert(strstr((char *)output.data, cases[j].notice));
            assert(!s.connection.zmodem_start && !s.core.pending);
        }
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
}

/** Directory lookups keep the selected board separate from the search parent. */
static void board_lookup_fields(void) {
    static Session s;
    static Memory output;
    static WaniUi ui;
    s.ui_binding.config = session_ui_default();
    s.ui_binding.active = session_ui_wani_bbs();
    s.ui_binding.state = &ui;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.core.board = 37;
    char name[82];
    memset(name, 'A', sizeof(name));
    name[80] = 0;
    OperationRequest *q = mmm_board_lookup_request(&s, name, MMM_WANI_DIRECTORY, 81);
    assert(q && q->op == BOARD_WANI && q->action == WANI_RESOLVE && q->number == 81);
    assert(q->board == 37 && !strcmp(q->title, name));
    free(q);
    name[80] = 'Z';
    name[81] = 0;
    assert(!mmm_board_lookup_request(&s, name, MMM_WANI_DIRECTORY, 81));
    assert(!mmm_board_lookup_request(&s, "", MMM_NET_DIRECTORY, 0));
    assert(!mmm_board_lookup_request(&s, "A\tB", MMM_NET_DIRECTORY, 0));
    q = mmm_board_lookup_request(&s, "Mixed", MMM_NET_DIRECTORY, 81);
    assert(q && q->op == BOARD_NET_COCK && q->action == NET_LOOKUP);
    assert(q->board == 37 && !q->number && !strcmp(q->title, "Mixed"));
    free(q);
}

/** Numbered rows choose a persistent ID. Busy submissions preserve the
 * previous target and job. A zero row follows each profile's #0 name path. */
static void busy_board_choice(void) {
    static Session s;
    static Memory output;
    s.ui_binding.config = session_ui_default();
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.core.active = s.core.user = s.core.pending = 1;
    s.core.board = 71;
    const SessionUiAdapter *profiles[] = {session_ui_net_cock(), session_ui_vs(),
                                          session_ui_wani_bbs(), session_ui_big_model()};
    const uint32_t ids[] = {93, UINT32_MAX, 0};
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        const SessionUiAdapter *ui = profiles[i];
        s.ui_binding.active = ui;
        s.ui_binding.state = calloc(1, ui->state_size);
        assert(s.ui_binding.state);
        MmmUi *m = mmm_state(&s);
        for (size_t j = 0; j < sizeof(ids) / sizeof(ids[0]); j++) {
            reset(&output);
            m->screen = NOTES_SCREEN;
            m->parent = 18;
            m->row_count = 1;
            m->rows[0] = ids[j];
            m->board_target = 59;
            m->job = JOB_MAIL;
            m->action = OPEN_POST;
            if (ui == session_ui_net_cock()) {
                NetCockUi *u = s.ui_binding.state;
                u->write_board = 1;
                u->input = NC_BOARD_SELECT;
            }
            char line[] = "1";
            ui->line(&s, line, strlen(line));
            int named = !ids[j] && (ui == session_ui_net_cock() || ui == session_ui_vs());
            assert(m->action == (named ? OPEN_POST : OPEN_BOARD_MENU));
            assert(m->board_target == 59 && m->parent == 18 && s.core.board == 71);
            assert(m->job == JOB_MAIL && s.core.pending);
            if (ui == session_ui_net_cock()) {
                const NetCockUi *u = s.ui_binding.state;
                assert(u->input == NC_IDLE && u->write_board);
            }
        }
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
}

/** A failed catalog submission must not replace the user's board menu.
 * WWIV keeps the current scan. Erika stops reading and clears the thread. */
static void busy_board_catalog(void) {
    static Session s;
    static Memory output;
    static OperationResult result;
    result.page.kind = OPERATION_PAGE_BOARDS;
    result.page.data.boards.next = 77;
    SessionResultView view = {.status = SESSION_RESULT_OK, .page = &result.page};
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.ui_binding.config = session_ui_default();
    s.core.active = s.core.user = s.core.pending = 1;
    s.core.board = 14;
    const SessionUiAdapter *profiles[] = {session_ui_wwiv(), session_ui_erika_k()};
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        s.ui_binding.active = profiles[i];
        s.ui_binding.state = calloc(1, profiles[i]->state_size);
        assert(s.ui_binding.state);
        MmmUi *m = mmm_state(&s);
        m->parent = 4;
        m->row_count = 1;
        m->rows[0] = 19;
        m->next = 31;
        m->screen = MAIN_SCREEN;
        mmm_ui_boards(&s, 31);
        assert(m->screen == MAIN_SCREEN && m->row_count == 1 && m->next == 31);
        reset(&output);
        if (wwiv_active(&s)) {
            WwivUi *u = wwiv_state(&s);
            u->scan = WWIV_SCAN_ALL;
            wwiv_result(&s, JOB_WWIV_SCAN_BOARDS, &result, view);
            assert(u->scan == WWIV_SCAN_ALL && u->scan_page_next == 77);
        } else {
            ErikaUi *u = erika_state(&s);
            u->reading = ERIKA_READING_SCAN;
            u->thread_id = 98;
            assert(erika_board_result(&s, JOB_ERIKA_SCAN_BOARDS, &result, view));
            assert(u->reading == ERIKA_READING_NONE && !u->thread_id);
        }
        assert(output.size && s.core.pending && s.core.board == 14);
        assert(m->parent == 4 && m->row_count == 1 && m->rows[0] == 19 && m->next == 31);
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
}

/* Each UI borrows the authorized scan result only for the callback.
 * Preserve its order when another request is already pending. */
static void scan_board_ids(void) {
    static Session s;
    static Memory output;
    static OperationResult result;
    s.ui_binding.config = session_ui_default();
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    result.page.kind = OPERATION_PAGE_MMM_SCANLIST;
    MmmScanList *list = &result.page.data.mmm_scanlist;
    SessionResultView view = {.status = SESSION_RESULT_OK, .page = &result.page};
    const SessionUiAdapter *profiles[] = {session_ui_net_cock(), session_ui_wani_bbs(),
                                          session_ui_vs(), session_ui_erika_k(), session_ui_wwiv()};
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        reset(&output);
        s.core.active = s.core.user = s.core.pending = 1;
        s.core.board = 7;
        s.ui_binding.active = profiles[i];
        s.ui_binding.state = calloc(1, profiles[i]->state_size);
        assert(s.ui_binding.state);
        mmm_state(&s)->job = JOB_MAIL;
        list->custom = 1;
        list->count = MMM_SCAN_MAX;
        for (unsigned j = 0; j < list->count; j++) {
            list->rows[j].board = 400 - 3 * j;
        }
        const uint32_t *ids;
        if (net_cock_active(&s)) {
            result.service_action = NET_SCAN_WINDOW;
            net_cock_result(&s, JOB_NET_OPERATION, &result, view);
            assert(nc(&s)->scan_count == MMM_SCAN_MAX && nc(&s)->scan_index == 1);
            ids = nc(&s)->scan_boards;
        } else if (wani_active(&s)) {
            wani(&s)->traversal = 1;
            wani_result(&s, JOB_WANI_SCAN, &result, view);
            assert(wani(&s)->scan_count == MMM_SCAN_MAX && !wani(&s)->scan_at);
            ids = wani(&s)->scan;
        } else if (vs_active(&s)) {
            result.service_action = VS_TARGETS;
            vs_result(&s, JOB_VS_SETTING, &result, view);
            assert(vs(&s)->board_count == MMM_SCAN_MAX && vs(&s)->board_at == 1);
            ids = vs(&s)->boards;
        } else if (wwiv_active(&s)) {
            result.service_action = WWIV_SCANLIST_GET;
            wwiv_state(&s)->scan_selected = 1;
            wwiv_result(&s, JOB_WWIV_SETTING, &result, view);
            assert(wwiv_state(&s)->scan_count == MMM_SCAN_MAX && wwiv_state(&s)->scan_index == 1);
            ids = wwiv_state(&s)->scan_boards;
        } else {
            result.service_action = ERIKA_SCAN_LOAD;
            assert(erika_board_result(&s, JOB_ERIKA_SETTINGS, &result, view));
            assert(erika_state(&s)->scan_count == MMM_SCAN_MAX && !erika_state(&s)->scan_at);
            ids = erika_state(&s)->scan_boards;
        }
        memset(list, 0, sizeof(*list));
        for (unsigned j = 0; j < MMM_SCAN_MAX; j++) {
            assert(ids[j] == 400 - 3 * j);
        }
        assert(s.core.pending && mmm_state(&s)->job == JOB_MAIL);
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
    puts("PASS: ordered scan IDs outlive the borrowed page in five adapters");
}

/** Showing configured boards must not start a scan or change the current board. */
static void scan_rows(void) {
    static Session s;
    static Memory output;
    static OperationResult result;
    result.page.kind = OPERATION_PAGE_MMM_SCANLIST;
    MmmScanList *list = &result.page.data.mmm_scanlist;
    list->custom = 1;
    list->count = 2;
    list->rows[0] = (MmmScanBoard){.board = 91, .title = "First-In-Order-0123456789"};
    list->rows[1] = (MmmScanBoard){.board = 4, .title = "Second"};
    SessionResultView view = {.status = SESSION_RESULT_OK, .page = &result.page};
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.ui_binding.config = session_ui_default();
    s.core.active = s.core.user = 1;
    s.core.board = 7;
    const SessionUiAdapter *profiles[] = {session_ui_wwiv(), session_ui_erika_k()};
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        s.ui_binding.active = profiles[i];
        s.ui_binding.state = calloc(1, profiles[i]->state_size);
        assert(s.ui_binding.state);
        mmm_state(&s)->language = LANGUAGE_EN;
        for (unsigned width = 20; width <= 80; width += 60) {
            s.connection.columns = width;
            output.size = 0;
            output.data[0] = 0;
            if (wwiv_active(&s)) {
                result.service_action = WWIV_SCANLIST_GET;
                wwiv_result(&s, JOB_WWIV_SETTING, &result, view);
            } else {
                erika_state(&s)->scan_setting = 1;
                result.service_action = ERIKA_SCAN_LOAD;
                assert(erika_board_result(&s, JOB_ERIKA_SETTINGS, &result, view));
            }
            const char *first = strstr((char *)output.data, "First");
            const char *second = strstr((char *)output.data, "Second");
            assert(first && second && first < second);
            assert((strstr(first, list->rows[0].title) != NULL) == (width == 80));
            assert(!s.core.pending && !s.core.closing && s.core.board == 7);
        }
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
    /* Only the personal list exposes its ordinal, alias and scan mode.
     * The result renderer must not move the selected board or start a scan. */
    s.ui_binding.active = session_ui_mmm();
    s.ui_binding.state = calloc(1, s.ui_binding.active->state_size);
    assert(s.ui_binding.state);
    list->rows[0] =
        (MmmScanBoard){.board = 91, .title = "First", .label = "alpha", .mode = MMM_SCAN_INDEX};
    list->rows[1] = (MmmScanBoard){.board = 4, .title = "Second", .mode = MMM_SCAN_FALLBACK};
    for (int lang = LANGUAGE_JA; lang < LANGUAGE_COUNT; lang++) {
        mmm_state(&s)->language = lang;
        reset(&output);
        assert(mmm_scan_result(&s, JOB_SCANLIST, &result, view.page));
        const char *first = strstr((char *)output.data, "1  #91 @alpha  First -i");
        const char *second = strstr((char *)output.data, "2  #4  Second -x");
        assert(first && second && first < second);
        assert(!s.core.pending && !s.core.closing && s.core.board == 7);
    }
    free(s.ui_binding.state);
    s.ui_binding.state = NULL;
    puts("PASS: WWIV and ERIKA-K preserve scan order and wrap long titles without starting a scan");
}

/* Field placement determines both the actual target and whether a denied
 * board is skipped. In particular board zero is a real scan selection. */
static void news_page_fields(void) {
    static Session s;
    s.core.board = 7;
    for (unsigned mask = 0; mask < 16; mask++) {
        const MmmNewsPage page = {
            .board = mask & 1 ? 93 : 0,
            .cursor = UINT32_MAX,
            .scope = mask & 2 ? ARTICLE_SUBTREE : ARTICLE_ALL,
            .since = UINT64_C(4294967777),
            .until = UINT64_MAX,
            .unread = !!(mask & 4),
            .skip_denied = !!(mask & 8),
            .descending = !!(mask & 2),
        };
        for (int ordered = 0; ordered <= 1; ordered++) {
            MmmNewsMode mode = ordered ? MMM_ORDERED_NEWS : MMM_FILTERED_NEWS;
            OperationRequest *q = mmm_news_request(&s, mode, page);
            assert(q && q->op == BOARD_NOTE_VIEW && q->action == (ordered ? 'S' : 'n'));
            assert(q->board == (ordered ? 7 : page.board));
            assert(q->number == (ordered ? page.board : (uint32_t)page.skip_denied));
            assert(q->scope == (ordered ? page.skip_denied : (int)page.scope));
            assert(q->cursor == page.cursor && q->notes_unread == page.unread);
            assert(q->since == page.since && q->until == page.until);
            assert(q->descending == page.descending);
            assert(s.core.board == 7 && !s.core.pending);
            free(q);
        }
    }
    for (int flat = 0; flat <= 1; flat++) {
        MmmBrowseRange range = {.root = 43, .start = 51, .descending = 1, .unread = 1};
        OperationRequest *q = mmm_browse_request(&s, flat ? BROWSE_FLAT_LIST : BROWSE_READ, range);
        assert(q && q->op == BOARD_NOTE_VIEW && q->action == (flat ? 'F' : 0));
        assert(q->board == 7 && q->number == 43 && q->cursor == 51 && !q->scope);
        assert(q->descending && q->notes_unread && !q->title[0] && !q->since && !q->until);
        free(q);
    }
}

/* The selected board stays put while an ordered scan targets a different
 * board. A busy queue must not overlay the previous page or scan cursor. */
static void busy_news_page(void) {
    static Session s;
    static Memory output;
    const SessionUiAdapter *profiles[] = {session_ui_mmm(), session_ui_mash(),
                                          session_ui_big_model(), session_ui_net_cock()};
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.ui_binding.config = session_ui_default();
    s.core.active = s.core.user = s.core.pending = 1;
    s.core.board = 7;
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        s.ui_binding.active = profiles[i];
        s.ui_binding.state = calloc(1, profiles[i]->state_size);
        assert(s.ui_binding.state);
        MmmUi *m = mmm_state(&s);
        m->screen = INDEX_SCREEN;
        m->language = LANGUAGE_EN;
        m->next = 51;
        m->job = JOB_PREF;
        m->scan.count = 1;
        m->scan.entries[0].board = 93;
        for (int scan = 0; scan <= 1; scan++) {
            reset(&output);
            m->scan.custom = scan;
            if (profiles[i] == session_ui_net_cock()) {
                NetCockUi *u = s.ui_binding.state;
                u->selected = 71;
                u->scanning = scan;
                u->page = NC_LIST_NAMES;
                net_cock_line(&s, (char[]){"B"});
                assert(u->page == NC_LIST_NAMES && !u->direction && u->selected == 71);
            } else if (profiles[i] == session_ui_big_model()) {
                BigModelUi *u = s.ui_binding.state;
                u->list = BIG_MODEL_NEWS;
                u->news_board = 14;
                u->news_cursor = 32;
                big_model_line(&s, (char[]){"L"});
                assert(u->news_cursor == 32 && u->news_board == 14);
            } else {
                mmm_new_page(&s, m->next);
            }
            assert(strstr((char *)output.data, "Request unavailable"));
            assert(!m->scan.at && m->next == 51 && m->job == JOB_PREF);
            assert(s.core.pending && s.core.board == 7 && !s.core.closing);
        }
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
    puts("PASS: busy news pages preserve board and continuation across four adapters");
}

/* An exhausted personal scan must clear stale choices locally. It must
 * never fall through to the default list, even if the worker is busy. */
static void exhausted_scan_targets(void) {
    static Session s;
    static Memory output;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.ui_binding.config = session_ui_default();
    s.core.active = s.core.user = s.core.pending = 1;
    s.core.board = 7;
    const SessionUiAdapter *ui = session_ui_mmm();
    s.ui_binding.active = ui;
    s.ui_binding.state = calloc(1, ui->state_size);
    assert(s.ui_binding.state);
    MmmUi *m = mmm_state(&s);
    m->screen = NEW_SCREEN;
    m->job = JOB_READ;
    m->open_board = 9;
    m->scan = (MmmScanCursor){.custom = 1, .count = 1, .at = 1};
    for (int board = 0; board <= 1; board++) {
        reset(&output);
        m->stream_is_board = board;
        m->row_count = 1;
        m->rows[0] = 73;
        m->service_next = 42;
        mmm_new_page(&s, 18);
        assert(m->row_count == (board ? 1u : 0u));
        assert(m->service_next == (board ? 42u : 0u));
        assert(m->scan.at == 1 && m->job == JOB_READ && s.core.pending);
        assert(s.core.board == 7 && !s.core.closing);
    }
    free(s.ui_binding.state);
    s.ui_binding.state = NULL;
}

/* Exercise the split between reader keys and the following input line
 * without allowing a second request to replace a busy worker's job. */
static void reader_prompts(Session *s, const SessionUiAdapter *ui) {
    MmmUi *m = mmm_state(s);
    m->screen = OPEN_SCREEN;
    m->root = 23;
    m->article = 47;
    ui->key(s, '\'');
    assert(m->input == INPUT_FIND && m->search_responses);
    char query[] = "MiXeD";
    ui->line(s, query, strlen(query));
    assert(m->input == INPUT_NONE && !strcmp(m->search, "MiXeD"));
    assert(m->search_next == 46 && m->browse_root == 23 && m->descending);
    m->number_seen = 9;
    ui->key(s, 'F');
    assert(m->number_seen == 9 && m->search_responses && m->search_next == 46);
    ui->key(s, '"');
    assert(!m->number_seen && m->browse_root == 23 && m->search_next == 46);
    ui->key(s, '~');
    assert(!m->search_next && !m->search_responses && !strcmp(m->search, "MiXeD"));

    ui->key(s, 'b');
    assert(m->input == INPUT_NOTE);
    char note[] = "123";
    ui->line(s, note, strlen(note));
    assert(m->input == INPUT_NONE && m->target == 123 && m->browse == BROWSE_EXACT);
    ui->key(s, '7');
    assert(m->input == INPUT_RESPONSE && m->first_digit == 7);
    char oversized[] = "0000000000";
    ui->line(s, oversized, strlen(oversized));
    assert(m->input == INPUT_NONE && m->target == 123 && m->browse == BROWSE_EXACT);
    ui->key(s, '7');
    char suffix[] = "2";
    ui->line(s, suffix, strlen(suffix));
    assert(m->input == INPUT_NONE && m->target == 72);
    assert(m->browse == BROWSE_RESPONSE && m->browse_root == 23);
    assert(m->job == JOB_READ && s->core.pending);
}

/* A busy worker preserves the pending job while the reader resets its range. */
static void reader_ranges(void) {
    static const struct {
        MmmScreen screen;
        unsigned char key;
        MmmBrowse purpose;
        uint32_t root;
        int descending, unread;
    } cases[] = {
        {INDEX_SCREEN, 8, BROWSE_INDEX, 0, 1, 0},    {INDEX_SCREEN, 'l', BROWSE_READ, 0, 0, 1},
        {OPEN_SCREEN, 'l', BROWSE_READ, 23, 0, 1},   {OPEN_SCREEN, 'L', BROWSE_READ, 0, 0, 1},
        {OPEN_SCREEN, 't', BROWSE_TITLES, 23, 0, 0}, {OPEN_SCREEN, '<', BROWSE_READ, 23, 1, 0},
        {OPEN_SCREEN, '-', BROWSE_READ, 0, 1, 0},    {OPEN_SCREEN, '+', BROWSE_READ, 0, 0, 0},
        {OPEN_SCREEN, '>', BROWSE_READ, 23, 0, 0},   {OPEN_SCREEN, 'j', BROWSE_READ, 0, 0, 0},
        {OPEN_SCREEN, '*', BROWSE_READ, 23, 1, 0},   {INDEX_SCREEN, '*', BROWSE_INDEX, 0, 1, 0},
    };
    static Session s;
    static Memory output;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.ui_binding.config = session_ui_default();
    s.core.active = s.core.user = s.core.pending = 1;
    const SessionUiAdapter *profiles[] = {session_ui_mmm(), session_ui_mash()};
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        const SessionUiAdapter *ui = profiles[i];
        s.ui_binding.active = ui;
        s.ui_binding.state = calloc(1, ui->state_size);
        assert(s.ui_binding.state);
        MmmUi *m = mmm_state(&s);
        m->job = JOB_READ;
        m->root = 23;
        m->article = 47;
        for (size_t j = 0; j < sizeof(cases) / sizeof(cases[0]); j++) {
            reset(&output);
            m->screen = cases[j].screen;
            m->number_seen = 9;
            m->browse_root = 77;
            m->descending = !cases[j].descending;
            m->unread = !cases[j].unread;
            ui->key(&s, cases[j].key);
            assert(m->browse == cases[j].purpose && m->browse_root == cases[j].root);
            assert(m->descending == cases[j].descending && m->unread == cases[j].unread);
            assert(!m->number_seen && m->job == JOB_READ && s.core.pending);
        }
        /* Back from the base note crosses to the previous note. The
         * first base has no predecessor and must not restart the browse. */
        m->screen = OPEN_SCREEN;
        m->article = m->root = 23;
        ui->key(&s, '<');
        assert(m->browse == BROWSE_READ && !m->browse_root && m->descending && !m->unread);
        m->article = m->root = 1;
        m->number_seen = 7;
        ui->key(&s, '<');
        assert(m->number_seen == 7 && m->job == JOB_READ && s.core.pending);
        reset(&output);
        reader_prompts(&s, ui);
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
}

/* Reader keys change only playback. The outstanding read receipt belongs
 * to the stream step and must survive pause, resume and quit. */
static void stream_controls(void) {
    static Session s;
    static Memory output;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.ui_binding.config = session_ui_default();
    s.core.active = s.core.user = 1;
    const SessionUiAdapter *profiles[] = {session_ui_mmm(), session_ui_mash(), session_ui_ktbbs()};
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        const SessionUiAdapter *ui = profiles[i];
        s.ui_binding.active = ui;
        s.ui_binding.state = calloc(1, ui->state_size);
        assert(s.ui_binding.state);
        MmmUi *m = mmm_state(&s);
        int kt = ktbbs_active(&s);
        m->language = LANGUAGE_EN;
        m->screen = NEW_SCREEN;
        m->continuous = m->topics = m->stream_is_board = 1;
        m->stream_seen = 71;
        m->stream_seen_board = 19;
        reset(&output);
        ui->key(&s, kt ? 'n' : ' ');
        assert(m->continuous && !m->stream_paused);
        ui->key(&s, kt ? 3 : 'q');
        assert(!m->continuous && m->stream_paused && m->screen == NEW_SCREEN);
        ui->key(&s, kt ? 'c' : 'Q');
        assert(!m->continuous && m->stream_paused);
        ui->key(&s, kt ? 'Y' : 'C');
        assert(m->continuous && !m->stream_paused);
        ui->key(&s, 'c');
        assert(!m->continuous && m->stream_paused);
        ui->key(&s, kt ? '0' : 4);
        assert(!m->continuous && !m->stream_paused && m->screen == MAIN_SCREEN);
        assert(m->stream_is_board == kt && m->topics == kt);
        assert(m->stream_seen == 71 && m->stream_seen_board == 19 && !s.core.pending);
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
}

/** The KTBBS title view prints one title but retains all IDs on the page. */
/* Lists do not advance the news cursor. An empty traversal page can still
 * carry a continuation, including when the next request cannot be queued. */
static void vs_page_progress(void) {
    static Session s;
    static Memory output;
    static OperationResult result;
    static VsUi ui;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.ui_binding.config = session_ui_default();
    s.ui_binding.active = session_ui_vs();
    s.ui_binding.state = &ui;
    s.core.active = s.core.user = s.core.pending = 1;
    s.core.board = 7;
    ui.common.language = LANGUAGE_EN;
    ui.common.job = JOB_MAIL;
    result.page.kind = OPERATION_PAGE_ARTICLES;
    ArticlePage *page = &result.page.data.articles;
    page->rows[0] = (ArticleSummary){.id = 91, .title = "FirstTitle", .author = "Alice"};
    page->next = 38;
    SessionResultView view = {.status = SESSION_RESULT_OK, .page = &result.page};
    ui.page = VS_LIST;
    for (int filtered = 0; filtered < 2; filtered++) {
        ui.filtered_list = filtered;
        for (unsigned count = 0; count < 2; count++) {
            page->count = count;
            reset(&output);
            vs_result(&s, JOB_VS_PAGE, &result, view);
            const char *notice = (const char *)output.data;
            assert(strstr(notice, "Message titles") && !strstr(notice, "No matching"));
            assert(!!strstr(notice, "#91 Alice  FirstTitle") == !!count);
            assert(!!strstr(notice, "MORE") == !filtered);
            assert(ui.common.next == (filtered ? 0u : 38u) && !ui.continuation);
        }
    }
    ui.page = VS_GROUP;
    ui.scan = ui.related = 1;
    ui.news_current = 44;
    page->count = 0;
    vs_result(&s, JOB_VS_PAGE, &result, view);
    assert(ui.root_cursor == 38 && !ui.group_root && !ui.continuation);
    page->count = 1;
    vs_result(&s, JOB_VS_PAGE, &result, view);
    assert(ui.group_root == 91 && !ui.continuation && ui.news_current == 44);
    ui.page = VS_SELECT;
    page->count = 0;
    page->next = 95;
    vs_result(&s, JOB_VS_PAGE, &result, view);
    assert(ui.root_cursor == 38 && ui.continuation == 95);
    page->count = 1;
    page->rows[0].id = 99;
    vs_result(&s, JOB_VS_PAGE, &result, view);
    assert(ui.continuation == 100 && ui.news_previous == 44 && ui.news_current == 99);
    page->count = page->next = 0;
    vs_result(&s, JOB_VS_PAGE, &result, view);
    assert(ui.scan && ui.root_cursor == 92 && !ui.group_root && !ui.continuation);
    assert(s.core.pending && s.core.board == 7 && ui.common.job == JOB_MAIL);
}

static void article_page_mapping(void) {
    static Session s;
    static Memory output;
    static ArticlePage page;
    s.connection.io = (SessionIO){&output, text, NULL, NULL};
    s.connection.columns = 80;
    s.ui_binding.config = session_ui_default();
    s.core.active = s.core.user = 1;
    s.core.board = 7;
    page.rows[0] = (ArticleSummary){.id = 91, .title = "FirstTitle", .author = "Alice"};
    page.rows[1] = (ArticleSummary){.id = 17, .title = "OtherTitle", .author = "Ben"};
    const SessionUiAdapter *profiles[] = {session_ui_mmm(), session_ui_mash(), session_ui_ktbbs()};
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        s.ui_binding.active = profiles[i];
        s.ui_binding.state = calloc(1, profiles[i]->state_size);
        assert(s.ui_binding.state);
        MmmUi *m = mmm_state(&s);
        m->language = LANGUAGE_EN;
        for (int count = 2; count >= 0; count--) {
            reset(&output);
            page.count = (unsigned)count;
            page.next = count ? 38 : 0;
            if (ktbbs_active(&s)) {
                ktbbs_render_articles(&s, &page, 1);
                assert(m->next == page.next);
                assert(m->screen == (count ? OPEN_SCREEN : INDEX_SCREEN));
                assert(((KtbbsUi *)s.ui_binding.state)->selected_title == (count ? 91u : 0u));
            } else {
                mmm_render_news(&s, &page);
                assert(m->service_next == page.next);
            }
            assert(m->row_count == page.count);
            assert(!count || m->rows[0] == 91);
            assert(count < 2 || m->rows[1] == 17);
            assert(!!strstr((char *)output.data, "FirstTitle") == !!count);
            assert(!!strstr((char *)output.data, "OtherTitle") ==
                   (count == 2 && !ktbbs_active(&s)));
            assert(!s.core.pending && !s.core.closing && s.core.board == 7);
        }
        MmmScanList list = {.custom = 1, .count = 2};
        list.rows[0].board = 7;
        list.rows[1].board = 11;
        mmm_scan_begin(&m->scan, &list);
        page.count = 2;
        page.next = 38;
        if (ktbbs_active(&s)) {
            ((KtbbsUi *)m)->news_at = 1;
        }
        reset(&output);
        mmm_render_news(&s, &page);
        assert(m->service_next == 38 && m->scan.at == 0);
        assert(m->row_count == 2 && m->rows[0] == 91 && m->rows[1] == 17);
        if (ktbbs_active(&s)) {
            assert(!((KtbbsUi *)m)->news_at);
        }
        page.count = 1;
        page.next = 0;
        reset(&output);
        mmm_render_news(&s, &page);
        assert(m->row_count == 1 && m->service_next == 1 && m->scan.at == 1);
        assert(mmm_scan_current(&m->scan) && mmm_scan_current(&m->scan)->board == 11);
        page.count = 0;
        reset(&output);
        mmm_render_news(&s, &page);
        assert(!m->row_count && !m->service_next && !mmm_scan_current(&m->scan));
        assert(!s.core.pending && !s.core.closing && s.core.board == 7);
        free(s.ui_binding.state);
        s.ui_binding.state = NULL;
    }
    puts("PASS: article pages keep visible IDs across title previews and shorter news pages");
}

static void adapter_entry_tests(void) {
    numeric_arguments();
    file_selection_protocol();
    file_news_selection();
    busy_file_pages();
    filer_upload_prompts();
    scoped_article_reads();
    busy_wwiv_reader();
    article_search_limits();
    password_cancellation();
    password_private_prompts();
    adapter_switch_readiness();
    guest_ui_commands();
    account_name_prompts();
    registration_answers();
    adapter_logout_reset();
    service_prompts();
    native_menu_panels();
    hourly_templates();
    session_ui_adapter_test();
    password_prompt_routes();
    chat_exit_routes();
    busy_chat_commands();
    busy_telegram_lines();
    busy_telegram_targets();
    busy_game_selection();
    service_navigation();
    editor_visibility();
    management_visibility();
    management_navigation();
    extension_routes();
    profile_board_position();
    management_commands();
    shared_member_commands();
    busy_note_commands();
    busy_parent_lookup();
    wwiv_upload_answers();
    mail_page_output();
    vault_page_output();
    list_delivery();
    net_management_commands();
    net_reader_keys();
    net_reader_progress();
    net_mail_entry();
    dated_article_lists();
    net_reader_history();
    busy_mail_selection();
    activity_navigation();
    busy_mail_recipient();
    busy_mail_continuation();
    busy_profile_searches();
    failed_job_notices();
    accepted_transfer_notices();
    transfer_preflight_notices();
}

static void linked_session_tests(void) {
    web_view_test();
    web_request_test();
    web_update_test();
    session_connector_test();
    session_transfer_test();
    session_extended_test();
    session_menu_test();
    session_classic_test();
    session_editor_test();
    session_mail_test();
    session_reading_test();
    session_chat_test();
    session_services_test();
    session_vault_test();
    session_results_test();
}

static void localized_report_failures(void) {
    /* Runtime report failures must use the requested language, not raw ERR text. */
    for (int lang = LANGUAGE_JA; lang < LANGUAGE_COUNT; lang++) {
        Ui ui = {.language = (Language)lang, .enabled = 1};
        char output[256];
        const char *expected = lang == LANGUAGE_JA ? "接続一覧を生成できませんでした。"
                                                   : "Unable to generate the connection list.";
        assert(ui_format(&ui, "ERR connection report\r\n", output, sizeof(output)));
        assert(strstr(output, expected) && !strstr(output, "ERR connection report"));
        expected = lang == LANGUAGE_JA ? "ボード設定は保存されました" : "Board settings saved.";
        assert(ui_format(&ui, "ERR vault log storage\r\n", output, sizeof(output)));
        assert(strstr(output, expected) && !strstr(output, "ERR vault log storage"));
        assert(ui_format(&ui, "ERR vault storage\r\n", output, sizeof(output)));
        assert(!strstr(output, expected));
    }
}

static void telnet_negotiation(void) {
    Memory m = {0};
    Telnet t;
    assert(telnet_init(&t, bytes, &m));
    assert(m.size == 18);
    reset(&m);
    const unsigned char nvt[] = {'a', '\n', 'b', '\r', 'c', '\r', '\n', 255};
    const unsigned char expected[] = {'a', '\r', '\n', 'b', '\r', 0, 'c', '\r', '\n', 255, 255};
    assert(telnet_write(&t, nvt, sizeof(nvt)));
    assert(m.size == sizeof(expected) && !memcmp(m.data, expected, m.size));
    reset(&m);
    const unsigned char ack[] = {255, 253, 1, 255, 253, 3, 255, 253, 0,
                                 255, 251, 3, 255, 251, 0, 255, 251, 31};
    feed(&t, ack, sizeof(ack));
    feed(&t, ack, sizeof(ack));
    assert(m.size == 0 && telnet_echo(&t));
    const unsigned char naws[] = {255, 250, 31, 0, 255, 255, 0, 24, 255, 240};
    feed(&t, naws, sizeof(naws));
    assert(t.width == 255 && t.height == 24);
    assert(telnet_write(&t, nvt, sizeof(nvt)));
    assert(m.size == sizeof(nvt) + 1);
    reset(&m);
    const unsigned char reject[] = {255, 253, 99, 255, 251, 99};
    feed(&t, reject, sizeof(reject));
    assert(m.size == 6);
    feed(&t, reject, sizeof(reject));
    assert(m.size == 6);
    reset(&m);
    const unsigned char noecho[] = {255, 254, 1};
    feed(&t, noecho, sizeof(noecho));
    assert(!telnet_echo(&t) && m.size == 3);
    feed(&t, noecho, sizeof(noecho));
    assert(m.size == 3);
    unsigned char b = 0;
    assert(telnet_receive(&t, 255, &b) == 0);
    assert(telnet_receive(&t, 255, &b) == TN_DATA && b == 255);
    puts("PASS: Telnet negotiation, duplicate suppression, NAWS escaping, NVT/binary output");
}

static void terminal_line_input(void) {
    Memory m = {0};
    Terminal term;
    reset(&m);
    assert(terminal_init(&term, TERMINAL_PLAIN, bytes, &m));
    const unsigned char input[] = "ECHO 日\177本\r";
    int r = 0;
    for (size_t i = 0; i < sizeof(input) - 1; i++) {
        r = terminal_receive(&term, input[i], 0);
    }
    assert(r == 1 && !strcmp(term.line, "ECHO 本"));
    terminal_clear(&term);
    assert(terminal_receive(&term, 0, 0) == 0 && term.size == 0);
    reset(&m);
    const unsigned char password[] = "hidden-secret\b!\n";
    for (size_t i = 0; i < sizeof(password) - 1; i++) {
        r = terminal_receive(&term, password[i], 1);
    }
    assert(r == 1 && !strcmp(term.line, "hidden-secre!"));
    assert(m.size == 2 && !memcmp(m.data, "\r\n", 2));
    terminal_clear(&term);
    for (size_t i = 0; i < sizeof(term.line); i++) {
        assert(term.line[i] == 0);
    }
    assert(terminal_init(&term, TERMINAL_RAW, bytes, &m));
    for (int i = 0; i < INPUT_LINE_MAX; i++) {
        assert(terminal_receive(&term, 'a', 0) == 0);
    }
    assert(terminal_receive(&term, '\r', 0) == 0 && terminal_receive(&term, '\n', 0) == 1 &&
           term.size == INPUT_LINE_MAX);
    terminal_clear(&term);
    m.fail = 1;
    assert(!terminal_write(&term, (const unsigned char *)"x", 1));
    m.fail = 0;
    puts(
        "PASS: plain terminal adapter, UTF-8 erase, secret input, cleansing and raw maximum-length CRLF boundary");
}

static void session_language_and_timers(void) {
    Memory m = {0};
    Session s;
    SessionIO io = {&m, text, NULL, NULL};
    reset(&m);
    SessionUiConfig profiles = session_ui_default();
    assert(session_ui_configure(&profiles, "ALL", "mmm", "rtbbs,mmm"));
    assert(session_init_ui(&s, io, 76, 2, 1, 1, 0, LANGUAGE_EN, &profiles));
    s.core.user = 1;
    s.core.admin = 1;
    assert(session_line(&s, "setsequencer reset", 18, 10) && mmm_view(&s)->sequence_override);
    assert(session_line(&s, "logout", 6, 11) && !s.core.user && !mmm_view(&s)->sequence_override);
    s.core.user = 2;
    s.core.admin = 1;
    assert(session_ui_select(&s, "rtbbs") == SESSION_UI_SELECTED);
    assert(session_line(&s, "RAW", 3, 12) && !rtbbs(&s)->presentation.ui.enabled);
    reset(&m);
    assert(session_line(&s, "RESETPASS invalid", 17, 12) && strstr((char *)m.data, "ERR command"));
    session_dispose(&s);
    reset(&m);
    session_init(&s, io, 77, 2, 0, 0, 1, LANGUAGE_EN);
    assert(strstr((char *)m.data, "Liner notes"));
    reset(&m);
    assert(session_line(&s, "LANG ja", 7, 10));
    assert(strstr((char *)m.data, "表示言語"));
    assert(session_line(&s, "WAIT 100", 8, 20));
    assert(!session_ready(&s));
    assert(!session_line(&s, "PING", 4, 21));
    session_tick(&s, 119);
    assert(!session_ready(&s));
    session_tick(&s, 120);
    assert(session_ready(&s));
    BoardResult result = {0};
    result.session = 76;
    result.slot = 2;
    result.selected = 123;
    session_result(&s, &result, 121);
    assert(s.core.current == 0);
    reset(&m);
    assert(session_line(&s, "PING", 4, 122));
    assert(strstr((char *)m.data, "PONG"));
    m.fail = 1;
    session_line(&s, "PING", 4, 123);
    assert(!s.core.active);
    session_dispose(&s);
    puts(
        "PASS: transport-free session supports menus, language, timer, stale completion rejection and output failure");
    m.fail = 0;
}

static void session_revocation(void) {
    Memory m = {0};
    Session s;
    SessionIO io = {&m, text, NULL, NULL};
    BoardResult result;
    reset(&m);
    session_init(&s, io, 88, 3, 1, 1, 0, LANGUAGE_EN);
    s.core.user = 2;
    s.core.user_epoch = 4;
    rtbbs(&s)->editor.editing = 1;
    s.core.pending = 1;
    s.core.wake = 9999;
    strcpy(rtbbs(&s)->editor.draft.body, "unsaved text");
    rtbbs(&s)->editor.undo_available = 1;
    strcpy(rtbbs(&s)->editor.undo_title, "old title");
    strcpy(rtbbs(&s)->editor.undo_body, "old body");
    session_revoke(&s);
    assert(s.core.closing && !s.core.user && !rtbbs(&s)->editor.editing && !s.core.pending &&
           !s.core.wake);
    assert(!rtbbs(&s)->editor.undo_available);
    for (size_t i = 0; i < sizeof(rtbbs(&s)->editor.undo_title); i++) {
        assert(!rtbbs(&s)->editor.undo_title[i]);
    }
    for (size_t i = 0; i < sizeof(rtbbs(&s)->editor.undo_body); i++) {
        assert(!rtbbs(&s)->editor.undo_body[i]);
    }
    for (size_t i = 0; i < sizeof(rtbbs(&s)->editor.draft); i++) {
        assert(((unsigned char *)&rtbbs(&s)->editor.draft)[i] == 0);
    }
    memset(&result, 0, sizeof(result));
    result.session = 88;
    result.slot = 3;
    result.auth = 2;
    result.user_epoch = 4;
    memset(&result.feedback, 0, sizeof(result.feedback));
    strcpy(result.text, "LOGGED IN bob\r\n");
    session_result(&s, &result, 125);
    assert(s.core.closing && !s.core.user && !session_ready(&s));
    assert(!strstr((char *)m.data, "LOGGED IN"));
    session_dispose(&s);
    puts(
        "PASS: transport-free revocation clears drafts/timers and rejects delayed authentication completion");
}

static void password_change_routes(void) {
    Memory m = {0};
    Session s;
    SessionIO io = {&m, text, NULL, NULL};
    BoardResult result;
    reset(&m);
    session_init(&s, io, 99, 4, 1, 1, 0, LANGUAGE_EN);
    s.core.user = 2;
    s.core.user_epoch = 4;
    assert(session_line(&s, "PASSWD", 6, 2000) && session_secret(&s));
    assert(session_line(&s, "old-secret-123", 14, 2001));
    assert(session_line(&s, "new-secret-123", 14, 2002));
    assert(session_secret(&s));
    session_revoke(&s);
    for (size_t i = 0; i < sizeof(rtbbs(&s)->auth.old_password); i++) {
        assert(!rtbbs(&s)->auth.old_password[i] && !rtbbs(&s)->auth.new_password[i]);
    }
    session_dispose(&s);
    reset(&m);
    session_init(&s, io, 100, 4, 1, 1, 0, LANGUAGE_EN);
    s.core.user = 2;
    s.core.user_epoch = 4;
    memset(&result, 0, sizeof(result));
    result.session = 100;
    result.slot = 4;
    result.password_changed = 1;
    result.account_user = 2;
    result.account_epoch = 5;
    memset(&result.feedback, 0, sizeof(result.feedback));
    strcpy(result.text, "PASSWORD CHANGED\r\n");
    session_result(&s, &result, 3000);
    assert(s.core.user == 2 && s.core.user_epoch == 5 && session_ready(&s));
    session_dispose(&s);
    puts(
        "PASS: password change is transport-independent; revocation clears secrets and success advances session epoch");
}

static void session_paging_dimensions(void) {
    Memory m = {0};
    Session s;
    SessionIO io = {&m, text, NULL, NULL};
    BoardResult result;
    reset(&m);
    session_init(&s, io, 101, 4, 1, 1, 1, LANGUAGE_EN);
    session_dimensions(&s, 241, 101);
    assert(s.connection.columns == 80 && s.connection.rows == 24);
    session_dimensions(&s, 240, 100);
    assert(s.connection.columns == 240 && s.connection.rows == 100);
    assert(session_uppercase(&s, "lang ", 5));
    rtbbs(&s)->auth.password_mode = 1;
    assert(!session_uppercase(&s, "lang ", 5));
    rtbbs(&s)->auth.password_mode = 0;
    rtbbs(&s)->editor.editing = 1;
    assert(!session_uppercase(&s, "MiXeD", 5));
    assert(session_uppercase(&s, "/editor ", 8));
    rtbbs(&s)->editor.editor_line = 1;
    assert(session_uppercase(&s, "l3-5", 4));
    rtbbs(&s)->editor.editor_input = 1;
    assert(!session_uppercase(&s, "body", 4));
    rtbbs(&s)->editor.editing = rtbbs(&s)->editor.editor_line = rtbbs(&s)->editor.editor_input = 0;
    strcpy(rtbbs(&s)->presentation.page, "held");
    assert(!session_uppercase(&s, "lang ", 5));
    rtbbs(&s)->presentation.page[0] = 0;
    session_dimensions(&s, 20, 5);
    assert(s.connection.columns == 20 && s.connection.rows == 5);
    session_line(&s, "PAGER ON", 8, 4000);
    memset(&result, 0, sizeof(result));
    result.session = 101;
    result.slot = 4;
    memset(&result.feedback, 0, sizeof(result.feedback));
    strcpy(
        result.text,
        "ARTICLE 1 PARENT 0 AUTHOR guest\r\nTITLE test\r\nBODY 21\r\none\r\ntwo\r\nthree\r\nfour\r\nEND\r\n");
    session_result(&s, &result, 4001);
    assert(rtbbs(&s)->presentation.page[0]);
    session_revoke(&s);
    assert(!rtbbs(&s)->presentation.page[0] && !rtbbs(&s)->presentation.page_offset &&
           s.core.closing);
    session_dispose(&s);
    puts(
        "PASS: adapter-supplied dimensions control paging and revocation clears retained article text");
}

static void binary_io_deadlines(void) {
    Memory m = {0};
    Session s;
    SessionIO io = {&m, text, NULL, NULL};
    Terminal term;
    reset(&m);
    assert(terminal_init(&term, TERMINAL_RAW, bytes, &m));
    terminal_set_binary(&term, 1);
    for (int i = 0; i < 256; i++) {
        unsigned char decoded = 0;
        assert(terminal_binary_receive(&term, (unsigned char)i, &decoded) == 1);
        assert(decoded == i);
    }
    terminal_set_binary(&term, 0);
    reset(&m);
    session_init(&s, io, 102, 4, 1, 1, 0, LANGUAGE_EN);
    s.connection.binary = 1;
    s.connection.binary_reader.deadline = 60000;
    session_tick(&s, 59999);
    assert(s.core.active);
    session_tick(&s, 60000);
    assert(!s.core.active);
    session_dispose(&s);
    reset(&m);
    session_init(&s, io, 103, 4, 1, 1, 0, LANGUAGE_EN);
    s.connection.binary = 1;
    assert(!session_binary_byte(&s, '~', 100));
    session_tick(&s, 15099);
    assert(s.core.active);
    session_tick(&s, 15100);
    assert(!s.core.active);
    session_dispose(&s);
    puts(
        "PASS: all raw terminal bytes preserved; binary idle and partial-frame deadlines enforced");
}

static void partial_connector_blocks(void) {
    Memory m = {0};
    Session s;
    SessionIO io = {&m, text, NULL, NULL};
    reset(&m);
    session_init(&s, io, 114, 4, 1, 1, 0, LANGUAGE_EN);
    assert(connector_block_begin(&s.connection.connector_block, CONNECTOR_FILE_BLOCK, 4, 100) == 1);
    assert(!connector_block_append(&s.connection.connector_block, "ab", 2));
    session_tick(&s, 60099);
    assert(s.core.active && s.connection.connector_block.data);
    session_tick(&s, 60100);
    assert(!s.core.active && !s.connection.connector_block.data);
    session_dispose(&s);
    reset(&m);
    session_init(&s, io, 115, 4, 1, 1, 0, LANGUAGE_EN);
    assert(connector_block_begin(&s.connection.connector_block, CONNECTOR_LINK_BLOCK, 4, 100) == 1);
    session_dispose(&s);
    assert(!s.core.active && !s.connection.connector_block.data);
    puts("PASS: connector partial-block timeout and disposal release session-owned buffers");
}

static void deferred_mail_delivery(void) {
    Memory m = {0};
    Session s;
    SessionIO io = {&m, text, NULL, NULL};
    reset(&m);
    session_init(&s, io, 104, 4, 1, 1, 1, LANGUAGE_EN);
    s.core.user = 2;
    reset(&m);
    s.connection.binary = 1;
    s.connection.binary_menu = 1;
    rtbbs(&s)->presentation.ui.enabled = 0;
    s.connection.binary_reader.deadline = 60000;
    session_mail_arrived(&s, 2);
    session_mail_arrived(&s, 2);
    session_tick(&s, 100);
    assert(m.size == 0 && rtbbs(&s)->conversation.notifications.mail.arrivals == 2);
    s.connection.binary = 0;
    rtbbs(&s)->presentation.ui.enabled = 1;
    rtbbs(&s)->auth.password_mode = 1;
    session_tick(&s, 101);
    assert(m.size == 0);
    rtbbs(&s)->auth.password_mode = 0;
    rtbbs(&s)->editor.editing = 1;
    session_tick(&s, 102);
    assert(m.size == 0);
    rtbbs(&s)->editor.editing = 0;
    s.connection.zmodem = 1;
    session_tick(&s, 102);
    assert(m.size == 0 && !session_ready(&s));
    s.connection.zmodem = 0;
    strcpy(rtbbs(&s)->presentation.page, "pending page");
    session_tick(&s, 103);
    assert(m.size == 0);
    rtbbs(&s)->presentation.page[0] = 0;
    s.core.pending = 1;
    session_tick(&s, 104);
    assert(m.size == 0);
    s.core.pending = 0;
    rtbbs(&s)->conversation.chatting = 1;
    session_tick(&s, 105);
    assert(m.size == 0);
    rtbbs(&s)->conversation.chatting = 0;
    session_mail_notify(&s, 2, 1, 1);
    assert(!rtbbs(&s)->conversation.notifications.mail.arrivals &&
           rtbbs(&s)->conversation.notifications.mail.denied);
    session_mail_arrived(&s, 2);
    assert(!rtbbs(&s)->conversation.notifications.mail.arrivals);
    session_mail_notify(&s, 2, 0, 0);
    assert(rtbbs(&s)->conversation.notifications.mail.denied);
    session_mail_notify(&s, 3, 0, 2);
    assert(rtbbs(&s)->conversation.notifications.mail.denied);
    session_mail_notify(&s, 2, 0, 2);
    assert(!rtbbs(&s)->conversation.notifications.mail.denied);
    session_mail_arrived(&s, 2);
    session_mail_arrived(&s, 2);
    session_tick(&s, 106);
    assert(strstr((char *)m.data, "2 new mail message(s) arrived") &&
           !rtbbs(&s)->conversation.notifications.mail.arrivals);
    reset(&m);
    session_tick(&s, 107);
    assert(m.size == 0);
    session_mail_arrived(&s, 3);
    assert(!rtbbs(&s)->conversation.notifications.mail.arrivals);
    session_mail_arrived(&s, 2);
    session_revoke(&s);
    assert(!rtbbs(&s)->conversation.notifications.mail.arrivals);
    session_dispose(&s);
    reset(&m);
    session_init(&s, io, 105, 4, 1, 1, 0, LANGUAGE_EN);
    s.core.user = 2;
    reset(&m);
    session_mail_arrived(&s, 2);
    session_tick(&s, 108);
    assert(m.size == 0 && !rtbbs(&s)->conversation.notifications.mail.arrivals);
    session_dispose(&s);
    puts(
        "PASS: deferred mail arrival preserves binary/password/editor/page/worker/chat states, aggregates once, isolates recipient/raw mode and clears on revocation");
}

static void announcement_order(void) {
    Memory m = {0};
    Session s;
    SessionIO io = {&m, text, NULL, NULL};
    for (unsigned mode = 0; mode < 6; mode++) {
        reset(&m);
        session_init(&s, io, 106 + mode, 4, 1, 1, 1, LANGUAGE_EN);
        s.core.user = 2;
        reset(&m);
        s.connection.door = mode == 0;
        s.connection.binary = mode == 1;
        s.connection.zmodem = mode == 2;
        rtbbs(&s)->auth.password_mode = mode == 3;
        s.core.pending = mode == 4;
        if (mode == 5) {
            strcpy(rtbbs(&s)->presentation.page, "retained page");
        }
        s.connection.binary_reader.deadline = 60000;
        session_announce(&s, "deferred administrator notice");
        session_mail_arrived(&s, 2);
        session_tick(&s, 100);
        assert(!m.size && rtbbs(&s)->conversation.notifications.mail.arrivals == 1);
        s.connection.door = s.connection.binary = s.connection.zmodem =
            rtbbs(&s)->auth.password_mode = s.core.pending = 0;
        rtbbs(&s)->presentation.page[0] = 0;
        session_tick(&s, 101);
        char *admin = strstr((char *)m.data, "deferred administrator notice");
        char *mail = strstr((char *)m.data, "1 new mail message(s) arrived");
        assert(admin && mail && admin < mail &&
               !rtbbs(&s)->conversation.notifications.mail.arrivals);
        reset(&m);
        session_tick(&s, 102);
        assert(!m.size);
        session_dispose(&s);
    }
    reset(&m);
    session_init(&s, io, 112, 4, 1, 1, 1, LANGUAGE_EN);
    s.core.user = 2;
    reset(&m);
    rtbbs(&s)->editor.editing = 1;
    session_announce(&s, "editor notice");
    session_mail_arrived(&s, 2);
    session_tick(&s, 100);
    assert(strstr((char *)m.data, "editor notice") && !strstr((char *)m.data, "new mail") &&
           rtbbs(&s)->conversation.notifications.mail.arrivals == 1);
    session_dispose(&s);
    reset(&m);
    session_init(&s, io, 113, 4, 1, 1, 1, LANGUAGE_EN);
    s.core.user = 2;
    reset(&m);
    session_announce(&s, "failed notice");
    session_mail_arrived(&s, 2);
    m.fail = 1;
    session_tick(&s, 100);
    assert(!s.core.active && !m.size && rtbbs(&s)->conversation.notifications.mail.arrivals == 1 &&
           !*rtbbs(&s)->conversation.notifications.announcements);
    m.fail = 0;
    session_dispose(&s);
    puts(
        "PASS: announcement blockers, delivery order, editor distinction, no replay and failed-output isolation");
}

static void connector_authorization(void) {
    Memory m = {0};
    Session s;
    SessionIO io = {&m, text, NULL, NULL};
    const char *marker = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    char wire[256];
    reset(&m);
    session_init(&s, io, 120, 4, 1, 1, 0, LANGUAGE_EN);
    reset(&m);
    snprintf(wire, sizeof(wire), "CONNECTOR OPEN %s", marker);
    assert(session_line(&s, wire, strlen(wire), 100));
    assert(!strcmp(s.connection.connector_token, marker) &&
           strstr((char *)m.data, "CONNECTOR READY 1"));
    reset(&m);
    assert(session_line(&s, "LINKSNAP 1", 10, 101));
    assert(strstr((char *)m.data, "ERR link denied") && !s.core.pending);
    snprintf(wire, sizeof(wire), "CONNECTOR BLOCK %s 4", marker);
    reset(&m);
    assert(session_line(&s, wire, strlen(wire), 102));
    assert(strstr((char *)m.data, "ERR vault syntax") && !s.connection.connector_block.data);
    rtbbs(&s)->editor.editing = 1;
    rtbbs(&s)->auth.password_mode = 1;
    snprintf(wire, sizeof(wire), "CONNECTOR SYNC %s 0123456789abcdef0123456789abcdef", marker);
    reset(&m);
    assert(session_line(&s, wire, strlen(wire), 103));
    assert(strstr((char *)m.data, "CONNECTOR STATE") &&
           strstr((char *)m.data, "\"password_mode\":1") && rtbbs(&s)->editor.editing &&
           rtbbs(&s)->auth.password_mode == 1 && !s.core.pending);
    rtbbs(&s)->auth.password_mode = 0;
    snprintf(wire, sizeof(wire), "CONNECTOR LITERAL %s", marker);
    reset(&m);
    assert(session_line(&s, wire, strlen(wire), 104));
    assert(s.connection.connector_literal && strstr((char *)m.data, "CONNECTOR LITERAL READY"));
    rtbbs(&s)->editor.editing = 0;
    reset(&m);
    assert(session_line(&s, "unused text", 11, 105));
    assert(!s.connection.connector_literal && strstr((char *)m.data, "ERR connector editor state"));
    session_dispose(&s);
    puts(
        "PASS: negotiated connector leaves unauthenticated LINK/BLOCK denied, SYNC read-only during secret input, literal state rechecked");
}

static void draft_editor_history(void) {
    Memory m = {0};
    Session s;
    SessionIO io = {&m, text, NULL, NULL};
    reset(&m);
    session_init(&s, io, 121, 4, 1, 1, 0, LANGUAGE_EN);
    s.core.user = 2;
    rtbbs(&s)->editor.editing = 1;
    rtbbs(&s)->editor.editor_line = 1;
    rtbbs(&s)->editor.editor_numbers = 1;
    rtbbs(&s)->editor.editor_at = 1;
    rtbbs(&s)->editor.draft.op = 'p';
    strcpy(rtbbs(&s)->editor.draft.title, "Title");
    strcpy(rtbbs(&s)->editor.draft.body, "One\r\nTwo\r\n");
    reset(&m);
    assert(session_line(&s, "/replace 1 Mixed Case", strlen("/replace 1 Mixed Case"), 200));
    assert(!strcmp(rtbbs(&s)->editor.draft.body, "Mixed Case\r\nTwo\r\n") &&
           strstr((char *)m.data, "DRAFT LINE REPLACED"));
    reset(&m);
    assert(session_line(&s, "/undo", 5, 201));
    assert(!strcmp(rtbbs(&s)->editor.draft.body, "One\r\nTwo\r\n"));
    reset(&m);
    assert(session_line(&s, "/LINES", 6, 202));
    assert(strstr((char *)m.data, "DRAFT LINES 2") && strstr((char *)m.data, "LINE 2 Two"));
    reset(&m);
    assert(session_line(&s, "L2", 2, 202));
    assert(strstr((char *)m.data, "2 Two\r\n"));
    reset(&m);
    assert(session_line(&s, "S1-2", 4, 203));
    assert(rtbbs(&s)->editor.editor_input == 4 && rtbbs(&s)->reading.search_last == 2);
    reset(&m);
    assert(session_line(&s, "Two", 3, 204));
    assert(!rtbbs(&s)->editor.editor_input && strstr((char *)m.data, "2 Two\r\n") &&
           strstr((char *)m.data, "Matches: 1"));
    reset(&m);
    assert(session_line(&s, "D2", 2, 205));
    assert(!strcmp(rtbbs(&s)->editor.draft.body, "One\r\n"));
    assert(session_line(&s, "/undo", 5, 206));
    assert(!strcmp(rtbbs(&s)->editor.draft.body, "One\r\nTwo\r\n"));
    assert(session_line(&s, "E1", 2, 207));
    assert(rtbbs(&s)->editor.editor_input == 2);
    assert(session_line(&s, "Replacement", 11, 208));
    assert(!rtbbs(&s)->editor.editor_input &&
           !strcmp(rtbbs(&s)->editor.draft.body, "Replacement\r\nTwo\r\n"));
    assert(session_line(&s, "0", 1, 209));
    assert(rtbbs(&s)->editor.editor_confirm && rtbbs(&s)->editor.editing);
    assert(session_line(&s, "E", 1, 210));
    assert(!rtbbs(&s)->editor.editor_confirm && rtbbs(&s)->editor.editing && !s.core.pending);
    session_dispose(&s);
    puts(
        "PASS: Session preserves draft case, Undo, ranged listing, prompted search, line replacement and return from write confirmation");
}

static void batch_transfer_receipts(void) {
    Memory m = {0};
    Session s;
    SessionIO io = {&m, text, NULL, NULL};
    BoardResult result;
    reset(&m);
    session_init(&s, io, 122, 4, 1, 1, 0, LANGUAGE_EN);
    reset(&m);
    assert(session_line(&s, "BATCH ADD 10", 12, 300));
    assert(!rtbbs(&s)->files.batch.count && strstr((char *)m.data, "ERR login required"));
    s.core.user = 2;
    reset(&m);
    assert(session_line(&s, "BATCH ADD 10", 12, 301));
    assert(session_line(&s, "BATCH ADD 20", 12, 302));
    assert(rtbbs(&s)->files.batch.count == 2);
    s.connection.zmodem_receive = 10;
    session_transfer_receipt(&s, 10);
    assert(!rtbbs(&s)->files.batch.done[0]);
    s.connection.zmodem_receive = 2;
    session_transfer_receipt(&s, 10);
    session_transfer_receipt(&s, 0);
    assert(rtbbs(&s)->files.batch.done[0] && !rtbbs(&s)->files.batch.done[1]);
    session_zmodem_finish(&s, 0, 0, 0, 0);
    assert(rtbbs(&s)->files.batch.done[0] && !rtbbs(&s)->files.batch.done[1]);
    reset(&m);
    assert(session_line(&s, "BATCH LIST", 10, 303));
    assert(strstr((char *)m.data, "BATCH FILE 10 DONE") &&
           strstr((char *)m.data, "BATCH FILE 20 PENDING"));
    assert(session_line(&s, "BATCH REMOVE 10", 15, 304));
    assert(session_line(&s, "BATCH ADD 10", 12, 305));
    assert(!rtbbs(&s)->files.batch.done[1]);
    memset(&result, 0, sizeof(result));
    result.session = 121;
    result.slot = 4;
    memset(&result.feedback, 0, sizeof(result.feedback));
    result.feedback.batch_match = 1;
    result.feedback.count = 2;
    result.feedback.ids[0] = 30;
    result.feedback.ids[1] = 40;
    strcpy(result.text, "BATCHMATCH 30 40\r\n");
    session_result(&s, &result, 306);
    assert(rtbbs(&s)->files.batch.ids[0] == 20); /* old connection result ignored */
    result.session = 122;
    session_result(&s, &result, 307);
    assert(rtbbs(&s)->files.batch.count == 2 && rtbbs(&s)->files.batch.ids[0] == 30 &&
           !rtbbs(&s)->files.batch.done[0]);
    uint32_t copy_id;
    assert(batch_copy_begin(&rtbbs(&s)->files.batch, "tools", &copy_id) == 1);
    rtbbs(&s)->files.batch_copying = 1;
    memset(&result.feedback, 0, sizeof(result.feedback));
    result.feedback.failed = 1;
    strcpy(result.text, "ERR file copy\r\n");
    session_result(&s, &result, 308);
    assert(!rtbbs(&s)->files.batch_copying && !rtbbs(&s)->files.batch.copied[0]);
    session_revoke(&s);
    assert(!rtbbs(&s)->files.batch.count && !rtbbs(&s)->files.batch.copy_path[0]);
    session_dispose(&s);
    puts(
        "PASS: Session batch auth, individual transfer receipts, partial failure retention, remove/re-add, stale result rejection, copy failure and revocation");
}

static void check_scan_completion(Session *s, Memory *m, BoardResult *result) {
    reset(m);
    assert(session_line(s, "CHECKMODE AUTO", 14, 405));
    assert(rtbbs(s)->reading.check.automatic);
    strcpy(rtbbs(s)->reading.check.key, "42:2");
    rtbbs(s)->reading.check.board = 42;
    rtbbs(s)->reading.check.scope = 2;
    check_traversal_begin(&rtbbs(s)->reading.check, 0, 100, 200);
    rtbbs(s)->reading.check.pending = 1;
    memset(result, 0, sizeof(*result));
    result->session = 123;
    result->slot = 4;
    memset(&result->feedback, 0, sizeof(result->feedback));
    result->feedback.page_found = 1;
    result->feedback.page_next = 19;
    strcpy(result->text, "END NEXT 19\r\n");
    session_result(s, result, 406);
    assert(rtbbs(s)->reading.check.cursor == 19 && !rtbbs(s)->reading.check.finished &&
           rtbbs(s)->reading.check.until == 200);
    reset(m);
    assert(session_line(s, "CHECK DONE", 10, 407));
    assert(strstr((char *)m->data, "ERR finish CHECK NEXT first") &&
           !rtbbs(s)->reading.check.committing);
    rtbbs(s)->reading.check.pending = 1;
    memset(&result->feedback, 0, sizeof(result->feedback));
    result->feedback.page_found = 1;
    result->feedback.page_next = 0;
    strcpy(result->text, "END NEXT 0\r\n");
    session_result(s, result, 408);
    assert(rtbbs(s)->reading.check.finished);
    rtbbs(s)->reading.check.committing = 1;
    memset(&result->feedback, 0, sizeof(result->feedback));
    result->feedback.failed = 1;
    strcpy(result->text, "ERR settings storage\r\n");
    session_result(s, result, 409);
    assert(rtbbs(s)->reading.check.active && !rtbbs(s)->reading.check.automatic &&
           !rtbbs(s)->reading.check.committing && rtbbs(s)->reading.check.until == 200 &&
           !strcmp(rtbbs(s)->reading.check.key, "42:2"));
    rtbbs(s)->reading.check.committing = 1;
    memset(&result->feedback, 0, sizeof(result->feedback));
    result->feedback.checkpoint_saved = 1;
    strcpy(result->text, "CHECKPOINT SAVED\r\n");
    session_result(s, result, 410);
    assert(!rtbbs(s)->reading.check.active && !rtbbs(s)->reading.check.committing);
    check_traversal_begin(&rtbbs(s)->reading.check, 0, 300, 400);
    rtbbs(s)->reading.check.finished = 1;
    reset(m);
    assert(session_line(s, "CHECK CANCEL", 12, 411));
    assert(!rtbbs(s)->reading.check.active && !s->core.pending);
    check_traversal_begin(&rtbbs(s)->reading.check, 1, 500, 600);
    rtbbs(s)->reading.check.pending = 1;
    session_revoke(s);
    assert(!rtbbs(s)->reading.check.active && !rtbbs(s)->reading.check.pending &&
           !rtbbs(s)->reading.check.finished && !rtbbs(s)->reading.check.until);
}

static void check_scan_cancellation(Session *s, Memory *m, BoardResult *result) {
    reset(m);
    assert(!rtbbs(s)->reading.check.automatic);
    s->core.user = 2;
    rtbbs(s)->reading.scan.op = 'Z';
    rtbbs(s)->reading.scan.board = 42;
    rtbbs(s)->reading.scan.scope = 2;
    strcpy(rtbbs(s)->reading.scan.username, "alice");
    strcpy(rtbbs(s)->reading.scan.title, "needle");
    rtbbs(s)->reading.reader.active = 1;
    s->core.current = 1;
    assert(session_line(s, "P", 1, 400));
    assert(rtbbs(s)->reading.scan.descending && !rtbbs(s)->reading.scan.cursor);
    assert(rtbbs(s)->reading.reader.active && strstr((char *)m->data, "SCAN END"));
    assert(rtbbs(s)->reading.scan.board == 42 && rtbbs(s)->reading.scan.scope == 2 &&
           !strcmp(rtbbs(s)->reading.scan.username, "alice") &&
           !strcmp(rtbbs(s)->reading.scan.title, "needle"));
    reset(m);
    assert(session_line(s, "-1", 2, 401));
    assert(!rtbbs(s)->reading.reader.active && strstr((char *)m->data, "SCAN END"));
    rtbbs(s)->reading.reader.active = 1;
    rtbbs(s)->reading.scan.op = 'm';
    rtbbs(s)->mail_state.mail.current = 1;
    reset(m);
    assert(session_line(s, "-", 1, 402));
    assert(!rtbbs(s)->reading.reader.active && strstr((char *)m->data, "MAIL SCAN END"));
    rtbbs(s)->reading.reader.active = 1;
    rtbbs(s)->reading.reader.automatic = 1;
    s->core.pending = 1;
    strcpy(rtbbs(s)->presentation.page, "queued text");
    session_scan_stop(s);
    assert(!session_auto_read(s) && !rtbbs(s)->reading.reader.active &&
           rtbbs(s)->reading.reader.cancel_pending && !rtbbs(s)->presentation.page[0]);
    memset(result, 0, sizeof(*result));
    result->session = 122;
    result->slot = 4;
    result->sequence = 1;
    result->selected = 11;
    memset(&result->feedback, 0, sizeof(result->feedback));
    strcpy(result->text, "must not display");
    reset(m);
    session_result(s, result, 403);
    assert(rtbbs(s)->reading.reader.cancel_pending && !m->size);
    result->session = 123;
    session_result(s, result, 404);
    assert(!rtbbs(s)->reading.reader.cancel_pending && !rtbbs(s)->reading.reader.active &&
           !strstr((char *)m->data, "must not display"));
}

static void article_result_transitions(void) {
    Memory m = {0};
    Session s;
    SessionIO io = {&m, text, NULL, NULL};
    session_init(&s, io, 126, 4, 1, 1, 0, LANGUAGE_EN);
    BoardResult result = {0};
    SessionResultView view = {.status = SESSION_RESULT_OK, .page = &result.page};
    strcpy(rtbbs(&s)->presentation.ui.board_title, "previous board");
    rtbbs(&s)->presentation.classic_area = CM_MAIN;
    result.board = 42;
    result.direct = 1;
    result.selected = 7;
    result.sequence = 1;
    result.sequence_next = 8;
    strcpy(result.text, "article body\r\n");
    reset(&m);
    assert(!session_impl_article_result(&s, &result, view));
    assert(!rtbbs(&s)->presentation.ui.board_title[0]);
    assert(rtbbs(&s)->presentation.classic_area == CM_BOARD);
    assert(rtbbs(&s)->reading.reader.active && rtbbs(&s)->reading.scan.cursor == 8);
    assert(!strcmp((const char *)m.data, "article body\r\n"));

    /* A failed non-scan lookup stops reading without advancing the cursor. */
    memset(&result, 0, sizeof(result));
    rtbbs(&s)->files.file_selecting = 19;
    result.feedback.failed = 1;
    result.sequence_next = 99;
    view.status = SESSION_RESULT_FAILED;
    strcpy(result.text, "lookup failed\r\n");
    reset(&m);
    assert(!session_impl_article_result(&s, &result, view));
    assert(!rtbbs(&s)->reading.reader.active && rtbbs(&s)->reading.scan.cursor == 8);
    assert(!rtbbs(&s)->files.file_selecting && !rtbbs(&s)->files.file_selected);
    assert(!strcmp((const char *)m.data, "lookup failed\r\n"));

    memset(&result, 0, sizeof(result));
    rtbbs(&s)->files.file_selecting = 20;
    result.feedback.file_detail = 1;
    view.status = SESSION_RESULT_OK;
    assert(!session_impl_article_result(&s, &result, view));
    assert(!rtbbs(&s)->files.file_selecting && rtbbs(&s)->files.file_selected == 20);
    assert(rtbbs(&s)->presentation.classic_input == CI_FILE_ACTION);
    session_dispose(&s);
}

static void session_scan_boundaries(void) {
    Memory m = {0};
    Session s;
    SessionIO io = {&m, text, NULL, NULL};
    BoardResult result;
    reset(&m);
    session_init(&s, io, 123, 4, 1, 1, 0, LANGUAGE_EN);
    check_scan_cancellation(&s, &m, &result);
    rtbbs(&s)->reading.reader.active = 1;
    rtbbs(&s)->reading.reader.automatic = 1;
    session_scan_pause(&s);
    assert(!rtbbs(&s)->reading.reader.active && !session_auto_read(&s));
    rtbbs(&s)->reading.reader.active = 1;
    rtbbs(&s)->reading.reader.automatic = 1;
    rtbbs(&s)->reading.reader.cancel_pending = 1;
    s.core.pending = 1;
    strcpy(rtbbs(&s)->presentation.page, "outdated page");
    rtbbs(&s)->presentation.page_offset = 4;
    rtbbs(&s)->presentation.ui.next = 19;
    rtbbs(&s)->presentation.ui.view = UI_ARTICLE;
    strcpy(rtbbs(&s)->presentation.ui.board_title, "old board");
    report_navigation_begin(&rtbbs(&s)->reading.report, REPORT_BOARDACCESS, 42, 0);
    rtbbs(&s)->reading.report.next = 23;
    reset(&m);
    session_board_refresh(&s);
    assert(!rtbbs(&s)->presentation.page[0] && !rtbbs(&s)->presentation.page_offset &&
           !rtbbs(&s)->reading.reader.active && !rtbbs(&s)->presentation.ui.next &&
           rtbbs(&s)->presentation.ui.view == UI_HOME);
    assert(!rtbbs(&s)->presentation.ui.board_title[0] &&
           rtbbs(&s)->reading.report.kind == REPORT_NONE && !rtbbs(&s)->reading.report.next &&
           !m.size);
    assert(rtbbs(&s)->reading.reader.automatic && rtbbs(&s)->reading.reader.cancel_pending &&
           s.core.pending);
    assert(rtbbs(&s)->reading.scan.board == 42 && rtbbs(&s)->reading.scan.scope == 2 &&
           !strcmp(rtbbs(&s)->reading.scan.title, "needle"));
    s.core.pending = 0;
    rtbbs(&s)->reading.reader.cancel_pending = 0;
    session_tick(&s, 404);
    assert(!session_auto_read(&s)); /* existing tick ends automatic mode */
    check_scan_completion(&s, &m, &result);
    session_dispose(&s);
    puts(
        "PASS: Session scan filters, mail/article boundaries, stale/cancelled result suppression, Door pause and checkpoint retry/reset");
}

static void restored_display_dimensions(Session *s, BoardResult *result) {
    memset(result, 0, sizeof(*result));
    result->session = 124;
    result->slot = 4;
    result->preferences = 1;
    result->language = LANGUAGE_JA;
    result->pager = 0;
    result->editor_preference = 0;
    result->ui_aux = 4;
    memset(&result->feedback, 0, sizeof(result->feedback));
    strcpy(result->text, "PREFS LOADED ja OFF\r\n");
    session_result(s, result, 500);
    assert(rtbbs(s)->presentation.ui.language == LANGUAGE_JA &&
           !rtbbs(s)->presentation.pager_enabled && !rtbbs(s)->editor.editor_line &&
           !rtbbs(s)->editor.editor_numbers && s->connection.transfer_protocol == 2);
    assert(s->connection.columns == 120 && s->connection.rows == 41 &&
           !session_disconnect_preferences(s, NULL));
    result->columns = 999;
    result->rows = 999;
    session_result(s, result, 501);
    assert(s->connection.columns == 80 && s->connection.rows == 24 &&
           !session_disconnect_preferences(s, NULL));
}

static void disconnect_snapshot(void) {
    Memory m = {0};
    Session s;
    SessionIO io = {&m, text, NULL, NULL};
    BoardResult result;
    reset(&m);
    session_init(&s, io, 124, 4, 1, 1, 0, LANGUAGE_EN);
    reset(&m);
    BoardRequest *save = malloc(sizeof(*save));
    assert(save);
    memset(save, 0xff, sizeof(*save));
    assert(!session_disconnect_preferences(&s, save) && !save->op && !save->user);
    s.core.user = 2;
    s.core.user_epoch = 17;
    rtbbs(&s)->presentation.pager_enabled = 1;
    rtbbs(&s)->editor.editor_line = 1;
    rtbbs(&s)->editor.editor_numbers = 1;
    s.connection.transfer_protocol = 3;
    session_dimensions(&s, 120, 40);
    assert(session_disconnect_preferences(&s, NULL));
    assert(session_disconnect_preferences(&s, save));
    assert(save->op == 'V' && save->number == 1 && save->user == 2 && save->user_epoch == 17);
    assert(save->cursor == LANGUAGE_EN && !strcmp(save->title, "1") && save->scope == 1 &&
           save->ui_aux == 7);
    assert(save->audit_article == 120 && save->audit_actor == 40 && !save->session && !save->board);
    rtbbs(&s)->presentation.preferences.baseline = session_ui_signature(&s);
    assert(!session_disconnect_preferences(&s, NULL));
    s.connection.rows = 41;
    assert(session_disconnect_preferences(&s, NULL));
    restored_display_dimensions(&s, &result);
    rtbbs(&s)->presentation.preferences.exit_action = PREF_EXIT_QUIT;
    memset(&result, 0, sizeof(result));
    result.session = 123;
    result.slot = 4;
    memset(&result.feedback, 0, sizeof(result.feedback));
    result.feedback.preferences_saved = 1;
    strcpy(result.text, "PREFS SAVED ja OFF\r\n");
    reset(&m);
    session_result(&s, &result, 502);
    assert(rtbbs(&s)->presentation.preferences.exit_action == PREF_EXIT_QUIT && !s.core.closing &&
           !m.size);
    result.session = 124;
    memset(&result.feedback, 0, sizeof(result.feedback));
    result.feedback.failed = 1;
    strcpy(result.text, "ERR settings storage\r\n");
    session_result(&s, &result, 503);
    assert(!rtbbs(&s)->presentation.preferences.exit_action && !s.core.closing && s.core.user == 2);
    rtbbs(&s)->presentation.preferences.exit_action = PREF_EXIT_LOGOUT;
    memset(&result.feedback, 0, sizeof(result.feedback));
    result.feedback.preferences_saved = 1;
    strcpy(result.text, "PREFS SAVED ja OFF\r\n");
    session_result(&s, &result, 504);
    assert(!s.core.user && !s.core.closing && !rtbbs(&s)->presentation.preferences.exit_action);
    assert(!session_disconnect_preferences(&s, NULL));
    session_dispose(&s);
    reset(&m);
    session_init(&s, io, 125, 4, 1, 1, 0, LANGUAGE_EN);
    s.core.user = 2;
    rtbbs(&s)->presentation.preferences.exit_action = PREF_EXIT_QUIT;
    result.session = 125;
    session_result(&s, &result, 505);
    assert(s.core.closing && !rtbbs(&s)->presentation.preferences.exit_action);
    free(save);
    session_dispose(&s);
    puts(
        "PASS: Session disconnect snapshot/epoch, guest/clean exclusion, legacy restore/clamping, stale/save-failure refusal and logout/quit routing");
}

static void mail_draft_responses(Session *s, Memory *m, BoardResult *result) {
    rtbbs(s)->mail_state.mail_pending = 1;
    result->mail_action = 'B';
    result->mail_to = 3;
    result->mail_parent = 14;
    result->mail_revision = 9;
    strcpy(result->draft_title, "Retained title");
    strcpy(result->draft_body, "Retained body");
    session_result(s, result, 607);
    assert(rtbbs(s)->editor.editing && rtbbs(s)->editor.draft.op == 'm' &&
           rtbbs(s)->editor.draft.number == 3 && rtbbs(s)->editor.draft.cursor == 14 &&
           rtbbs(s)->mail_state.mail_revision == 9);
    assert(!strcmp(rtbbs(s)->editor.draft.body, "Retained body"));
    rtbbs(s)->mail_state.mail_pending = 1;
    result->mail_action = 'W';
    result->mail_revision = 0;
    session_result(s, result, 608);
    assert(rtbbs(s)->editor.editing && rtbbs(s)->mail_state.mail_revision == 9 &&
           !strcmp(rtbbs(s)->editor.draft.body, "Retained body"));
    rtbbs(s)->mail_state.mail_pending = 1;
    result->mail_action = 'S';
    result->mail_id = 0;
    rtbbs(s)->editor.editor_at = 7;
    rtbbs(s)->editor.editor_input = RT_EDITOR_REPLACE;
    session_result(s, result, 609);
    assert(rtbbs(s)->editor.editor_at == 1);
    assert(rtbbs(s)->editor.editor_input == RT_EDITOR_IDLE);
    assert(rtbbs(s)->editor.editing && rtbbs(s)->mail_state.mail.current == 14 &&
           !strcmp(rtbbs(s)->editor.draft.body, "Retained body"));
    rtbbs(s)->mail_state.mail_pending = 1;
    result->mail_action = 'S';
    result->mail_id = 15;
    session_result(s, result, 610);
    assert(!rtbbs(s)->editor.editing && !rtbbs(s)->editor.draft.body[0] &&
           rtbbs(s)->mail_state.mail.current == 15 && !rtbbs(s)->mail_state.mail.reading);
    rtbbs(s)->editor.editing = 1;
    strcpy(rtbbs(s)->editor.draft.body, "saved body");
    rtbbs(s)->mail_state.mail_pending = 1;
    result->mail_action = 'W';
    result->mail_id = 0;
    result->mail_revision = 10;
    session_result(s, result, 611);
    assert(!rtbbs(s)->editor.editing && !rtbbs(s)->editor.draft.body[0] &&
           !rtbbs(s)->mail_state.mail_revision);
    rtbbs(s)->mail_state.mail.current = 14;
    rtbbs(s)->mail_state.mail.reading = 1;
    mail_navigation_confirm(&rtbbs(s)->mail_state.mail, 14);
    reset(m);
    assert(session_line(s, "n", 1, 612));
    assert(!rtbbs(s)->mail_state.mail.delete_id && rtbbs(s)->mail_state.mail.current == 14 &&
           !s->core.pending);
    mail_navigation_confirm(&rtbbs(s)->mail_state.mail, 14);
    session_revoke(s);
    assert(!rtbbs(s)->mail_state.mail.delete_id && !rtbbs(s)->mail_state.mail_mode);
}

static void mail_response_identity(void) {
    Memory m = {0};
    Session s;
    SessionIO io = {&m, text, NULL, NULL};
    BoardResult result;
    /* Exercise response mapping and identity checks, not just pure Core calls. */
    for (int lang = LANGUAGE_JA; lang < LANGUAGE_COUNT; lang++) {
        reset(&m);
        session_init(&s, io, 130, 4, 1, 1, 1, (Language)lang);
        s.core.user = 2;
        rtbbs(&s)->mail_state.mail_mode = 1;
        rtbbs(&s)->presentation.pager_enabled = 0;
        assert(mail_navigation_filter(&rtbbs(&s)->mail_state.mail, MAIL_LIST_SEARCH, "Mixed needle",
                                      12));
        rtbbs(&s)->mail_state.mail.current = 6;
        rtbbs(&s)->mail_state.mail.reading = 1;
        rtbbs(&s)->mail_state.mail_pending = s.core.pending = 1;
        memset(&result, 0, sizeof(result));
        result.session = 129;
        result.slot = 4;
        result.mail_action = 'L';
        result.mail_next = 22;
        reset(&m);
        session_result(&s, &result, 600);
        assert(!m.size && rtbbs(&s)->mail_state.mail.cursor == 12 &&
               rtbbs(&s)->mail_state.mail.reading && rtbbs(&s)->mail_state.mail_pending);
        result.session = 130;
        result.slot = 3;
        session_result(&s, &result, 601);
        assert(rtbbs(&s)->mail_state.mail.cursor == 12 && rtbbs(&s)->mail_state.mail_pending);
        result.slot = 4;
        memset(&result.feedback, 0, sizeof(result.feedback));
        strcpy(result.text, "MAIL LIST\r\n");
        session_result(&s, &result, 602);
        assert(!rtbbs(&s)->mail_state.mail_pending && !s.core.pending &&
               !rtbbs(&s)->mail_state.mail.reading && rtbbs(&s)->mail_state.mail.current == 6 &&
               rtbbs(&s)->mail_state.mail.cursor == 22);
        assert(rtbbs(&s)->mail_state.mail.filter == MAIL_LIST_SEARCH &&
               !strcmp(rtbbs(&s)->mail_state.mail.query, "Mixed needle"));
        rtbbs(&s)->mail_state.mail_pending = 1;
        result.mail_action = 'R';
        result.mail_id = 14;
        result.mail_next = 0;
        session_result(&s, &result, 603);
        assert(rtbbs(&s)->mail_state.mail.current == 14 && rtbbs(&s)->mail_state.mail.reading &&
               rtbbs(&s)->mail_state.mail.cursor == 22);
        result.mail_action = 0;
        result.mail_id = 0;
        rtbbs(&s)->mail_state.mail_pending = 1;
        memset(&result.feedback, 0, sizeof(result.feedback));
        result.feedback.failed = 1;
        strcpy(result.text, "ERR mail denied\r\n");
        session_result(&s, &result, 604);
        assert(rtbbs(&s)->mail_state.mail.current == 14 && rtbbs(&s)->mail_state.mail.reading &&
               rtbbs(&s)->mail_state.mail.cursor == 22);
        rtbbs(&s)->mail_state.mail_pending = 1;
        result.mail_action = 'I';
        result.mail_next = 77;
        session_result(&s, &result, 605);
        assert(rtbbs(&s)->mail_state.mail.cursor == 77 && !rtbbs(&s)->mail_state.mail.reading &&
               rtbbs(&s)->mail_state.mail.current == 14);
        rtbbs(&s)->mail_state.mail_pending = 0;
        result.mail_action = 'L';
        result.mail_next = 9;
        session_result(&s, &result, 606);
        assert(rtbbs(&s)->mail_state.mail.cursor ==
               77); /* Only an awaited mail listing changes cursor. */
        mail_draft_responses(&s, &m, &result);
        session_dispose(&s);
    }
    puts(
        "PASS: Japanese/English mail response mapping, stale identity refusal, filter retention, cursor ownership, draft failure/success and confirmation revocation");
}

static void profile_and_vault_responses(Session *s, BoardResult *result) {
    rtbbs(s)->reading.profile_walk.active = 1;
    profile_walk_begin(&rtbbs(s)->reading.profile_walk, 100, 7, "*");
    result->session = 139;
    memset(&result->feedback, 0, sizeof(result->feedback));
    result->feedback.page_found = 1;
    result->feedback.page_next = 12;
    strcpy(result->text, "END NEXT 12\r\n");
    session_result(s, result, 703);
    assert(rtbbs(s)->reading.profile_walk.pending && !rtbbs(s)->reading.profile_walk.query.cursor);
    result->session = 140;
    session_result(s, result, 704);
    assert(rtbbs(s)->reading.profile_walk.active && !rtbbs(s)->reading.profile_walk.pending &&
           rtbbs(s)->reading.profile_walk.query.cursor == 12);
    assert(rtbbs(s)->reading.profile_walk.query.field == 100 &&
           rtbbs(s)->reading.profile_walk.query.group == 7 &&
           !strcmp(rtbbs(s)->reading.profile_walk.query.query, "*"));
    rtbbs(s)->reading.profile_walk.pending = 1;
    memset(&result->feedback, 0, sizeof(result->feedback));
    result->feedback.page_found = 1;
    result->feedback.page_next = 0;
    strcpy(result->text, "END NEXT 0\r\n");
    session_result(s, result, 705);
    assert(!rtbbs(s)->reading.profile_walk.active && !rtbbs(s)->reading.profile_walk.pending);
    rtbbs(s)->presentation.classic_input = 0;
    strcpy(rtbbs(s)->files.vault.path, "public");
    vault_navigation_begin(&rtbbs(s)->files.vault, "restricted");
    rtbbs(s)->files.file_selected = 4;
    memset(&result->feedback, 0, sizeof(result->feedback));
    result->feedback.failed = 1;
    strcpy(result->text, "ERR access denied\r\n");
    session_result(s, result, 706);
    assert(!rtbbs(s)->files.vault.selecting && !strcmp(rtbbs(s)->files.vault.path, "public") &&
           rtbbs(s)->files.file_selected == 4);
    vault_navigation_begin(&rtbbs(s)->files.vault, "games");
    result->session = 139;
    memset(&result->feedback, 0, sizeof(result->feedback));
    result->feedback.file_board_info = 1;
    strcpy(result->text, "FILEBOARDSETTING games\r\n");
    session_result(s, result, 707);
    assert(rtbbs(s)->files.vault.selecting && !strcmp(rtbbs(s)->files.vault.path, "public"));
    result->session = 140;
    session_result(s, result, 708);
    assert(!rtbbs(s)->files.vault.selecting && !strcmp(rtbbs(s)->files.vault.path, "games") &&
           !rtbbs(s)->files.file_selected && rtbbs(s)->files.vault_mode &&
           !rtbbs(s)->mail_state.mail_mode);
    memset(&result->feedback, 0, sizeof(result->feedback));
    result->feedback.file_children = 1;
    result->feedback.child_count = 1;
    result->feedback.child_next = 17;
    strcpy(result->feedback.children[0], "games/tools");
    strcpy(result->text,
           "FILECHILDREN games\r\nCHILD 1 games/tools|Tools\r\nEND CHILDREN NEXT 17\r\n");
    session_result(s, result, 709);
    assert(rtbbs(s)->files.vault.child_view && rtbbs(s)->files.vault.count == 1 &&
           rtbbs(s)->files.vault.next == 17);
    assert(!strcmp(vault_children_select(&rtbbs(s)->files.vault, 1), "games/tools"));
    profile_walk_begin(&rtbbs(s)->reading.profile_walk, 3, 0, "private-query");
    rtbbs(s)->reading.profile_walk.active = 1;
    session_revoke(s);
    assert(!rtbbs(s)->reading.profile_walk.active && !rtbbs(s)->reading.profile_walk.pending &&
           !rtbbs(s)->reading.profile_walk.query.query[0]);
    assert(!rtbbs(s)->files.vault.path[0] && !rtbbs(s)->files.vault.count &&
           !rtbbs(s)->files.vault.child_view);
}

static void report_response_identity(void) {
    Memory m = {0};
    Session s;
    SessionIO io = {&m, text, NULL, NULL};
    BoardResult result;
    for (int lang = LANGUAGE_JA; lang < LANGUAGE_COUNT; lang++) {
        reset(&m);
        session_init(&s, io, 140, 4, 1, 1, 1, (Language)lang);
        s.core.user = 2;
        rtbbs(&s)->presentation.pager_enabled = 0;
        report_navigation_begin(&rtbbs(&s)->reading.report, REPORT_BOARDACCESS, 42, 0);
        rtbbs(&s)->reading.report.next = 8;
        strcpy(rtbbs(&s)->presentation.page, "old access rows");
        rtbbs(&s)->presentation.page_offset = 3;
        s.core.pending = 1;
        rtbbs(&s)->reading.reader.active = 1;
        reset(&m);
        session_access_refresh(&s);
        assert(rtbbs(&s)->reading.report.kind == REPORT_NONE && !rtbbs(&s)->reading.report.next &&
               rtbbs(&s)->reading.report.pending && s.core.pending &&
               rtbbs(&s)->reading.reader.active);
        assert(!rtbbs(&s)->presentation.page[0] && !rtbbs(&s)->presentation.page_offset && !m.size);
        report_navigation_begin(&rtbbs(&s)->reading.report, REPORT_USERLOG, 2, 0);
        rtbbs(&s)->reading.report.next = 8;
        strcpy(rtbbs(&s)->presentation.page, "unrelated rows");
        rtbbs(&s)->presentation.page_offset = 2;
        session_access_refresh(&s);
        assert(rtbbs(&s)->reading.report.kind == REPORT_USERLOG &&
               rtbbs(&s)->reading.report.next == 8 && rtbbs(&s)->presentation.page[0] &&
               rtbbs(&s)->presentation.page_offset == 2);
        rtbbs(&s)->presentation.page[0] = 0;
        rtbbs(&s)->presentation.page_offset = 0;
        rtbbs(&s)->reading.reader.active = 0;
        memset(&result, 0, sizeof(result));
        result.session = 139;
        result.slot = 4;
        memset(&result.feedback, 0, sizeof(result.feedback));
        result.feedback.page_found = 1;
        result.feedback.page_next = 19;
        strcpy(result.text, "END NEXT 19\r\n");
        session_result(&s, &result, 700);
        assert(rtbbs(&s)->reading.report.pending && rtbbs(&s)->reading.report.next == 8);
        result.session = 140;
        session_result(&s, &result, 701);
        assert(!rtbbs(&s)->reading.report.pending && rtbbs(&s)->reading.report.next == 19 &&
               rtbbs(&s)->reading.report.kind == REPORT_USERLOG);
        rtbbs(&s)->reading.report.pending = 1;
        memset(&result.feedback, 0, sizeof(result.feedback));
        result.feedback.failed = 1;
        strcpy(result.text, "ERR admin required\r\n");
        session_result(&s, &result, 702);
        assert(!rtbbs(&s)->reading.report.pending && !rtbbs(&s)->reading.report.next &&
               rtbbs(&s)->reading.report.kind == REPORT_NONE);
        profile_and_vault_responses(&s, &result);
        session_dispose(&s);
    }
    puts(
        "PASS: Japanese/English report invalidation, profile continuation, vault acceptance/denial, stale completion and revocation isolation");
}

static void sysop_mail_responses(Session *s, BoardResult *result) {
    rtbbs(s)->editor.draft.op = '?';
    strcpy(rtbbs(s)->editor.draft.body, "retry body");
    sysop_mail_submitted(&rtbbs(s)->conversation.sysop_mail, 1);
    result->session = 149;
    result->service_action = 'M';
    session_result(s, result, 809);
    assert(rtbbs(s)->conversation.sysop_mail.pending && !rtbbs(s)->conversation.sysop_mail.after &&
           !strcmp(rtbbs(s)->editor.draft.body, "retry body"));
    result->session = 150;
    result->service_action = 0;
    memset(&result->feedback, 0, sizeof(result->feedback));
    result->feedback.failed = 1;
    strcpy(result->text, "ERR no administrator\r\n");
    session_result(s, result, 810);
    assert(rtbbs(s)->editor.editing && !rtbbs(s)->conversation.sysop_mail.pending &&
           !rtbbs(s)->conversation.sysop_mail.after &&
           !strcmp(rtbbs(s)->editor.draft.body, "retry body"));
    sysop_mail_submitted(&rtbbs(s)->conversation.sysop_mail, 1);
    result->service_action = 'M';
    session_result(s, result, 811);
    assert(!rtbbs(s)->editor.editing && !rtbbs(s)->editor.draft.body[0] &&
           !rtbbs(s)->conversation.sysop_mail.pending &&
           rtbbs(s)->conversation.sysop_mail.after == 30811);
}

static void gather_response_identity(void) {
    Memory m = {0};
    Session s;
    SessionIO io = {&m, text, NULL, NULL};
    BoardResult result;
    for (int lang = LANGUAGE_JA; lang < LANGUAGE_COUNT; lang++) {
        reset(&m);
        session_init(&s, io, 150, 4, 1, 1, 1, (Language)lang);
        s.core.user = 2;
        rtbbs(&s)->presentation.pager_enabled = 0;
        strcpy(rtbbs(&s)->editor.draft.body, "old draft");
        gather_flow_read_submitted(&rtbbs(&s)->conversation.gather, 1, 1);
        s.core.pending = 1;
        memset(&result, 0, sizeof(result));
        result.session = 149;
        result.slot = 4;
        result.service_action = 'G';
        memset(&result.feedback, 0, sizeof(result.feedback));
        result.feedback.page_found = 1;
        result.feedback.page_next = 0;
        strcpy(result.text, "GATHER END NEXT 0\r\n");
        reset(&m);
        session_result(&s, &result, 800);
        assert(s.core.pending && rtbbs(&s)->conversation.gather.pending == 2 && !m.size);
        result.session = 150;
        result.slot = 3;
        session_result(&s, &result, 801);
        assert(rtbbs(&s)->conversation.gather.pending == 2);
        result.slot = 4;
        session_result(&s, &result, 802);
        assert(!s.core.pending && !rtbbs(&s)->conversation.gather.pending &&
               !rtbbs(&s)->conversation.gather.mode &&
               !strcmp(rtbbs(&s)->editor.draft.body, "old draft"));
        gather_flow_read_submitted(&rtbbs(&s)->conversation.gather, 0, 1);
        result.service_next = 8;
        session_result(&s, &result, 803);
        assert(rtbbs(&s)->conversation.gather.mode == 1 &&
               rtbbs(&s)->conversation.gather.cursor == 8 &&
               !strcmp(rtbbs(&s)->editor.draft.body, "old draft"));
        assert(session_line(&s, "Q", 1, 804));
        assert(!rtbbs(&s)->conversation.gather.cursor && rtbbs(&s)->conversation.gather.mode == 1 &&
               !rtbbs(&s)->editor.draft.body[0]);
        assert(session_line(&s, "Q", 1, 805));
        assert(rtbbs(&s)->conversation.gather.lines == 1 &&
               !strcmp(rtbbs(&s)->editor.draft.body, "Q\r\n"));
        gather_flow_post_submitted(&rtbbs(&s)->conversation.gather, 1);
        result.service_action = 0;
        memset(&result.feedback, 0, sizeof(result.feedback));
        result.feedback.failed = 1;
        strcpy(result.text, "ERR write failed\r\n");
        session_result(&s, &result, 806);
        assert(rtbbs(&s)->conversation.gather.mode == 1 &&
               rtbbs(&s)->conversation.gather.lines == 1 &&
               !strcmp(rtbbs(&s)->editor.draft.body, "Q\r\n"));
        gather_flow_post_submitted(&rtbbs(&s)->conversation.gather, 1);
        result.service_action = 'g';
        memset(&result.feedback, 0, sizeof(result.feedback));
        strcpy(result.text, "GATHER SAVED\r\n");
        session_result(&s, &result, 807);
        assert(!rtbbs(&s)->conversation.gather.mode && !rtbbs(&s)->conversation.gather.lines &&
               !rtbbs(&s)->editor.draft.body[0]);
        rtbbs(&s)->conversation.gather.mode = 1;
        strcpy(rtbbs(&s)->editor.draft.body, "cancel me");
        rtbbs(&s)->conversation.gather.lines = 1;
        assert(session_line(&s, "/CANCEL", 7, 808));
        assert(!rtbbs(&s)->conversation.gather.mode && !rtbbs(&s)->conversation.gather.lines &&
               !rtbbs(&s)->editor.draft.body[0]);
        sysop_mail_responses(&s, &result);
        session_dispose(&s);
    }
    puts(
        "PASS: Japanese/English Gather and SYSOPMAIL state, stale completion refusal, failed-body retention and successful cleanup");
}

static void application_review_routes(void) {
    Memory m = {0};
    Session s;
    SessionIO io = {&m, text, NULL, NULL};
    for (int lang = LANGUAGE_JA; lang < LANGUAGE_COUNT; lang++) {
        reset(&m);
        session_init(&s, io, 160, 4, 1, 1, 1, (Language)lang);
        rtbbs(&s)->presentation.pager_enabled = 0;
        application_form_begin(&rtbbs(&s)->auth.application);
        assert(session_line(&s, "PrivateName", 11, 900));
        assert(rtbbs(&s)->auth.application.step == 2 &&
               strstr(rtbbs(&s)->auth.application.body, "REALNAME|PrivateName\n"));
        assert(session_line(&s, "bad\tvalue", 9, 901));
        assert(rtbbs(&s)->auth.application.step == 2 &&
               !strstr(rtbbs(&s)->auth.application.body, "bad"));
        for (unsigned i = 1; i < 14; i++) {
            assert(session_line(&s, "", 0, 902 + i));
        }
        assert(rtbbs(&s)->auth.application.step == 15 && !session_secret(&s));
        assert(session_line(&s, "N", 1, 920));
        assert(rtbbs(&s)->auth.application.step == 15 && !session_secret(&s));
        assert(session_line(&s, "e", 1, 921));
        assert(rtbbs(&s)->auth.application.step == 1 && !rtbbs(&s)->auth.application.body[0]);
        for (unsigned i = 0; i < 14; i++) {
            assert(session_line(&s, i == 6 ? "MixedHandle" : "", i == 6 ? 11 : 0, 922 + i));
        }
        assert(rtbbs(&s)->auth.application.step == 15 &&
               !strstr(rtbbs(&s)->auth.application.body, "PrivateName") &&
               strstr(rtbbs(&s)->auth.application.body, "HANDLE|MixedHandle\n"));
        assert(session_line(&s, "y", 1, 940));
        assert(!rtbbs(&s)->auth.application.step && session_secret(&s) &&
               rtbbs(&s)->auth.password_mode == 'g');
        /* Invalid password still consumes/clears the staged application as before. */
        assert(session_line(&s, "short", 5, 941));
        assert(!session_secret(&s) && !rtbbs(&s)->auth.application.body[0]);
        for (size_t i = 0; i < sizeof(rtbbs(&s)->auth.application.body); i++) {
            assert(!rtbbs(&s)->auth.application.body[i]);
        }
        application_form_begin(&rtbbs(&s)->auth.application);
        assert(session_line(&s, "Secret", 6, 1942));
        assert(session_line(&s, "/cancel", 7, 1943));
        assert(!rtbbs(&s)->auth.application.step);
        for (size_t i = 0; i < sizeof(rtbbs(&s)->auth.application.body); i++) {
            assert(!rtbbs(&s)->auth.application.body[i]);
        }
        profile_form_target(&rtbbs(&s)->reading.profile_form, 42);
        profile_form_select(&rtbbs(&s)->reading.profile_form, 0, 8);
        session_revoke(&s);
        assert(!rtbbs(&s)->reading.profile_form.target);
        session_dispose(&s);
    }
    puts(
        "PASS: Japanese/English application review/restart/validation, secret-input handoff, personal-data erase and profile target revocation");
}

static void cancel_secret_modes(Session *s, Memory *m, SessionIO io, Language lang, int menu) {
    const char *modes = "agfvw bopc";
    for (const char *mode = modes; *mode; mode++) {
        if (*mode == ' ') {
            continue;
        }
        reset(m);
        m->fail = 0;
        session_init(s, io, 170, 4, 1, 1, menu, lang);
        rtbbs(s)->presentation.pager_enabled = 0;
        rtbbs(s)->auth.password_mode = *mode;
        strcpy(rtbbs(s)->auth.old_password, "old-SeCrEt");
        strcpy(rtbbs(s)->auth.new_password, "new-SeCrEt");
        reset(m);
        assert(session_line(s, "/CANCEL", 7, 1000));
        assert(!rtbbs(s)->auth.password_mode && !s->core.pending && !s->core.closing);
        assert(!strstr((char *)m->data, "old-SeCrEt") && !strstr((char *)m->data, "new-SeCrEt"));
        assert(s->core.auth_after == ((menu && (*mode == 'a' || *mode == 'g')) ? 0u : 2000u));
        if (*mode == 'o' || *mode == 'p' || *mode == 'c') {
            assert(!rtbbs(s)->auth.old_password[0] && !rtbbs(s)->auth.new_password[0]);
        }
        session_dispose(s);
    }
}

static void secret_dialog_routes(void) {
    Memory m = {0};
    Session s;
    SessionIO io = {&m, text, NULL, NULL};
    BoardResult result;
    /* Exercise public entry points across the new independently linked modules. */
    for (int lang = LANGUAGE_JA; lang < LANGUAGE_COUNT; lang++) {
        for (int menu = 0; menu <= 1; menu++) {
            cancel_secret_modes(&s, &m, io, lang, menu);
            reset(&m);
            session_init(&s, io, 171, 4, 1, 1, menu, (Language)lang);
            rtbbs(&s)->presentation.pager_enabled = 0;
            rtbbs(&s)->auth.password_mode = 'o';
            assert(session_line(&s, "old-SeCrEt", 10, 2000));
            assert(rtbbs(&s)->auth.password_mode == 'p' &&
                   !strcmp(rtbbs(&s)->auth.old_password, "old-SeCrEt") && !s.core.auth_after);
            assert(session_line(&s, "new-SeCrEt", 10, 2001));
            assert(rtbbs(&s)->auth.password_mode == 'c' &&
                   !strcmp(rtbbs(&s)->auth.new_password, "new-SeCrEt"));
            assert(session_line(&s, "wrong-pass", 10, 2002));
            assert(!rtbbs(&s)->auth.password_mode && !rtbbs(&s)->auth.old_password[0] &&
                   !rtbbs(&s)->auth.new_password[0] && s.core.auth_after == 3002);
            rtbbs(&s)->auth.password_mode = 'v';
            assert(session_line(&s, "file-SeCrEt", 11, 3003));
            assert(rtbbs(&s)->auth.password_mode == 'w');
            assert(session_line(&s, "wrong-pass", 10, 3004));
            assert(!rtbbs(&s)->auth.password_mode && !rtbbs(&s)->auth.new_password[0]);
            reset(&m);
            assert(session_line(&s, "PING", 4, 4005));
            assert(strstr((char *)m.data, "PONG"));
            rtbbs(&s)->editor.editing = 1;
            rtbbs(&s)->editor.draft.op = 'P';
            reset(&m);
            assert(session_line(&s, "PING", 4, 4006));
            assert(strstr(rtbbs(&s)->editor.draft.body, "PING") && !strstr((char *)m.data, "PONG"));
            assert(session_line(&s, "/CANCEL", 7, 4007));
            assert(!rtbbs(&s)->editor.editing);
            /* A secret input or editor must not consume another connection's result. */
            memset(&result, 0, sizeof(result));
            result.session = 170;
            result.slot = 4;
            result.binary_enter = 1;
            s.connection.zmodem_start = 1;
            s.core.pending = 1;
            reset(&m);
            session_result(&s, &result, 5000);
            assert(s.connection.zmodem_start && s.core.pending && !s.connection.zmodem &&
                   !s.connection.binary && !m.size);
            result.session = 171;
            result.slot = 3;
            session_result(&s, &result, 5001);
            assert(s.connection.zmodem_start && s.core.pending && !m.size);
            result.slot = 4;
            session_result(&s, &result, 5002);
            assert(!s.connection.zmodem_start && !s.core.pending && s.connection.zmodem &&
                   !s.connection.binary);
            session_zmodem_finish(&s, 0, 0, 0, 5);
            assert(!s.connection.zmodem && !s.connection.zmodem_start);
            session_result(&s, &result, 5003);
            assert(s.connection.binary && !rtbbs(&s)->presentation.ui.enabled &&
                   !s.connection.zmodem);
            session_dispose(&s);
        }
    }
    puts(
        "PASS: RAW/menu Japanese/English secret-dialog routing, editor precedence, stale completions and transfer/binary precedence");
}

static void typed_effects(void) {
    Memory m = {0};
    Session s;
    SessionIO io = {&m, text, NULL, NULL};
    BoardResult result;
    reset(&m);
    session_init(&s, io, 180, 4, 1, 1, 0, LANGUAGE_EN);
    rtbbs(&s)->presentation.pager_enabled = 0;
    memset(&result, 0, sizeof(result));
    result.session = 180;
    result.slot = 4;
    strcpy(result.text, "FILEBOARD UNLOCKED 3 999\r\n");
    session_result(&s, &result, 6000);
    assert(!s.core.vault_grants[3]);
    result.feedback.file_unlocked = 1;
    result.feedback.grant_board = 3;
    result.feedback.grant_revision = 17;
    strcpy(result.text, "translated display only\r\n");
    session_result(&s, &result, 6001);
    assert(s.core.vault_grants[3] == 17);
    memset(&result.feedback, 0, sizeof(result.feedback));
    rtbbs(&s)->reading.profile_walk.pending = 1;
    result.feedback.page_found = 1;
    result.feedback.page_next = 41;
    strcpy(result.text, "END NEXT 999\r\n");
    session_result(&s, &result, 6002);
    assert(rtbbs(&s)->reading.profile_walk.query.cursor == 41);
    rtbbs(&s)->reading.report.pending = 1;
    memset(&result.feedback, 0, sizeof(result.feedback));
    strcpy(result.text, "body includes END NEXT 999\r\n");
    session_result(&s, &result, 6003);
    assert(!rtbbs(&s)->reading.report.next);
    session_dispose(&s);
    puts(
        "PASS: typed effects resist misleading display markers and preserve independent cursor/grants");
}

static void ui_identity_boundaries(void) {
    Memory m = {0};
    Session s;
    SessionIO io = {&m, text, NULL, NULL};
    BoardResult result;
    reset(&m);
    session_init(&s, io, 190, 5, 1, 1, 0, LANGUAGE_EN);
    assert(session_line(&s, "LOGIN pendingname", 17, 7000));
    assert(!s.core.username[0] && !strcmp(rtbbs(&s)->auth.login, "pendingname"));
    memset(&result, 0, sizeof(result));
    result.session = 190;
    result.slot = 5;
    result.auth = 2;
    result.user_epoch = 9;
    result.member_level = 4;
    strcpy(result.chat_login, "confirmed");
    session_result(&s, &result, 7001);
    assert(s.core.user == 2 && s.core.user_epoch == 9 && !strcmp(s.core.username, "confirmed"));
    rtbbs(&s)->auth.password_mode = 0;
    s.core.auth_after = 0;
    rtbbs(&s)->reading.profile_walk.pending = 1;
    memset(&result, 0, sizeof(result));
    result.session = 190;
    result.slot = 5;
    result.password_changed = 1;
    result.account_user = 2;
    result.account_epoch = 10;
    result.feedback.file_unlocked = 1;
    result.feedback.grant_board = 4;
    result.feedback.grant_revision = 8;
    session_result(&s, &result, 8000);
    assert(s.core.user_epoch == 10 &&
           s.core.vault_grants[4] == 8); /* even an early UI handler cannot drop core effects */
    memset(&result, 0, sizeof(result));
    result.session = 190;
    result.slot = 5;
    result.auth = -1;
    session_result(&s, &result, 9000);
    assert(!s.core.user && !s.core.username[0] && !s.core.member_level && !s.core.vault_grants[4]);
    session_dispose(&s);
    puts("PASS: UI routing cannot own identity/epoch/grants; unverified login remains separate");
}

static void adapter_navigation_tests(void) {
    service_menu_routes();
    filer_result_cursors();
    directory_pages();
    vs_edit_prompts();
    draft_list_output();
    shared_editor_commands();
    shared_screen_priority();
    mash_service_priority();
    wani_screen_priority();
    net_cock_screen_priority();
    net_cock_busy_draft();
    vs_screen_priority();
    vs_file_submenus();
    batch_list_presentations();
    ktbbs_screen_priority();
    wwiv_screen_priority();
    wwiv_slash_commands();
    shared_draft_buffers();
    composition_completion();
    editor_transitions();
    conference_pages();
    busy_board_settings();
    busy_topic_commands();
    rtbbs_station_entry();
    profile_entry_and_notices();
    topic_pages();
    wani_personal_editor();
    wani_service_shortcuts();
    busy_sequence_updates();
    wani_scan_exits();
    wani_reader_pages();
    busy_board_root();
    board_parent_commands();
    board_pages();
    erika_file_commands();
    erika_board_commands();
    erika_board_modes();
    personal_size_notices();
    busy_board_catalog();
    busy_board_choice();
    board_lookup_fields();
    scan_board_ids();
    scan_rows();
    exhausted_scan_targets();
    news_page_fields();
    busy_news_page();
    reader_ranges();
    busy_news_reads();
    stream_controls();
    vs_page_progress();
    article_page_mapping();
}

int main(int argc, char **argv) {
    if (argc == 4 && !strcmp(argv[1], "--session-disabled")) {
        return session_disabled_test(argv[2], argv[3]);
    }
    if (argc == 3 && !strcmp(argv[1], "--session-seed")) {
        return session_operations_test(argv[2], 0, 0, 0);
    }
    if (argc == 5 && !strcmp(argv[1], "--session-verify")) {
        char *end;
        unsigned long article = strtoul(argv[3], &end, 10);
        assert(*argv[3] && !*end && article && article <= UINT32_MAX);
        unsigned long mail = strtoul(argv[4], &end, 10);
        assert(*argv[4] && !*end && mail && mail <= UINT32_MAX);
        return session_operations_test(argv[2], 1, (uint32_t)article, (uint32_t)mail);
    }
    assert(argc == 1);
    adapter_entry_tests();
    linked_session_tests();
    localized_report_failures();
    telnet_negotiation();
    terminal_line_input();
    session_language_and_timers();
    session_revocation();
    password_change_routes();
    session_paging_dimensions();
    binary_io_deadlines();
    partial_connector_blocks();
    deferred_mail_delivery();
    announcement_order();
    connector_authorization();
    draft_editor_history();
    batch_transfer_receipts();
    session_scan_boundaries();
    article_result_transitions();
    disconnect_snapshot();
    mail_response_identity();
    report_response_identity();
    gather_response_identity();
    application_review_routes();
    secret_dialog_routes();
    typed_effects();
    ui_identity_boundaries();
    adapter_navigation_tests();
    return 0;
}
