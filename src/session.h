#ifndef SESSION_H
#define SESSION_H
#include "app_limits.h"
#include "connector_core.h"
#include "display_resources.h"
#include <stddef.h>
#include <stdint.h>
#include "operation.h"
#include "session_core.h"
#include "session_ui.h"
#include "traversal_core.h"
/* The adapter owns queuing/backpressure. write copies bytes synchronously and
 * returns 0 on failure. No OS handles, Telnet commands or HTTP frames here. */
typedef struct {
    void *context;
    int (*write)(void *context, const char *text, size_t size);
    unsigned (*online)(void *context);
    /* Optional for buffered transports; NULL means synchronous delivery. */
    int (*drained)(void *context);
} SessionIO;
typedef struct {
    SessionIO io;
    unsigned columns, rows;
    char display_language[DISPLAY_LANGUAGE_SIZE];
    DisplayTheme display_theme;
    int suppress_ansi;
    void (*restore_charset)(void *context, TerminalEncoding saved);
    uint64_t session_limit_at; /* Monotonic milliseconds; zero means unlimited. */
    int door;
    char upload_description[VAULT_DESCRIPTION_BYTES + 1];
    char upload_filename[VAULT_NAME_BYTES + 1];
    int upload_batch;
    unsigned transfer_protocol;
    unsigned zmodem_protocol;
    int zmodem_available;
    int zmodem;
    int zmodem_start;
    int zmodem_receive;
    uint32_t zmodem_id;
    char zmodem_text[513];
    int binary;
    int binary_allowed;
    int binary_menu;
    ConnectorReader binary_reader;
    RegistrationReceipt connector_registration;
    char connector_token[65], connector_view_nonce[33];
    char connector_update_nonce[33];
    CheckTraversal connector_check;
    int connector_check_request;
    int connector_chat_view;
    int connector_batch_update, connector_menu_mode;
    uint32_t connector_check_user, connector_check_epoch;
    int connector_finish_editor;
    int legacy_connector;
    int connector_literal;
    ConnectorBlock connector_block;
} SessionConnection;
struct Session {
    SessionUiBinding ui_binding;
    SessionCore core;
    SessionConnection connection;
};

/* A pending ZMODEM start still accepts text. A Door owns terminal output
 * but does not use file transfer shutdown or input handling. */
static inline int session_transfer_active(const Session *s) {
    return s->connection.binary || s->connection.zmodem;
}

static inline int session_binary_output(const Session *s) {
    return session_transfer_active(s) || s->connection.door;
}

/* Only for paths where both connector modes require wire output.
 * A token alone does not switch the active UI or disable every menu. */
static inline int session_uses_connector(const Session *s) {
    return s->connection.legacy_connector || *s->connection.connector_token;
}

static inline int session_ui_terminal_menu(const Session *s) {
    return session_ui_snapshot(s).menu && !session_uses_connector(s);
}

int session_init_ui(Session *, SessionIO, unsigned long id, int slot, int boards, int members,
                    int menu, Language, const SessionUiConfig *);
void session_init(Session *, SessionIO, unsigned long id, int slot, int boards, int members,
                  int menu, Language);
void session_dimensions(Session *, unsigned columns, unsigned rows);
void session_abort(Session *);
int session_logout(Session *);
/** Borrow the request. The worker copies it on acceptance. */
SessionOperationStatus session_submit(Session *, OperationRequest *);
/** Consume a non-null heap request. Wipe and free it even when submission fails. */
SessionOperationStatus session_submit_owned(Session *, OperationRequest *);
void session_notify(Session *, MessageId, uint32_t, const char *);
int session_topic_command(Session *, char *);
int session_topic_result(Session *, const OperationResult *);
/** Check a completed unread listing before requesting TOPIC_SEEN.
 * The caller must finish its row and continuation handling first.
 * Profiles with a separate latest-entry marker use their own position rule. */
int session_topic_can_mark(const Session *s, const ConferenceReply *page);
int session_notice(const Session *, SessionNotice, unsigned, uint64_t, uint64_t, char *, size_t);
void session_door_finish(Session *);
void session_scan_stop(Session *);
void session_scan_pause(Session *);
/* Invalidate board listings without changing pending/automatic reader state. */
void session_board_refresh(Session *);
/* Invalidate only access-log paging, keeping outstanding worker state. */
void session_access_refresh(Session *);
int session_auto_read(const Session *);
/** Check a committed removal against a live member and the active or pending
 * chat. The caller discards transport buffers only when this returns true. */
int session_chat_kick_target(const Session *s, uint32_t user);
void session_chat_kick(Session *);
int session_chat_event(void *, const ChatEvent *);
void session_revoke(Session *);
uint64_t session_ui_signature(const Session *);
/* NULL queries eligibility only. Otherwise zero/fill a caller-owned request.
 * Runtime allocates/enqueues it; Member Core still authorizes the saved epoch. */
int session_disconnect_preferences(const Session *, BoardRequest *);
void session_dispose(Session *);
int session_ready(const Session *);
int session_secret(const Session *);
/** Text policy for one byte only. Recheck after dispatch, even within one read. */
typedef struct {
    int secret;
    int uppercase;
    int keys;
} SessionTextInput;
SessionTextInput session_text_input(const Session *, const char *line, size_t size);
int session_uppercase(const Session *, const char *, size_t);
/* Caller retains a line while not ready; one accepted line per scheduler turn.
 * Secret input must not be echoed by adapters. Lines exclude CR/LF. */
int session_line(Session *, const char *text, size_t size, uint64_t now);
int session_keys(const Session *);
void session_key(Session *, unsigned char, uint64_t now);
void session_announce(Session *, const char *);
/* Advance the clock and enforce transport deadlines while automatic reading waits. */
void session_tick_deadlines(Session *, uint64_t now);
void session_tick(Session *, uint64_t now);
/* Runtime validates session/slot/transfer generation before delivering receipts. */
void session_transfer_receipt(Session *, uint32_t);

/** Identity captured by value at helper start. This is not an authorization. */
typedef struct {
    unsigned long session;
    uint32_t user;
    uint32_t epoch;
} SessionTransferOwner;

/** Capture once, before passing the transfer to the helper. */
SessionTransferOwner session_transfer_owner(const Session *s);

/** Borrow the current adapter's binary buffer for immediate copying. Recheck the
 * saved owner and direction first. Failure returns NULL and clears *size. */
const char *session_personal_source(const Session *s, SessionTransferOwner owner, size_t *size);

/** Offer the borrowed payload to the adapter after the terminal drain. Return
 * zero if the saved owner no longer matches or the adapter rejects it. */
int session_personal_received(Session *s, SessionTransferOwner owner, const char *text,
                              size_t size);

void session_zmodem_finish(Session *, int success, unsigned id, uint64_t size, int recovery);
void session_mail_arrived(Session *, uint32_t recipient);
/** Update the active adapter only after the session accepts the preference. */
void session_mail_notify(Session *s, uint32_t user, int deny, uint32_t revision);
/** Project only the committed mail preference from a borrowed completion.
 * The requesting connection need not be the recipient of the update. */
void session_mail_notify_result(Session *s, const OperationResult *result);
int session_binary_byte(Session *, unsigned char, uint64_t now);
void session_result(Session *, const BoardResult *, uint64_t now);
#endif
