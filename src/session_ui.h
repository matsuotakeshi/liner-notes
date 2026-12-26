#ifndef SESSION_UI_H
#define SESSION_UI_H
#include "session_core.h"
#include "messages.h"
#include "chat_types.h"
#include <stddef.h>

typedef struct Session Session;
typedef struct {
    Language language;
    int menu, secret, editing, chatting, chat_pending, automatic, redraw;
    int hold_input; /* Retain transport input until the adapter finishes its current output. */
} SessionUiSnapshot;
typedef enum {
    SESSION_NOTICE_DOOR,
    SESSION_NOTICE_PROGRESS,
    SESSION_NOTICE_TIME_WARNING,
    SESSION_NOTICE_TIME_GRACE,
    SESSION_NOTICE_IDLE_WARNING,
    SESSION_NOTICE_IDLE_CLOSED
} SessionNotice;
/* Compiled, trusted adapters only: this is not a dynamically loaded plugin ABI.
 * Callbacks run on the Session event loop. Inputs/views are borrowed for the call.
 * Core receives worker effects BEFORE result; callbacks never authenticate users.
 * legacy is authorized worker output for compatibility renderers, not a wire API.
 */
enum { SESSION_UI_LOGOUT = 3 };
typedef struct {
    const char *name;
    size_t state_size; /* zero-initialized private bytes; cleared before free */
    int login_required;
    int (*keys)(const Session *);
    void (*key)(Session *, unsigned char);
    SessionUiSnapshot (*snapshot)(const Session *);
    /* 0 disconnect, 1 revoke, 2 discard inactive state, SESSION_UI_LOGOUT resets the active view. */
    void (*cleanup)(Session *, int reason, int notify);
    int (*connector_line)(Session *, char *, size_t);
    int (*binary_byte)(Session *, unsigned char, uint64_t);
    void (*prepare_request)(Session *, OperationRequest *);
    int (*preferences)(const Session *, OperationRequest *);
    uint64_t (*signature)(const Session *);
    void (*scan_pause)(Session *);
    void (*scan_stop)(Session *);
    void (*board_refresh)(Session *);
    void (*access_refresh)(Session *);
    void (*chat_kick)(Session *);
    int (*chat_event)(Session *, const ChatEvent *);
    void (*announce)(Session *, const char *);
    void (*notify)(Session *, MessageId, uint32_t, const char *);
    void (*mail_arrived)(Session *, uint32_t);
    void (*mail_notify)(Session *, uint32_t, int, uint32_t);
    void (*transfer_receipt)(Session *, uint32_t);
    const char *(*personal_source)(const Session *, size_t *);
    int (*personal_receive)(Session *, const char *, size_t);
    void (*transfer_finish)(Session *, int, unsigned, uint64_t, int);
    int (*notice)(const Session *, SessionNotice, unsigned, uint64_t, uint64_t, char *, size_t);
    void (*enter)(Session *, int initial, int menu, Language);
    void (*leave)(Session *);
    int (*can_leave)(const Session *);
    void (*line)(Session *, char *, size_t);
    int (*keep_position)(Session *, const OperationResult *);
    void (*result)(Session *, const OperationResult *legacy, SessionResultView, uint64_t,
                   int cancelled);
    void (*emit)(Session *, const char *);
    void (*prompt)(Session *);
    void (*menu)(Session *, int);
    void (*help)(Session *, const char *);
    int (*uppercase)(const Session *, const char *, size_t);
    void (*tick)(Session *, uint64_t);
    void (*door_finish)(Session *);
} SessionUiAdapter;

#include "ui_profile.h"
enum { SESSION_UI_MAX = 16, SESSION_UI_ALLOW_MAX = SESSION_UI_MAX * (UI_PROFILE_NAME_MAX + 1) - 1 };
typedef enum { SESSION_UI_FIXED, SESSION_UI_MEMBERS, SESSION_UI_ALL } SessionUiPolicy;
typedef struct {
    const SessionUiAdapter *adapters[SESSION_UI_MAX];
    unsigned count, default_index;
    uint32_t allowed; /* bits refer to adapters[]; default must be allowed */
    SessionUiPolicy policy;
} SessionUiConfig;
typedef struct {
    SessionUiConfig config; /* per-connection policy snapshot */
    char preferred[UI_PROFILE_NAME_MAX + 1];
    int explicit_choice, restore_pending;
    const SessionUiAdapter *active;
    void *state;
    void *states[SESSION_UI_MAX];
} SessionUiBinding;
typedef enum {
    SESSION_UI_SELECTED,
    SESSION_UI_UNCHANGED,
    SESSION_UI_UNKNOWN,
    SESSION_UI_DENIED,
    SESSION_UI_BUSY,
    SESSION_UI_INVALID
} SessionUiSelection;

const SessionUiAdapter *session_ui_rtbbs(void);
const SessionUiAdapter *session_ui_mmm(void);
const SessionUiAdapter *session_ui_mash(void);
const SessionUiAdapter *session_ui_ktbbs(void);
const SessionUiAdapter *session_ui_big_model(void);
const SessionUiAdapter *session_ui_wani_bbs(void);
const SessionUiAdapter *session_ui_net_cock(void);
const SessionUiAdapter *session_ui_vs(void);
const SessionUiAdapter *session_ui_wwiv(void);
const SessionUiAdapter *session_ui_erika_k(void);
SessionUiConfig session_ui_default(void);
void session_ui_menu_hint(Session *);
void session_ui_list_choices(Session *, int interactive);
const char *session_ui_choice_name(const Session *, const char *);
int session_ui_configure(SessionUiConfig *, const char *, const char *, const char *);
int session_ui_command_ready(const Session *);
SessionUiSelection session_ui_preflight(const Session *, const char *);
SessionUiSelection session_ui_choose(Session *, const char *);
int session_ui_legacy_connector(Session *);
int session_ui_save_choice(Session *, const char *);
typedef enum {
    UI_CHOICE_SAVE_PENDING,
    UI_CHOICE_SESSION_ONLY,
    UI_CHOICE_SAVE_FAILED,
    UI_CHOICE_BUSY,
    UI_CHOICE_UNAVAILABLE
} SessionUiChoice;

/**
 * @brief Apply a terminal choice and submit the member preference if applicable.
 * @param[in,out] s Session whose adapter may change before the save request.
 * @param[in] name Borrowed, resolved profile name. Ignored when resetting.
 * @param[in] reset Select the station default and request removal of the preference.
 * @return A pending save requires a separate completion. A failed save keeps the UI.
 */
SessionUiChoice session_ui_apply_choice(Session *s, const char *name, int reset);
/* Config is copied; immutable adapters and their names must outlive the Session.
 * Registration/configuration is administrator-side C API, never client input.
 */
int session_ui_config_valid(const SessionUiConfig *);
SessionUiSelection session_ui_select(Session *, const char *name);
const char *session_ui_name(const Session *);
SessionUiSnapshot session_ui_snapshot(const Session *);
/* Session lifecycle only; no UI command should call these ownership helpers. */
int session_ui_allocate(Session *, unsigned index);
void session_ui_discard_inactive(Session *);
void session_ui_dispose(Session *);
#endif
