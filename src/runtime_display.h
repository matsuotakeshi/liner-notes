#ifndef LINER_RUNTIME_DISPLAY_H
#define LINER_RUNTIME_DISPLAY_H

/** @file
 * @brief Display commands at the boundary between a session and its terminal.
 */
#include "session.h"
#include "terminal.h"

/** Reject wire protocols before querying the adapter. The output path shares
 * one snapshot between its encoding and redraw decisions. */
static inline int runtime_interactive_transport(const Session *s, const Terminal *t) {
    return t->mode != TERMINAL_RAW && !session_uses_connector(s);
}

static inline int runtime_interactive_text(const Session *s, const Terminal *t) {
    return runtime_interactive_transport(s, t) && session_ui_snapshot(s).menu;
}

/** Handle a complete THEME or CHARSET line before normal input dispatch.
 * A successful CHARSET selection sets the caller's explicit choice flag.
 * Return zero to let the session consume the unchanged terminal line. */
int runtime_display_command(Session *s, Terminal *t, int *charset_explicit);

/** Restore a preference only when the connection has no explicit override.
 * The caller checks the override. Non-menu sessions use the site default. */
void runtime_display_restore(Session *s, Terminal *t, TerminalEncoding saved,
                             TerminalEncoding fallback);

/** Report rejected input, then prompt only if the session is still active. */
void runtime_display_retry(Session *s, TerminalEncoding encoding);

#endif
