/* The terminal owns the live converter. Session display settings submit
 * persistence requests and the worker alone updates member preferences. */
#define _POSIX_C_SOURCE 200809L
#include "runtime_display.h"
#include "command_word.h"
#include "session_display.h"
#include "session_io.h"
#include <string.h>

static void charset_notice(Session *s, DisplayScreen screen, TerminalEncoding encoding) {
    char text[DISPLAY_OUTPUT_MAX];
    if (session_display_render_charset_notice(s, screen, terminal_encoding_name(encoding), text,
                                              sizeof(text))) {
        session_impl_queue_text(s, text);
    } else {
        session_display_unavailable(s);
    }
}

void runtime_display_retry(Session *s, TerminalEncoding encoding) {
    charset_notice(s, DISPLAY_GUIDE_CHARSET_RETRY, encoding);
    if (s->core.active) {
        session_impl_prompt(s);
    }
}

void runtime_display_restore(Session *s, Terminal *t, TerminalEncoding saved,
                             TerminalEncoding fallback) {
    if (t->mode == TERMINAL_RAW) {
        return;
    }
    int interactive = runtime_interactive_text(s, t);
    TerminalEncoding encoding = interactive && saved != CHARSET_UNSET ? saved : fallback;
    if (encoding == t->charset.encoding) {
        return;
    }
    int restored = terminal_charset_set(&t->charset, encoding);
    if (interactive) {
        DisplayScreen screen =
            restored ? DISPLAY_GUIDE_CHARSET_RESTORED : DISPLAY_GUIDE_CHARSET_RESTORE_FAILED;
        charset_notice(s, screen, encoding);
    }
}

/* Only an exact command on an interactive transport needs an adapter snapshot. */
static const char *display_argument(const Session *s, const Terminal *t, const char *key) {
    if (t->size < strlen(key) || !runtime_interactive_transport(s, t)) {
        return NULL;
    }
    const char *value = command_space_argument(t->line, key);
    return value && session_ui_snapshot(s).menu ? value : NULL;
}

static void list_charsets(Session *s, const char *current) {
    char available[128] = "";
    if (!terminal_charset_list(available, sizeof(available))) {
        session_display_unavailable(s);
        return;
    }
    DisplayMenuView menu = {.charset_name = current, .charset_list = available};
    session_display_menu_or_notice(s, DISPLAY_CHARSET_LIST, &menu);
}

/* A successful selection, even of the active codec, overrides login restore.
 * A rejected name or unavailable converter must preserve the previous choice. */
static void select_charset(Session *s, TerminalCharset *charset, const char *value,
                           int *charset_explicit, DisplayMenuView *menu) {
    TerminalEncoding encoding;
    if (!terminal_encoding_parse(value, &encoding) || !terminal_charset_set(charset, encoding)) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_CHARSET_INVALID, menu);
        return;
    }
    *charset_explicit = 1;
    menu->charset_name = terminal_encoding_name(encoding);
    session_display_menu_or_notice(s, DISPLAY_GUIDE_CHARSET_SELECTED, menu);
}

static void encoding_command(Session *s, TerminalCharset *charset, const char *value,
                             int *charset_explicit) {
    DisplayMenuView menu = {.charset_name = terminal_encoding_name(charset->encoding)};
    DisplaySettingAction action = session_display_action(value);
    if (action == SETTING_LIST) {
        list_charsets(s, menu.charset_name);
    } else if (action == SETTING_SAVE || action == SETTING_RESET) {
        TerminalEncoding target = action == SETTING_RESET ? CHARSET_UNSET : charset->encoding;
        if (session_display_charset_save(s, target, &menu)) {
            return; /* The queued result owns the prompt. */
        }
    } else if (*value) {
        select_charset(s, charset, value, charset_explicit, &menu);
    } else {
        session_display_menu_or_notice(s, DISPLAY_CHARSET_HELP, &menu);
    }
    session_impl_prompt(s);
}

int runtime_display_command(Session *s, Terminal *t, int *charset_explicit) {
    const char *value = display_argument(s, t, "THEME");
    if (value && session_display_theme_command(s, value)) {
        if (!s->core.pending) {
            session_impl_prompt(s);
        }
        return 1;
    }
    value = display_argument(s, t, "CHARSET");
    if (!value || !session_ui_command_ready(s)) {
        return 0;
    }
    encoding_command(s, &t->charset, value, charset_explicit);
    return 1;
}
