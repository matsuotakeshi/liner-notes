/* Exercise the real command router and settings requests without a worker.
 * Model a converter that knows CP932 but cannot activate it on this host. */
#define _POSIX_C_SOURCE 200809L
#include "runtime_display.h"
#include "session_display.h"
#include "session_io.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static Session session;
static Terminal terminal;
static int menu, ready, explicit_choice, refuse, fail_notice;
static unsigned prompts, snapshots, changes, notices, submissions;
static DisplayScreen last;
static TerminalEncoding requested;

static void reset(void) {
    memset(&session, 0, sizeof(session));
    memset(&terminal, 0, sizeof(terminal));
    terminal.mode = TERMINAL_PLAIN;
    session.core.active = menu = ready = 1;
    explicit_choice = refuse = fail_notice = 0;
    prompts = snapshots = changes = notices = submissions = 0;
}

SessionUiSnapshot session_ui_snapshot(const Session *s) {
    assert(s == &session);
    snapshots++;
    return (SessionUiSnapshot){.menu = menu};
}

int session_ui_command_ready(const Session *s) {
    assert(s == &session);
    return ready;
}

void session_impl_prompt(Session *s) {
    assert(s == &session && !s->core.pending && s->core.active);
    prompts++;
}

SessionOperationStatus session_submit(Session *s, OperationRequest *request) {
    assert(s == &session && s->core.user && !s->core.pending);
    submissions++;
    if (request->op == BOARD_SAVE_CHARSET) {
        requested = request->charset;
    } else {
        assert(request->op == BOARD_PREFERENCES && request->number == BOARD_PREF_SAVE_THEME);
        assert(request->display_theme == DISPLAY_THEME_CONTRAST);
    }
    if (refuse) {
        return SESSION_OPERATION_UNAVAILABLE;
    }
    s->core.pending = 1;
    return SESSION_OPERATION_ACCEPTED;
}

const char *terminal_encoding_name(TerminalEncoding encoding) {
    assert(encoding == CHARSET_CP932 || encoding == CHARSET_UTF8);
    return encoding == CHARSET_CP932 ? "CP932" : "UTF-8";
}

int terminal_encoding_parse(const char *name, TerminalEncoding *encoding) {
    *encoding = !strcmp(name, "CP932") ? CHARSET_CP932 : CHARSET_UTF8;
    return !strcmp(name, terminal_encoding_name(*encoding));
}

int terminal_charset_set(TerminalCharset *charset, TerminalEncoding encoding) {
    assert(charset == &terminal.charset);
    changes++;
    if (encoding == CHARSET_CP932) {
        return 0;
    }
    charset->encoding = encoding;
    return 1;
}

int terminal_charset_list(char *out, size_t capacity) {
    assert(capacity >= sizeof("UTF-8"));
    strcpy(out, "UTF-8");
    return 1;
}

void session_display_menu_or_notice(Session *s, DisplayScreen screen, const DisplayMenuView *view) {
    assert(s == &session);
    if (screen == DISPLAY_CHARSET_LIST) {
        assert(view && !strcmp(view->charset_list, "UTF-8"));
    }
    last = screen;
    notices++;
}

int session_display_render_charset_notice(const Session *s, DisplayScreen screen, const char *codec,
                                          char *out, size_t capacity) {
    assert(s == &session && capacity > strlen(codec));
    last = screen;
    strcpy(out, codec);
    return !fail_notice;
}

void session_impl_queue_text(Session *s, const char *text) {
    assert(s == &session &&
           !strcmp(text, last == DISPLAY_GUIDE_CHARSET_RESTORE_FAILED ? "CP932" : "UTF-8"));
    notices++;
}

void session_display_unavailable(Session *s) {
    assert(fail_notice);
    s->core.active = 0;
}

static int command(const char *line) {
    terminal.size = strlen(line);
    assert(terminal.size < sizeof(terminal.line));
    strcpy(terminal.line, line);
    int handled = runtime_display_command(&session, &terminal, &explicit_choice);
    assert(!strcmp(terminal.line, line));
    return handled;
}

static void wire_and_input(void) {
    reset();
    terminal.mode = TERMINAL_RAW;
    assert(!command("CHARSET UTF-8"));
    runtime_display_restore(&session, &terminal, CHARSET_CP932, CHARSET_CP932);
    assert(!changes);
    terminal.mode = TERMINAL_TELNET;
    session.connection.legacy_connector = 1;
    assert(!command("THEME ANSI OFF"));
    session.connection.legacy_connector = 0;
    strcpy(session.connection.connector_token, "test");
    assert(!command("CHARSET LIST"));
    assert(!snapshots);
    session.connection.connector_token[0] = 0;
    assert(!command("LOGIN member") && !command("CONNECT server"));
    assert(!snapshots);
    menu = 0;
    assert(!command("CHARSET LIST"));
    menu = 1;
    ready = 0;
    assert(!command("CHARSET SAVE") && !command("THEME SAVE"));
    ready = 1;
    assert(!command("CHARSET\tSAVE") && !command("THEMES") && !command(" CHARSET"));
    assert(!prompts && !notices && !submissions && !explicit_choice);
}

static void choices(void) {
    reset();
    assert(command("CHARSET CP932") && !explicit_choice);
    assert(last == DISPLAY_GUIDE_CHARSET_INVALID && terminal.charset.encoding == CHARSET_UTF8);
    assert(command("cHaRsEt   UTF-8") && explicit_choice);
    assert(last == DISPLAY_GUIDE_CHARSET_SELECTED);
    assert(command("CHARSET CP932") && explicit_choice);
    assert(command("CHARSET bad") && explicit_choice && changes == 3);
    assert(command("CHARSET list") && last == DISPLAY_CHARSET_LIST);
    assert(prompts == 5 && notices == 5 && !submissions);
}

static void prompt_owner(void) {
    reset();
    assert(command("CHARSET SAVE") && last == DISPLAY_GUIDE_CHARSET_LOGIN && !submissions);
    session.core.user = 3;
    refuse = 1;
    assert(command("CHARSET save") && last == DISPLAY_GUIDE_UI_STORAGE);
    assert(requested == CHARSET_UTF8 && submissions == 1 && prompts == 2);
    refuse = 0;
    assert(command("CHARSET RESET") && requested == CHARSET_UNSET);
    assert(session.core.pending && submissions == 2 && prompts == 2 && !explicit_choice);

    reset();
    session.core.user = 3;
    session.connection.display_theme = DISPLAY_THEME_CONTRAST;
    assert(command("THEME ANSI OFF") && session.connection.suppress_ansi && prompts == 1);
    assert(command("THEME SAVE") && session.core.pending && submissions == 1 && prompts == 1);
}

static void restore_and_retry(void) {
    reset();
    runtime_display_restore(&session, &terminal, CHARSET_CP932, CHARSET_UTF8);
    assert(changes == 1 && notices == 1 && last == DISPLAY_GUIDE_CHARSET_RESTORE_FAILED);
    assert(terminal.charset.encoding == CHARSET_UTF8);
    runtime_display_restore(&session, &terminal, CHARSET_UNSET, CHARSET_UTF8);
    assert(changes == 1 && notices == 1);
    terminal.charset.encoding = CHARSET_CP932;
    runtime_display_restore(&session, &terminal, CHARSET_UTF8, CHARSET_CP932);
    assert(changes == 2 && notices == 2 && last == DISPLAY_GUIDE_CHARSET_RESTORED);
    menu = 0;
    terminal.charset.encoding = CHARSET_CP932;
    runtime_display_restore(&session, &terminal, CHARSET_CP932, CHARSET_UTF8);
    assert(terminal.charset.encoding == CHARSET_UTF8 && changes == 3 && notices == 2);
    menu = 1;
    runtime_display_retry(&session, CHARSET_UTF8);
    assert(last == DISPLAY_GUIDE_CHARSET_RETRY && notices == 3 && prompts == 1);
    fail_notice = 1;
    runtime_display_retry(&session, CHARSET_UTF8);
    assert(!session.core.active && prompts == 1);
}

/* No language or theme parsing is needed for the settings above. */
int session_display_emit(Session *s, DisplayScreen screen) {
    (void)s;
    (void)screen;
    assert(0);
    return 0;
}

int display_theme_parse(const char *name, DisplayTheme *theme) {
    (void)name;
    (void)theme;
    assert(0);
    return 0;
}

const char *session_display_language(const Session *s, Language legacy) {
    (void)s;
    (void)legacy;
    assert(0);
    return NULL;
}

void session_display_language_list(Session *s) {
    (void)s;
    assert(0);
}

int session_display_choose_language(Session *s, const char *arg, Language *legacy) {
    (void)s;
    (void)arg;
    (void)legacy;
    assert(0);
    return 0;
}

int main(void) {
    wire_and_input();
    choices();
    prompt_owner();
    restore_and_retry();
    puts("PASS: display routing, request ownership, restore and retry");
    return 0;
}
