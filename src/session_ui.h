#ifndef SESSION_UI_H
#define SESSION_UI_H
#include "session_core.h"
#include "messages.h"
#include "chat_types.h"
#include <stddef.h>

/**
 * @file
 * @brief Compiled terminal adapters and per-connection selection.
 *
 * The session event loop owns all UI state. Registration is an administrator
 * operation. A session copies the registry, so adapter descriptors and names
 * must outlive the session. Selection never grants account or board access.
 */

/** @brief Session owned by the event loop. */
typedef struct Session Session;

/** @brief Presentation and input flags copied from the current adapter. */
typedef struct {
    Language language; /**< Current display language. */
    int menu;          /**< Interactive menu mode. */
    int secret;        /**< Suppress normal text handling during secret input. */
    int editing;       /**< The editor owns input. */
    int chatting;      /**< Chat is active. */
    int chat_pending;  /**< A chat operation is pending. */
    int automatic;     /**< Automatic reading is active. */
    int redraw;        /**< A chat prompt needs to be redrawn. */
    int hold_input;    /**< Retain transport input until the adapter finishes its output. */
} SessionUiSnapshot;

/** @brief Transport and deadline events rendered by the active adapter. */
typedef enum {
    SESSION_NOTICE_DOOR,
    SESSION_NOTICE_PROGRESS,
    SESSION_NOTICE_TIME_WARNING,
    SESSION_NOTICE_TIME_GRACE,
    SESSION_NOTICE_IDLE_WARNING,
    SESSION_NOTICE_IDLE_CLOSED
} SessionNotice;

/** @brief Cleanup reason for logout while keeping the connection open. */
enum { SESSION_UI_LOGOUT = 3 };

/**
 * @brief Trusted, statically registered callbacks, with no dynamic plugin ABI.
 *
 * Inputs and result views are borrowed for the call. Core applies worker
 * effects before the result callback. The legacy argument carries authorized
 * worker output for compatibility rendering. Adapters do not authenticate users.
 */
typedef struct {
    const char *name;   /**< Registered profile name. */
    size_t state_size;  /**< Private bytes, initially zero and wiped before release. */
    int login_required; /**< Require login for ordinary requests. */
    /** Optional single-key mode predicate, paired with key. */
    int (*keys)(const Session *);
    /** Optional single-key input handler. */
    void (*key)(Session *, unsigned char);
    /** Copy the current presentation flags. */
    SessionUiSnapshot (*snapshot)(const Session *);
    /**
     * Clean up on disconnect (0), revocation (1), inactive state disposal (2)
     * or logout (SESSION_UI_LOGOUT). Only revocation may request notification.
     */
    void (*cleanup)(Session *, int reason, int notify);
    /** Return nonzero if the connector consumed the line. */
    int (*connector_line)(Session *, char *, size_t);
    /** Process a byte of framed input. */
    int (*binary_byte)(Session *, unsigned char, uint64_t);
    /** Supply UI context for an operation. */
    void (*prepare_request)(Session *, OperationRequest *);
    /** Prepare preferences for disconnect. */
    int (*preferences)(const Session *, OperationRequest *);
    /** Adapter state signature, or zero if unused. */
    uint64_t (*signature)(const Session *);
    /** Pause automatic reading. */
    void (*scan_pause)(Session *);
    /** Stop automatic reading. */
    void (*scan_stop)(Session *);
    /** Refresh the board view. */
    void (*board_refresh)(Session *);
    /** Refresh the view after access changes. */
    void (*access_refresh)(Session *);
    /** Leave chat after removal. */
    void (*chat_kick)(Session *);
    /** Handle a chat event. */
    int (*chat_event)(Session *, const ChatEvent *);
    /** Display a station announcement. */
    void (*announce)(Session *, const char *);
    /** Render a message with its arguments. */
    void (*notify)(Session *, MessageId, uint32_t, const char *);
    /** Handle incoming mail. */
    void (*mail_arrived)(Session *, uint32_t);
    /** Apply the current mail notification preference. */
    void (*mail_notify)(Session *, uint32_t, int, uint32_t);
    /** Notify the view of a batch transfer receipt. */
    void (*transfer_receipt)(Session *, uint32_t);
    /** Optional personal transfer source. The returned buffer is borrowed. */
    const char *(*personal_source)(const Session *, size_t *);
    /** Optional receiver invoked after checking the transfer owner. */
    int (*personal_receive)(Session *, const char *, size_t);
    /** Handle transfer completion. */
    void (*transfer_finish)(Session *, int, unsigned, uint64_t, int);
    /** Format a transport notice in the supplied buffer. */
    int (*notice)(const Session *, SessionNotice, unsigned, uint64_t, uint64_t, char *, size_t);
    /** Initialize or resume the active view. */
    void (*enter)(Session *, int initial, int menu, Language);
    /** Leave a view without freeing its slot. */
    void (*leave)(Session *);
    /** Report whether the view can be left safely. */
    int (*can_leave)(const Session *);
    /** Process a mutable, session-owned input line. */
    void (*line)(Session *, char *, size_t);
    /** Return nonzero to preserve the reading position before Core applies the result. */
    int (*keep_position)(Session *, const OperationResult *);
    /** Render a routed completion before preference restoration. */
    void (*result)(Session *, const OperationResult *legacy, SessionResultView, uint64_t,
                   int cancelled);
    /** Emit adapter-specific text. */
    void (*emit)(Session *, const char *);
    /** Display the current prompt. */
    void (*prompt)(Session *);
    /** Render a menu, optionally on explicit request. */
    void (*menu)(Session *, int);
    /** Show help for a topic. */
    void (*help)(Session *, const char *);
    /** Report whether the current input may be uppercased. */
    int (*uppercase)(const Session *, const char *, size_t);
    /** Advance the view on the event loop clock. */
    void (*tick)(Session *, uint64_t);
    /** Resume after a Door exits. */
    void (*door_finish)(Session *);
} SessionUiAdapter;

#include "ui_profile.h"
/** @brief Bounds for the adapter table and comma-separated profile names. */
enum { SESSION_UI_MAX = 16, SESSION_UI_ALLOW_MAX = SESSION_UI_MAX * (UI_PROFILE_NAME_MAX + 1) - 1 };

/** @brief Station policy for interactive choices. */
typedef enum { SESSION_UI_FIXED, SESSION_UI_MEMBERS, SESSION_UI_ALL } SessionUiPolicy;

/** @brief Validated station registry copied into each new session. */
typedef struct {
    const SessionUiAdapter *adapters[SESSION_UI_MAX]; /**< Borrowed adapters in display order. */
    unsigned count;         /**< Number of registered adapters, including disabled ones. */
    unsigned default_index; /**< Initial slot, always allowed. */
    uint32_t allowed;       /**< Each set bit permits the corresponding slot. */
    SessionUiPolicy policy; /**< Additional restrictions on interactive selection. */
} SessionUiConfig;

/** @brief Adapter bindings and saved selection for one connection. */
typedef struct {
    SessionUiConfig config;                  /**< Connection policy snapshot. */
    char preferred[UI_PROFILE_NAME_MAX + 1]; /**< Last worker-confirmed profile or empty. */
    int explicit_choice;                     /**< A manual selection takes priority over restore. */
    int restore_pending;                     /**< Retry login restoration when no longer busy. */
    const SessionUiAdapter *active; /**< Borrowed active descriptor, NULL after disposal. */
    void *state;                    /**< Alias of the current slot, never freed separately. */
    void *states[SESSION_UI_MAX];   /**< Owned private storage, allocated on demand. */
} SessionUiBinding;

/** @brief Outcome of a selection check or switch, independent of persistence. */
typedef enum {
    SESSION_UI_SELECTED,
    SESSION_UI_UNCHANGED,
    SESSION_UI_UNKNOWN,
    SESSION_UI_DENIED,
    SESSION_UI_BUSY,
    SESSION_UI_INVALID
} SessionUiSelection;

/**
 * @brief Look up the built-in RTBBS adapter independently of station policy.
 * @return Borrowed immutable descriptor with static lifetime.
 */
const SessionUiAdapter *session_ui_rtbbs(void);

/**
 * @brief Look up the built-in MMM adapter independently of station policy.
 * @return Borrowed immutable descriptor with static lifetime.
 */
const SessionUiAdapter *session_ui_mmm(void);

/**
 * @brief Look up the built-in MASH adapter independently of station policy.
 * @return Borrowed immutable descriptor with static lifetime.
 */
const SessionUiAdapter *session_ui_mash(void);

/**
 * @brief Look up the built-in KTBBS adapter independently of station policy.
 * @return Borrowed immutable descriptor with static lifetime.
 */
const SessionUiAdapter *session_ui_ktbbs(void);

/**
 * @brief Look up the built-in BIG-Model adapter independently of station policy.
 * @return Borrowed immutable descriptor with static lifetime.
 */
const SessionUiAdapter *session_ui_big_model(void);

/**
 * @brief Look up the built-in WANI-BBS adapter independently of station policy.
 * @return Borrowed immutable descriptor with static lifetime.
 */
const SessionUiAdapter *session_ui_wani_bbs(void);

/**
 * @brief Look up the built-in NET-COCK adapter independently of station policy.
 * @return Borrowed immutable descriptor with static lifetime.
 */
const SessionUiAdapter *session_ui_net_cock(void);

/**
 * @brief Look up the built-in VS adapter independently of station policy.
 * @return Borrowed immutable descriptor with static lifetime.
 */
const SessionUiAdapter *session_ui_vs(void);

/**
 * @brief Look up the built-in WWIV adapter independently of station policy.
 * @return Borrowed immutable descriptor with static lifetime.
 */
const SessionUiAdapter *session_ui_wwiv(void);

/**
 * @brief Look up the built-in ERIKA-K adapter independently of station policy.
 * @return Borrowed immutable descriptor with static lifetime.
 */
const SessionUiAdapter *session_ui_erika_k(void);

/**
 * @brief Build the registry of terminal profiles in their standard order.
 * @return A copy with RTBBS as the only enabled profile under FIXED policy.
 */
SessionUiConfig session_ui_default(void);

/**
 * @brief Show a switch hint only if another profile is currently selectable.
 * @param[in,out] s Session receiving the hint.
 */
void session_ui_menu_hint(Session *s);

/**
 * @brief List profiles in registration order.
 * @param[in,out] s Session receiving the list.
 * @param[in] interactive Nonzero for numbered choices available now, zero for
 *            the station policy and configured names in protocol form.
 */
void session_ui_list_choices(Session *s, int interactive);

/**
 * @brief Resolve a one- or two-digit menu number, preserving exact profile names.
 * @param[in] s Session whose interactive choices define the numbering.
 * @param[in] name Non-null input string.
 * @return Borrowed adapter name or the original input if no mapping applies.
 *         The caller must still check selection and respect the input lifetime.
 */
const char *session_ui_choice_name(const Session *s, const char *name);

/**
 * @brief Apply station settings only after validating the entire registry.
 * @param[in,out] config Populated adapter registry, unchanged on failure.
 * @param[in] policy Exact policy name FIXED, MEMBERS or ALL.
 * @param[in] name Registered default profile.
 * @param[in] allow Comma-separated unique registered names including the default.
 * @return One on success, zero for an invalid configuration.
 */
int session_ui_configure(SessionUiConfig *config, const char *policy, const char *name,
                         const char *allow);

/**
 * @brief Check session, transport and adapter readiness for a UI command.
 * @param[in] s Session whose current operation might prevent switching.
 * @return One if ready. This does not check the target profile or station policy.
 */
int session_ui_command_ready(const Session *s);

/**
 * @brief Probe a selection without allocating adapter state or changing views.
 * @param[in] s Session supplying the policy, identity and transport state.
 * @param[in] name Resolved profile name.
 * @return SESSION_UI_SELECTED for a possible change, SESSION_UI_UNCHANGED for
 *         the current choice or the reason for refusal. Selection checks again.
 */
SessionUiSelection session_ui_preflight(const Session *s, const char *name);

/**
 * @brief Make a manual selection without submitting a preference.
 * @param[in,out] s Session whose pending restoration is cancelled on success.
 * @param[in] name Resolved profile name.
 * @return Selection result. Reselecting the current profile is also explicit.
 */
SessionUiSelection session_ui_choose(Session *s, const char *name);

/**
 * @brief Handle the legacy RAW handshake before login on a login-required UI.
 * @param[in,out] s Ready session with an active adapter.
 * @return One after entering the RTBBS connector and queuing the RAW response.
 *         Zero leaves the line for normal dispatch. Login remains required.
 */
int session_ui_legacy_connector(Session *s);

/**
 * @brief Submit a member preference separately from selecting the adapter.
 * @param[in,out] s Session supplying the member identity.
 * @param[in] name Stable profile name to copy, or an empty string to clear it.
 * @return One if accepted for processing. Only the worker confirms persistence.
 */
int session_ui_save_choice(Session *s, const char *name);

/** @brief Immediate outcome of a manual selection and optional save request. */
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

/**
 * @brief Validate every adapter, including disabled slots, and the policy mask.
 * @param[in] config Candidate registry with descriptors and names that outlive the session.
 * @return One for a complete registry with unique names and an allowed default.
 */
int session_ui_config_valid(const SessionUiConfig *config);

/**
 * @brief Switch views without marking an explicit choice or saving preferences.
 * @param[in,out] s Session retaining the old adapter's slot for possible reuse.
 * @param[in] name Resolved profile name, borrowed only until the switch.
 * @return SESSION_UI_SELECTED after entering the new view. Allocation failure
 *         returns SESSION_UI_INVALID before leaving the old view. All other
 *         outcomes keep the current binding.
 */
SessionUiSelection session_ui_select(Session *s, const char *name);

/**
 * @brief Refresh the active view from the current member's accepted mail preference.
 * @param[in,out] s Session with a live adapter and its initialized view state.
 * @note Does nothing for guests. Does not reapply a worker result to Session Core.
 */
void session_ui_restore_mail_notify(Session *s);

/**
 * @brief Identify the active adapter.
 * @param[in] s Session whose binding is inspected.
 * @return Borrowed adapter name or NULL if no adapter is bound.
 */
const char *session_ui_name(const Session *s);

/**
 * @brief Copy current input and presentation flags.
 * @param[in] s Session whose adapter supplies the snapshot.
 * @return A value copy, zero-initialized if the adapter or its state is absent.
 */
SessionUiSnapshot session_ui_snapshot(const Session *s);

/**
 * @brief Prepare a slot for session startup or a switch, reusing existing state.
 * @param[in,out] s Session with a validated registry. Only the initial allocation
 *                  binds state when no slot is active.
 * @param[in] index Zero-based adapter slot.
 * @return One if the slot has storage, zero for an invalid index or allocation failure.
 * @pre Called by session lifecycle code, never by a UI command.
 */
int session_ui_allocate(Session *s, unsigned index);

/**
 * @brief Clean up, wipe and free all saved views except the active one.
 * @param[in,out] s Session whose inactive state must not cross an identity change.
 * @pre Called by session lifecycle code. Each cleanup runs with its own binding.
 */
void session_ui_discard_inactive(Session *s);

/**
 * @brief Clean up, wipe and free all adapter states and clear the active binding.
 * @param[in,out] s Session being torn down. Descriptors remain externally owned.
 * @pre Called by session lifecycle code after stopping normal dispatch.
 */
void session_ui_dispose(Session *s);
#endif
