#ifndef LINER_RUNTIME_DISPLAY_H
#define LINER_RUNTIME_DISPLAY_H

/** @file
 * @brief Display commands at the boundary between a session and its terminal.
 */
#include "session.h"
#include "terminal.h"

/**
 * @brief Reject wire protocols without asking the adapter for a snapshot.
 * @param s Borrowed session with the current connector flags.
 * @param t Borrowed terminal for the same connection.
 * @return Nonzero for a non-RAW transport without a legacy connector or token.
 */
static inline int runtime_interactive_transport(const Session *s, const Terminal *t) {
    return t->mode != TERMINAL_RAW && !session_uses_connector(s);
}

/**
 * @brief Check menu eligibility on an interactive transport.
 * @param s Borrowed session. Query the current adapter only after transport checks.
 * @param t Borrowed terminal for the same connection.
 * @return Nonzero when terminal menu text is active.
 */
static inline int runtime_interactive_text(const Session *s, const Terminal *t) {
    return runtime_interactive_transport(s, t) && session_ui_snapshot(s).menu;
}

/**
 * @brief Handle THEME or CHARSET before normal line dispatch.
 * @param s Borrowed session. An accepted save request defers the next prompt.
 * @param t Live terminal with a complete NUL-terminated line. A selection can
 *          change its converter. The caller retains the line and terminal.
 * @param charset_explicit Set on successful selection, including reselecting
 *                         the active codec. Otherwise leave the flag unchanged.
 * @return Nonzero when handled, including a rejected setting. Zero passes
 *         the unchanged line to the session.
 */
int runtime_display_command(Session *s, Terminal *t, int *charset_explicit);

/**
 * @brief Restore the connection codec after the caller rules out an explicit choice.
 * @param s Borrowed session. Only an interactive menu receives a change notice.
 * @param t Borrowed terminal. RAW is untouched. A failed switch keeps the current codec.
 * @param saved Member codec or CHARSET_UNSET.
 * @param fallback Site default for unset preferences and non-menu connections.
 */
void runtime_display_restore(Session *s, Terminal *t, TerminalEncoding saved,
                             TerminalEncoding fallback);

/**
 * @brief Report rejected input and prompt only if the session remains active.
 * @param s Borrowed session after the terminal discarded the rejected line.
 * @param encoding Codec in use when the input was rejected.
 */
void runtime_display_retry(Session *s, TerminalEncoding encoding);

#endif
