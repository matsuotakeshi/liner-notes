#define _POSIX_C_SOURCE 200809L
#include "session.h"
#include "session_display.h"
#include "board.h"
#include "chat.h"
#include "session_io.h"
#include "terminal_pager.h"
#include "runtime_limits.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <openssl/crypto.h>

void session_abort(Session *s) {
    session_core_abort(&s->core);
}

void session_dimensions(Session *s, unsigned columns, unsigned rows) {
    TerminalDimensions size = terminal_dimensions(columns, rows);
    s->connection.columns = size.columns;
    s->connection.rows = size.rows;
}

static int enqueue_operation(void *context, const BoardRequest *q) {
    (void)context;
    return board_submit(q);
}
SessionOperationStatus session_submit(Session *s, OperationRequest *q) {
    return session_core_submit(&s->core, q, (SessionOperationPort){NULL, enqueue_operation});
}

SessionOperationStatus session_submit_owned(Session *s, OperationRequest *q) {
    SessionOperationStatus status = session_submit(s, q);
    OPENSSL_cleanse(q, sizeof(*q));
    free(q);
    return status;
}

int session_ui_allocate(Session *s, unsigned index) {
    if (index >= s->ui_binding.config.count) {
        return 0;
    }
    if (!s->ui_binding.states[index]) {
        s->ui_binding.states[index] = calloc(1, s->ui_binding.config.adapters[index]->state_size);
    }
    if (!s->ui_binding.state) {
        s->ui_binding.state = s->ui_binding.states[index];
    }
    return s->ui_binding.states[index] != NULL;
}

/* Cleanup runs with the binding of the adapter that owns each saved state. */
static void dispose_state(Session *s, unsigned index) {
    if (!s->ui_binding.states[index]) {
        return;
    }
    const SessionUiAdapter *active = s->ui_binding.active;
    void *state = s->ui_binding.state;
    s->ui_binding.active = s->ui_binding.config.adapters[index];
    s->ui_binding.state = s->ui_binding.states[index];
    int current = s->ui_binding.state == state;
    s->ui_binding.active->cleanup(s, current ? 0 : 2, 0);
    OPENSSL_cleanse(s->ui_binding.state, s->ui_binding.active->state_size);
    free(s->ui_binding.state);
    s->ui_binding.states[index] = NULL;
    s->ui_binding.active = active;
    s->ui_binding.state = current ? NULL : state;
}

void session_ui_discard_inactive(Session *s) {
    for (unsigned i = 0; i < s->ui_binding.config.count; i++) {
        if (s->ui_binding.states[i] != s->ui_binding.state) {
            dispose_state(s, i);
        }
    }
}

void session_ui_dispose(Session *s) {
    for (unsigned i = 0; i < s->ui_binding.config.count; i++) {
        dispose_state(s, i);
    }
    s->ui_binding.state = NULL;
    s->ui_binding.active = NULL;
}

int session_init_ui(Session *s, SessionIO io, unsigned long id, int slot, int boards, int members,
                    int menu, Language language, const SessionUiConfig *config) {
    SessionUiConfig defaults = session_ui_default();
    if (!config) {
        config = &defaults;
    }
    memset(s, 0, sizeof(*s));
    if (!session_ui_config_valid(config) || !io.write) {
        return 0;
    }
    s->ui_binding.config = *config;
    s->ui_binding.active = config->adapters[config->default_index];
    s->connection.io = io;
    session_core_init(&s->core, id, slot, boards, members);
    s->core.login_required = s->ui_binding.active->login_required;
    s->connection.binary_allowed = 1;
    session_dimensions(s, 80, 24);
    if (!session_ui_allocate(s, config->default_index)) {
        session_abort(s);
        return 0;
    }
    session_display_init_language(s);
    session_display_init_theme(s);
    s->ui_binding.active->enter(s, 1, menu, language);
    return s->core.active;
}

void session_init(Session *s, SessionIO io, unsigned long id, int slot, int boards, int members,
                  int menu, Language language) {
    (void)session_init_ui(s, io, id, slot, boards, members, menu, language, NULL);
}

void session_dispose(Session *s) {
    connector_block_clear(&s->connection.connector_block);
    session_core_abort(&s->core);
    if (s->ui_binding.state) {
        chat_disconnect(s->core.id);
    }
    session_ui_dispose(s);
    OPENSSL_cleanse(s, sizeof(*s));
}

int session_ready(const Session *s) {
    return session_core_live(&s->core) && !s->core.wake && !s->core.pending &&
           !s->connection.zmodem && !session_ui_snapshot(s).hold_input;
}

int session_secret(const Session *s) {
    return session_ui_snapshot(s).secret;
}

int session_line(Session *s, const char *text, size_t size, uint64_t now) {
    if (!session_ready(s)) {
        return 0;
    }
    if (size > ln_limit("INPUT", INPUT_LINE_MAX) || memchr(text, 0, size)) {
        session_abort(s);
        return 0;
    }
    char line[INPUT_LINE_MAX + 1];
    memcpy(line, text, size);
    line[size] = 0;
    s->core.now = now;
    if (size == 3 && !memcmp(line, "RAW", 3) && session_ui_legacy_connector(s)) {
        OPENSSL_cleanse(line, sizeof(line));
        return 1;
    }
    if (s->ui_binding.active->connector_line(s, line, size)) {
        OPENSSL_cleanse(line, sizeof(line));
        return 1;
    }
    s->ui_binding.active->line(s, line, size);
    OPENSSL_cleanse(line, sizeof(line));
    return 1;
}

void session_key(Session *s, unsigned char key, uint64_t now) {
    if (!session_ready(s) || !session_keys(s)) {
        return;
    }
    s->core.now = now;
    s->ui_binding.active->key(s, key);
}

void session_revoke(Session *s) {
    int notify = session_core_live(&s->core);
    int transport = session_binary_output(s);
    session_core_revoke(&s->core);
    session_display_init_theme(s);
    chat_disconnect(s->core.id);
    board_conference_session(s->core.slot, 0, 0, 0);
    session_ui_discard_inactive(s);
    if (s->ui_binding.active && s->ui_binding.state) {
        s->ui_binding.active->cleanup(s, 1, notify && !transport);
    }
    if (transport) {
        session_abort(s);
    }
}
int session_logout(Session *s) {
    if (!session_core_logout(&s->core)) {
        return 0;
    }
    session_display_init_theme(s);
    if (s->connection.restore_charset) {
        s->connection.restore_charset(s->connection.io.context, CHARSET_UNSET);
    }
    chat_disconnect(s->core.id);
    if (s->ui_binding.state) {
        s->ui_binding.active->cleanup(s, SESSION_UI_LOGOUT, 0);
    }
    s->connection.connector_check = (CheckTraversal){0};
    s->connection.connector_check_user = 0;
    s->connection.connector_check_epoch = 0;
    board_conference_session(s->core.slot, 0, 0, 0);
    session_ui_discard_inactive(s);
    s->ui_binding.preferred[0] = 0;
    s->ui_binding.explicit_choice = 0;
    s->ui_binding.restore_pending = 0;
    return 1;
}

void session_impl_binary_frame(Session *s, unsigned char kind, const void *data, size_t size) {
    unsigned char frame[BOARD_REPLY + BINARY_V1_PREFIX_BYTES + 1];
    size_t written;
    if (!connector_frame_encode(kind, data, size, BOARD_REPLY, frame, sizeof(frame), &written)) {
        session_abort(s);
        return;
    }
    if (!s->connection.io.write(s->connection.io.context, (char *)frame, written)) {
        session_abort(s);
    }
}

void session_impl_queue_text(Session *s, const char *text) {
    if (s->core.active && !s->connection.io.write(s->connection.io.context, text, strlen(text))) {
        session_abort(s);
    }
}

void session_send_probe(Session *s) {
    char greeting[64];
    snprintf(greeting, sizeof(greeting), "RTBBS-PROBE %lu\r\n", s->core.id);
    session_impl_queue_text(s, greeting);
}

int session_queue_text_callback(void *context, const char *text) {
    Session *s = context;
    session_impl_queue_text(s, text);
    return s->core.active;
}
