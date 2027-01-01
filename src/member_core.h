#ifndef MEMBER_CORE_H
#define MEMBER_CORE_H
#include <stdint.h>
#include "locale_tag.h"
#include "display_theme.h"
#include "terminal_encoding.h"
#include <stddef.h>
#include "chat_preferences.h"
#include "member_fields.h"
#include "group_epoch.h"
#include "member_removal.h"

/** @file
 * @brief Account operations serialized on the worker.
 *
 * The session supplies an authenticated ID and epoch. A NULL actor denotes
 * a guest. The worker rechecks authority without cached privilege flags.
 * Callers provide independent, non-NULL output buffers and read results
 * only after MEMBER_CORE_OK. Inputs are borrowed only during the call.
 * A failed readback can clear the result without rolling back a write.
 * These operations neither render UI nor access sockets.
 */

/** @brief Session identity rechecked on each call. */
typedef struct {
    uint32_t user;  /**< Authenticated account ID, zero for a guest. */
    uint32_t epoch; /**< Authentication generation supplied by the session. */
} MemberActor;

/** @brief Operation status, distinguishing denial, invalid input and store failures. */
typedef enum {
    MEMBER_CORE_OK,
    MEMBER_CORE_REVOKED,
    MEMBER_CORE_STORAGE,
    MEMBER_CORE_MODERATION_STORAGE,
    MEMBER_CORE_ADMIN_REQUIRED,
    MEMBER_CORE_NOT_FOUND,
    MEMBER_CORE_INVALID,
    MEMBER_CORE_PROTECTED,
    MEMBER_CORE_EXTRAS_STORAGE,
    MEMBER_CORE_MODERATION_UNCERTAIN,
    MEMBER_CORE_LOGIN_REQUIRED,
    MEMBER_CORE_RIGHTS_INVALID,
    MEMBER_CORE_STATE,
    MEMBER_CORE_PASSWORD,
    MEMBER_CORE_PREFERENCES,
    MEMBER_CORE_PROFILE_TEXT,
    MEMBER_CORE_PROFILE_ADMINISTRATOR,
    MEMBER_CORE_PROFILE_UNAVAILABLE,
    MEMBER_CORE_PROFILE_SEARCH_DENIED,
    MEMBER_CORE_PROFILE_EDIT,
    MEMBER_CORE_APPLICATION_INVALID,
    MEMBER_CORE_SETTINGS_STORAGE
} MemberOutcome;

/** @brief Effective role for this request only. */
typedef enum {
    MEMBER_ROLE_NONE,
    MEMBER_ROLE_GUEST,
    MEMBER_ROLE_MEMBER,
    MEMBER_ROLE_ADMIN
} MemberRole;

/** @brief Directory status, with pending taking precedence over suspension. */
typedef enum { MEMBER_STATE_ACTIVE, MEMBER_STATE_PENDING, MEMBER_STATE_SUSPENDED } MemberState;

/** @brief Stored identity and status without private profile data. */
typedef struct {
    uint32_t id;       /**< Allocated account ID. */
    char name[33];     /**< Owned login name. */
    MemberState state; /**< Status at lookup. */
} MemberSummary;

/** @brief Directory page with one eligible account of lookahead. */
typedef struct {
    uint32_t next;         /**< First undisplayed eligible ID or zero at end. */
    unsigned count;        /**< Number of populated rows. */
    MemberSummary rows[8]; /**< Owned summaries in ID order. */
} MemberPage;

/**
 * @brief Read the current session role, including guest access.
 * @param[in] actor Session identity or NULL for a guest.
 * @param[out] out Effective role, MEMBER_ROLE_NONE on error.
 * @return MEMBER_CORE_OK on read or the authorization or storage error.
 */
MemberOutcome member_core_role(const MemberActor *actor, MemberRole *out);

/**
 * @brief List stored accounts for an administrator.
 *
 * The next cursor skips gaps. A start beyond the last ID yields an empty page. Pending status
 * takes precedence over suspension. A summary exposes no private fields and gives no
 * assurance of login eligibility.
 *
 * @param[in] actor Administrator identity and epoch.
 * @param[in] start Inclusive starting ID, zero starts at one.
 * @param[out] out Owned page, empty on failure including lookahead failure.
 * @return MEMBER_CORE_OK on read or the authorization or storage error.
 */
MemberOutcome member_core_list(const MemberActor *actor, uint32_t start, MemberPage *out);

/**
 * @brief Look up one stored account as administrator.
 * @param[in] actor Administrator identity and epoch.
 * @param[in] target Explicit target account ID.
 * @param[out] out Owned summary.
 * @return MEMBER_CORE_OK, MEMBER_CORE_NOT_FOUND or the authorization or storage error.
 */
MemberOutcome member_core_get(const MemberActor *actor, uint32_t target, MemberSummary *out);

/** @brief Committed credential generation for the caller to publish. */
typedef struct {
    uint32_t user;  /**< Account to notify, zero when no change is published. */
    uint32_t epoch; /**< Credential generation for that account. */
} MemberChange;

/**
 * @brief Suspend or resume another account.
 *
 * Self and protected targets are excluded. The worker checks combined audit capacity before
 * writing. The moderation store handles repeated requests, audit publication and epochs. The
 * caller invalidates connections on success. Resuming leaves pending and deleted account
 * restrictions intact.
 *
 * @param[in] actor Administrator identity and epoch.
 * @param[in] target Explicit target account ID.
 * @param[in] suspend One to suspend or zero to resume.
 * @param[out] out Resulting account and epoch, including for an idempotent request.
 * @return MEMBER_CORE_OK with the resulting epoch or the rejection or audit error.
 */
MemberOutcome member_core_suspend(const MemberActor *actor, uint32_t target, int suspend,
                                  MemberChange *out);

/**
 * @brief List active pending accounts for an administrator.
 *
 * Guests receive MEMBER_CORE_LOGIN_REQUIRED. The next cursor points to the first undisplayed
 * pending account.
 *
 * @param[in] actor Administrator identity and epoch.
 * @param[in] start Inclusive starting ID, zero starts at one.
 * @param[out] out Pending account summaries only.
 * @return MEMBER_CORE_OK for a page or the authorization or storage error.
 */
MemberOutcome member_core_applications(const MemberActor *actor, uint32_t start, MemberPage *out);

/**
 * @brief Approve an active pending account.
 *
 * Only a committed approval advances the epoch. The caller forwards the result to the
 * runtime. Repeated approval fails and all other rights stay unchanged.
 *
 * @param[in] actor Administrator identity and epoch.
 * @param[in] target Pending account ID.
 * @param[out] out Committed account and epoch to publish once.
 * @return MEMBER_CORE_OK after approval or the authority, state or storage error.
 */
MemberOutcome member_core_approve(const MemberActor *actor, uint32_t target, MemberChange *out);

/** Own rights, or another active account for a global administrator. target is
 * explicit (not zero-as-self). Group indexes 0..99 represent groups 1..100.
 * This snapshot is descriptive, never an authorization token. */
typedef struct {
    uint32_t user;             /**< Account described. */
    int level;                 /**< Access level. */
    unsigned char groups[100]; /**< Membership flags indexed by group number minus one. */
    MemberState state;         /**< Current account status. */
} MemberRights;

/**
 * @brief Read own or administrator-authorized rights, clearing the snapshot on failure.
 * @param[in] actor Authenticated account and epoch.
 * @param[in] target Own ID or another active account for an administrator.
 * @param[out] out Owned rights snapshot.
 * @return MEMBER_CORE_OK on read or the authorization or storage error.
 */
MemberOutcome member_core_rights(const MemberActor *actor, uint32_t target, MemberRights *out);

/**
 * @brief Set an account level as administrator.
 *
 * Groups and pending or suspended state remain intact. A changed level advances the epoch
 * once after durable storage. Setting the current level leaves the epoch unchanged.
 *
 * @param[in] actor Administrator identity and epoch.
 * @param[in] target Explicit target account ID.
 * @param[in] level Requested level from zero to five.
 * @param[out] out Account and epoch to publish, both zero on a successful no-op.
 * @return MEMBER_CORE_OK or the authorization, input or storage error.
 */
MemberOutcome member_core_level(const MemberActor *actor, uint32_t target, unsigned level,
                                MemberChange *out);

/**
 * @brief Change group membership for one active account.
 *
 * Global administrators can manage any active target. A SIGOP needs authority on the current
 * board and a group in that board's ACL. Protected targets require a global administrator.
 * Each call rechecks authority. Only committed changes advance the epoch.
 *
 * @param[in] actor Current administrator or delegated board operator.
 * @param[in] board Board used for the delegation check.
 * @param[in] target Explicit target account ID.
 * @param[in] group Group number from 1 through 100.
 * @param[in] add One to join, zero to leave.
 * @param[out] out Account and epoch to publish, both zero on a successful no-op.
 * @return MEMBER_CORE_OK or the authorization, input or storage error.
 */
MemberOutcome member_core_group(const MemberActor *actor, uint32_t board, uint32_t target,
                                unsigned group, int add, MemberChange *out);

/** @brief Ordinary or administrator query, approval or scoped rights change. */
typedef enum {
    MEMBER_RIGHTS_QUERY,
    MEMBER_RIGHTS_ADMIN_QUERY,
    MEMBER_RIGHTS_APPROVE,
    MEMBER_RIGHTS_LEVEL,
    MEMBER_RIGHTS_ADD_GROUP,
    MEMBER_RIGHTS_DROP_GROUP
} MemberRightsAction;

/** @brief One typed request without caller-provided privilege flags. */
typedef struct {
    MemberRightsAction action; /**< Operation to authorize. */
    uint32_t target;           /**< Explicit account ID. */
    uint32_t board;            /**< Delegation context for group operations. */
    unsigned value;            /**< New level or group number, depending on action. */
} MemberRightsRequest;

/** @brief Authorized snapshot and any required invalidation. */
typedef struct {
    MemberRights rights; /**< Current rights after a successful operation. */
    MemberChange change; /**< Epoch publication for a committed change. */
} MemberRightsResult;

/**
 * @brief Return current rights together with the result of the operation.
 *
 * A successful no-op includes the rights snapshot. Use it directly because a change can
 * invalidate the actor's epoch. A SIGOP who changes membership gains no general query rights.
 *
 * @param[in] actor Authenticated account and epoch.
 * @param[in] request Borrowed query or mutation for one explicit target.
 * @param[out] out Current rights plus the change to publish, if any.
 * @return MEMBER_CORE_OK or the authorization, input or storage error.
 */
MemberOutcome member_core_manage_rights(const MemberActor *actor,
                                        const MemberRightsRequest *request,
                                        MemberRightsResult *out);

/** Global-admin bulk group migration, groups 1..100 and distinct. Store commits
 * one record even with no source memberships. Then all named account epochs
 * advance, including pending/suspended/retired/protected accounts. Caller
 * publishes vault notifications through the inclusive bound and revokes other
 * connections; actor_epoch keeps this administrator's current connection alive.
 * Worker serializes the commit and publication; this result is not reusable. */
typedef GroupEpochChange MemberGroupMove;

/**
 * @brief Move group membership in bulk and return the inclusive publication bound.
 * @param[in] actor Administrator identity and epoch.
 * @param[in] from Source group number.
 * @param[in] to Different destination group number.
 * @param[out] out Single-use range and new epoch for the initiating connection.
 * @return MEMBER_CORE_OK after saving or the authorization, input or storage error.
 */
MemberOutcome member_core_group_move(const MemberActor *actor, unsigned from, unsigned to,
                                     MemberGroupMove *out);

/**
 * @brief Retire, reject or remove an account while preserving its ID and login.
 *
 * Retirement always applies to the actor. Other actions require global administrator
 * authority and cannot target the actor. Protected accounts are excluded. The store validates
 * pending state before committing and the worker advances one epoch on success.
 *
 * @param[in] actor Authenticated account and epoch.
 * @param[in] target Account ID, ignored for retirement.
 * @param[in] kind Removal code from member_removal.h.
 * @param[out] out Committed account and epoch to publish once.
 * @return MEMBER_CORE_OK after removal or the authority, state or storage error.
 */
MemberOutcome member_core_remove(const MemberActor *actor, uint32_t target, unsigned kind,
                                 MemberChange *out);

/**
 * @brief Check whether an administrator may prompt for a password reset.
 *
 * This read-only check verifies the target name and protection policy. The store decides
 * final eligibility. Both reset and owner password changes borrow terminated secrets. The
 * caller must erase them on every path. The store verifies the current password where
 * required and handles hashing and durable sync.
 *
 * @param[in] actor Administrator identity and epoch.
 * @param[in] target Named account other than self or a protected account.
 * @return MEMBER_CORE_OK permits a prompt only. The write repeats the checks.
 */
MemberOutcome member_core_reset_check(const MemberActor *actor, uint32_t target);

/**
 * @brief Reauthorize before applying an administrator reset.
 *
 * The caller revokes the target's old connections after successful publication.
 *
 * @param[in] actor Administrator identity and epoch.
 * @param[in] target Explicit target account ID.
 * @param[in] replacement Borrowed replacement password, cleared by the caller.
 * @param[out] out Committed account and epoch to publish once.
 * @return MEMBER_CORE_OK on durable success or the admission, password or storage error.
 */
MemberOutcome member_core_reset_password(const MemberActor *actor, uint32_t target,
                                         const char *replacement, MemberChange *out);

/**
 * @brief Change the signed-in account password after verifying the current one.
 *
 * The adapter retains the issuing connection when publishing the new epoch.
 *
 * @param[in] actor Authenticated account and epoch.
 * @param[in] current Borrowed current password, cleared by the caller.
 * @param[in] replacement Borrowed new password, cleared by the caller.
 * @param[out] out Committed account and epoch to publish once.
 * @return MEMBER_CORE_OK on durable success or the admission, password or storage error.
 */
MemberOutcome member_core_password(const MemberActor *actor, const char *current,
                                   const char *replacement, MemberChange *out);

/** Actor-owned display preferences; no target parameter or credential changes.
 * present=0 is a successful missing record. Legacy zero dimensions are kept.
 * Save ignores input.present and returns the persisted snapshot. Inputs/outputs
 * must not overlap. Store owns auxiliary bounds and duplicate suppression. */
typedef struct {
    int present;      /**< Nonzero if a record exists. */
    int language;     /**< Legacy language selection. */
    int pager;        /**< Page pause flag. */
    int editor;       /**< Editor preference. */
    unsigned columns; /**< Terminal width. */
    unsigned rows;    /**< Terminal height. */
    unsigned aux;     /**< Auxiliary preference value. */
} MemberPreferences;

/**
 * @brief Read the stored terminal preferences.
 *
 * A missing record succeeds with present equal to zero.
 *
 * @param[in] actor Authenticated account and epoch.
 * @param[out] out Owned settings or an empty record.
 * @return MEMBER_CORE_OK on read or the authorization or storage error.
 */
MemberOutcome member_core_preferences(const MemberActor *actor, MemberPreferences *out);

/**
 * @brief Save preferences and read them back once.
 * @param[in] actor Authenticated account and epoch.
 * @param[in] input Borrowed settings. The present flag is ignored.
 * @param[out] out Independent copy read from storage.
 * @return MEMBER_CORE_OK on readback. A failed read does not undo a committed save.
 */
MemberOutcome member_core_save_preferences(const MemberActor *actor, const MemberPreferences *input,
                                           MemberPreferences *out);

/**
 * @brief Read the owner's preferred UI or an empty string for station selection.
 * @param[in] actor Authenticated account and epoch.
 * @param[out] out 32-byte destination for the terminated UI identifier.
 * @return MEMBER_CORE_OK on read or the authorization or storage error.
 */
MemberOutcome member_core_ui_get(const MemberActor *actor, char out[32]);

/**
 * @brief Store a syntactically valid UI identifier or clear it with the empty string.
 * @param[in] actor Authenticated account and epoch.
 * @param[in] name Borrowed terminated UI identifier or empty string.
 * @return MEMBER_CORE_OK or the authorization, validation or settings error.
 */
MemberOutcome member_core_ui_save(const MemberActor *actor, const char *name);

/**
 * @brief Read the saved language tag into caller storage, including its terminator.
 * @param[in] actor Authenticated account and epoch.
 * @param[out] out Destination of LOCALE_TAG_SIZE bytes.
 * @return MEMBER_CORE_OK on read or the authorization or storage error.
 */
MemberOutcome member_core_language_get(const MemberActor *actor, char out[LOCALE_TAG_SIZE]);

/**
 * @brief Validate and save a locale tag.
 * This does not switch the live UI.
 * @param[in] actor Authenticated account and epoch.
 * @param[in] tag Borrowed locale identifier.
 * @return MEMBER_CORE_OK or the authorization, validation or settings error.
 */
MemberOutcome member_core_language_save(const MemberActor *actor, const char *tag);

/**
 * @brief Fetch the stored theme.
 * The output starts at DISPLAY_THEME_UNSET.
 * @param[in] actor Authenticated account and epoch.
 * @param[out] out Stored theme or the unset value.
 * @return MEMBER_CORE_OK on read or the authorization or storage error.
 */
MemberOutcome member_core_theme_get(const MemberActor *actor, DisplayTheme *out);

/**
 * @brief Save a valid theme or clear the preference with DISPLAY_THEME_UNSET.
 * @param[in] actor Authenticated account and epoch.
 * @param[in] theme Requested color preference.
 * @return MEMBER_CORE_OK or the authorization, validation or settings error.
 */
MemberOutcome member_core_theme_save(const MemberActor *actor, DisplayTheme theme);

/**
 * @brief Fetch the saved terminal encoding, starting with CHARSET_UNSET.
 * @param[in] actor Authenticated account and epoch.
 * @param[out] out Stored encoding or the unset value.
 * @return MEMBER_CORE_OK on read or the authorization or storage error.
 */
MemberOutcome member_core_charset_get(const MemberActor *actor, TerminalEncoding *out);

/**
 * @brief Store a valid encoding or CHARSET_UNSET.
 * No bytes are transcoded here.
 * @param[in] actor Authenticated account and epoch.
 * @param[in] encoding Requested terminal encoding or unset value.
 * @return MEMBER_CORE_OK or the authorization, validation or settings error.
 */
MemberOutcome member_core_charset_save(const MemberActor *actor, TerminalEncoding encoding);

/** Owned display choices for a new session, before station policy is applied. */
typedef struct {
    char ui[32];                    /**< Preferred UI or empty for station selection. */
    char language[LOCALE_TAG_SIZE]; /**< Empty if no usable language was read. */
    DisplayTheme theme;             /**< DISPLAY_THEME_UNSET selects the station theme. */
    TerminalEncoding charset;       /**< CHARSET_UNSET leaves the transport choice open. */
} MemberLoginDisplay;

/**
 * @brief Read the required UI preference, then independent optional settings in login order.
 * @param[in] actor Borrowed, authenticated account and epoch.
 * @param[out] out Caller-owned choices. No usable choices on failure.
 * @return UI lookup outcome, or MEMBER_CORE_INVALID for a missing destination.
 * @note An absent UI preference is valid. A failed UI lookup stops the reads.
 *       A failed optional lookup resets only that field. Nothing is saved or applied.
 */
MemberOutcome member_core_login_display(const MemberActor *actor, MemberLoginDisplay *out);

/** Own-account mail arrival setting. Query is read-only; ON/OFF retain store
 * duplicate suppression and revision-overflow handling. Only success returns
 * a user/revision snapshot for the caller to publish to live sessions. Core
 * retains no connection and never changes credential epochs. */
typedef enum { MEMBER_NOTIFY_QUERY, MEMBER_NOTIFY_ON, MEMBER_NOTIFY_OFF } MemberNotifyAction;

/** @brief Mail arrival state to publish after successful readback. */
typedef struct {
    uint32_t user;     /**< Owner ID. */
    uint32_t revision; /**< Notification revision, independent of authentication. */
    int deny;          /**< Nonzero to suppress notifications. */
} MemberMailNotify;

/**
 * @brief Return the owner and revision for publication only after successful readback.
 * @param[in] actor Authenticated account and epoch.
 * @param[in] action Query, enable or disable arrival notifications.
 * @param[out] out Notification preference and revision to publish.
 * @return MEMBER_CORE_OK after readback or the admission, action or storage error.
 */
MemberOutcome member_core_mail_notify(const MemberActor *actor, MemberNotifyAction action,
                                      MemberMailNotify *out);

/** Admin-only chat removal order, committed to moderation audit before output.
 * login is borrowed (1..32 bytes, exact case); no pointer is retained. Existing
 * named targets remain eligible regardless of connection/account status.
 * Self/protected targets are denied. Caller applies the successful order only
 * to chat connections; this does not suspend accounts or change epochs. */
typedef struct {
    uint32_t user; /**< Account named in the audit order. */
    char name[33]; /**< Copied login for that account. */
} MemberChatKick;

/**
 * @brief Commit a chat removal order and return an owned copy of the target name.
 * @param[in] actor Administrator identity and epoch.
 * @param[in] login Exact target login, borrowed for this call.
 * @param[out] out Owned order, empty on failure.
 * @return MEMBER_CORE_OK for an accepted order. The caller performs removal from chat.
 */
MemberOutcome member_core_chat_kick(const MemberActor *actor, const char *login,
                                    MemberChatKick *out);

/**
 * @brief Read or change the current member's chat settings.
 *
 * Mute operations require an exact login of 1 to 32 bytes. Errors clear all 32 slots.
 * Preference revisions are independent of credential epochs.
 *
 * @param[in] actor Authenticated account and epoch.
 * @param[in] action Read, change reception or edit a mute entry.
 * @param[in] login Exact login for mute changes only, NULL otherwise.
 * @param[out] out Owned settings for the actor.
 * @return MEMBER_CORE_OK or the authorization, input or storage error.
 */
MemberOutcome member_core_chat_preferences(const MemberActor *actor, ChatPreferenceAction action,
                                           const char *login, ChatPreferences *out);

/**
 * @brief Update one field for the current account.
 *
 * Each write checks the actor and compatibility policy. Under RTBBS policy only
 * administrators can edit their birthday and address here. The profile store validates fields
 * and UTF-8 and owns the journal and audit entry. No private text is returned.
 *
 * @param[in] actor Authenticated account and epoch.
 * @param[in] field Field index including the private editing buffer.
 * @param[in] text Borrowed terminated field value.
 * @return MEMBER_CORE_OK or the identity, policy, text or store error.
 */
MemberOutcome member_core_profile_set(const MemberActor *actor, unsigned field, const char *text);

/**
 * @brief Update one of the signed-in member's legacy single-line fields.
 * @param actor Borrowed session identity, rechecked before writing.
 * @param field Handle (0, 80 bytes) or bio through contact (1..6, 320 bytes).
 * @param text Borrowed NUL-terminated string. Empty clears the field.
 * @return PROFILE_TEXT for invalid line syntax, then the normal identity or
 * storage result. A store rejection maps to EXTRAS_STORAGE for these commands.
 */
MemberOutcome member_core_profile_line_set(const MemberActor *actor, unsigned field,
                                           const char *text);

/**
 * @brief Update the visibility of an owned profile field.
 *
 * Mode 0 is private, 1 is members only and 2 exposes just the birthday month and day. The
 * adapter refreshes the board only after success.
 *
 * @param[in] actor Authenticated account and epoch.
 * @param[in] field Profile field index excluding the buffer.
 * @param[in] mode Visibility supported for this field.
 * @return MEMBER_CORE_OK or the authorization, input or storage error.
 */
MemberOutcome member_core_profile_visibility(const MemberActor *actor, unsigned field,
                                             unsigned mode);

/** Visible, owned snapshot: at most 12 KiB, never all private store fields.
 * target=0/login=NULL selects self; otherwise exactly one ID or exact login.
 * The caller must authorize an article before resolving its author here.
 * Value pointers belong to out, never the store's rotating scratch cache.
 * All outputs clear on failure; input/output memory must not overlap. */
typedef struct {
    uint32_t user;                        /**< Profile owner. */
    char name[33];                        /**< Copied login. */
    char handle[81];                      /**< Filtered handle. */
    char bio[8193];                       /**< Filtered biography. */
    char fields[PROFILE_FIELDS - 2][321]; /**< Remaining fields indexed from field two. */
} MemberProfile;

/**
 * @brief Copy only fields visible under the current profile policy.
 *
 * The separate pending-application review can request a private snapshot.
 *
 * @param[in] actor Authenticated account and epoch.
 * @param[in] target Explicit account ID or zero for a login lookup or self.
 * @param[in] login Exact login or NULL when using the target ID or self.
 * @param[out] out Owned fields visible to the actor.
 * @return MEMBER_CORE_OK on success. Unavailable profiles return
 *     MEMBER_CORE_PROFILE_UNAVAILABLE.
 */
MemberOutcome member_core_profile_get(const MemberActor *actor, uint32_t target, const char *login,
                                      MemberProfile *out);

/**
 * @brief Borrow one visible value from a completed profile snapshot.
 * @param[in] profile Borrowed snapshot, possibly NULL.
 * @param[in] field Zero-based profile field.
 * @return A string borrowed from profile until overwritten, or an empty literal for NULL or an
 *     invalid field. The private editing buffer is never exposed.
 */
const char *member_profile_value(const MemberProfile *profile, unsigned field);

/** Typed search (field is zero based). Inclusive start; zero starts at 1.
 * limit=1..8; next is the next unscanned ID, preserving legacy paging.
 * Policy/ACL is rechecked per page. No total count or hidden matching values. */
typedef enum { MEMBER_PROFILE_ALL, MEMBER_PROFILE_FIELD, MEMBER_PROFILE_GROUP } MemberProfileScope;

/** @brief One page of a profile search, reauthorized on each call. */
typedef struct {
    MemberProfileScope scope; /**< Search mode. */
    unsigned field;           /**< Zero-based field for a field query. */
    unsigned group;           /**< Group number for a membership query. */
    uint32_t start;           /**< Inclusive ID, zero starts at one. */
    unsigned limit;           /**< Requested rows from one to eight. */
    const char *text;         /**< Borrowed nonempty query up to 80 bytes. */
} MemberProfileQuery;

/** @brief One permitted search result. */
typedef struct {
    uint32_t user;   /**< Matching account. */
    char name[33];   /**< Copied login. */
    char handle[81]; /**< Visible handle. */
} MemberProfileRow;

/** @brief Search results without hidden fields or total counts. */
typedef struct {
    uint32_t next;            /**< Next unscanned ID or zero if exhausted. */
    unsigned count;           /**< Populated row count. */
    MemberProfileRow rows[8]; /**< Matching rows in ID order. */
} MemberProfilePage;

/**
 * @brief Search visible profiles.
 * The cursor names the next unscanned ID, even across gaps.
 * @param[in] actor Authenticated account and epoch.
 * @param[in] query Borrowed criteria including a nonempty text value in all modes.
 * @param[out] out Matching rows and a continuation position.
 * @return MEMBER_CORE_OK or the identity, query, policy or storage error.
 */
MemberOutcome member_core_profile_search(const MemberActor *actor, const MemberProfileQuery *query,
                                         MemberProfilePage *out);

/**
 * @brief Edit an active account profile as administrator.
 *
 * This includes self, protected, pending and suspended accounts. The store validates and
 * audits the edit. The shared buffer and authentication epoch are unaffected.
 *
 * @param[in] actor Administrator identity and epoch.
 * @param[in] target Explicit target account ID.
 * @param[in] field Profile field index excluding the buffer.
 * @param[in] text Borrowed terminated replacement.
 * @return MEMBER_CORE_OK or the authorization, input or storage error.
 */
MemberOutcome member_core_profile_admin_set(const MemberActor *actor, uint32_t target,
                                            unsigned field, const char *text);

/** Full pending-application view is a separate administrator-only operation.
 * It includes private profile fields and optional FROMBBS/SYSOPNOTE; never use
 * this result as an ordinary member profile. Approval/removal invalidates review
 * eligibility immediately. Results own their memory and clear on every failure.
 * Notes edits preserve profile visibility, membership state and auth epochs. */
typedef struct {
    MemberProfile profile;  /**< Private applicant data for administrator review only. */
    ApplicationNotes notes; /**< Referring station and administrator note. */
} MemberApplication;

/**
 * @brief Return private application details only for a current pending account.
 * @param[in] actor Administrator identity and epoch.
 * @param[in] target Pending account ID.
 * @param[out] out Owned private review data, cleared on failure.
 * @return MEMBER_CORE_OK for a complete snapshot or the admission, eligibility or storage
 *     error.
 */
MemberOutcome member_core_application_get(const MemberActor *actor, uint32_t target,
                                          MemberApplication *out);

/**
 * @brief Recheck pending status before saving an administrator note or referring BBS.
 * @param[in] actor Administrator identity and epoch.
 * @param[in] target Pending account ID.
 * @param[in] field Referring BBS or SYSOP note.
 * @param[in] value Borrowed terminated value up to 320 bytes.
 * @return MEMBER_CORE_OK after saving or the authorization, input or storage error.
 */
MemberOutcome member_core_application_set(const MemberActor *actor, uint32_t target,
                                          ApplicationNoteField field, const char *value);

/** Own private editing documents only; no target-member/admin override. Kind is
 * independent of profile field numbers. Reads copy to caller-owned storage and
 * clear it on all errors. Save/clear do not alter draft revisions or visibility.
 * Buffers must be distinct from input/store memory. Calls remain worker-serialized. */
typedef enum { MEMBER_DOCUMENT_BIO, MEMBER_DOCUMENT_BUFFER } MemberDocument;

/**
 * @brief Read an editing document owned by the current member.
 * @param[in] actor Authenticated account and epoch.
 * @param[in] kind Biography or editing buffer.
 * @param[out] body Writable destination, cleared on failure.
 * @param[in] capacity Available bytes including the terminator.
 * @return MEMBER_CORE_OK on complete copy. Insufficient capacity returns
 *     MEMBER_CORE_PROFILE_TEXT.
 */
MemberOutcome member_core_document_get(const MemberActor *actor, MemberDocument kind, char *body,
                                       size_t capacity);

/**
 * @brief Write an owner document, then check storage health without retrying.
 * @param[in] actor Authenticated account and epoch.
 * @param[in] kind Biography or editing buffer.
 * @param[in] body Borrowed terminated text or empty string to clear.
 * @return MEMBER_CORE_OK after the health check or the rejection or storage error.
 */
MemberOutcome member_core_document_save(const MemberActor *actor, MemberDocument kind,
                                        const char *body);

/** Persisted guidance policy, not a permission or guest preference. */
typedef enum { MEMBER_MENU_BEGINNER, MEMBER_MENU_STANDARD, MEMBER_MENU_EXPERT } MemberMenuMode;

/**
 * @brief Read the owner guidance mode.
 * Invalid stored values are storage errors.
 * @param[in] actor Authenticated account and epoch.
 * @param[out] out Guidance level to use after a successful read.
 * @return MEMBER_CORE_OK on read or the authorization or storage error.
 */
MemberOutcome member_core_menu_get(const MemberActor *actor, MemberMenuMode *out);

/**
 * @brief Save an owner guidance mode in the inclusive BEGINNER through EXPERT range.
 * @param[in] actor Authenticated account and epoch.
 * @param[in] mode Requested guidance level.
 * @return MEMBER_CORE_OK or the authorization, validation or settings error.
 */
MemberOutcome member_core_menu_save(const MemberActor *actor, MemberMenuMode mode);

/**
 * @brief Cursor namespaces for an account.
 *
 * The empty key selects all. Articles and VS also accept a canonical board
 * number followed by :0 for this board or :2 for its subtree. Files accept a
 * path of up to 48 bytes. Other namespaces require the empty key. Content
 * access is checked separately. Begin only reads the window. After traversal,
 * commit rechecks credentials and rejects future or out-of-range timestamps.
 * Late completion of an older window cannot roll back a newer checkpoint.
 */
typedef enum {
    MEMBER_CHECK_ARTICLES,
    MEMBER_CHECK_MAIL,
    MEMBER_CHECK_FILES,
    MEMBER_CHECK_MMM,
    MEMBER_CHECK_WANI,
    MEMBER_CHECK_NET_COCK,
    MEMBER_CHECK_VS,
    MEMBER_CHECK_WWIV_MENU,
    MEMBER_CHECK_WWIV_FILES,
    MEMBER_CHECK_ERIKA_MODE,
    MEMBER_CHECK_KIND_COUNT
} MemberCheckKind;

/** @brief Read-only checkpoint snapshot in epoch seconds. */
typedef struct {
    uint64_t since; /**< Previous checkpoint. */
    uint64_t until; /**< Clock reading captured for later commit. */
} MemberCheckWindow;

/**
 * @brief Read a window without advancing it.
 * Clock rollback may leave until below since.
 * @param[in] actor Authenticated account and epoch.
 * @param[in] kind Checkpoint namespace.
 * @param[in] scope Borrowed terminated cursor key, possibly empty.
 * @param[out] out Previous position and current clock reading.
 * @return MEMBER_CORE_OK or the authorization, validation or settings error.
 */
MemberOutcome member_core_check_begin(const MemberActor *actor, MemberCheckKind kind,
                                      const char *scope, MemberCheckWindow *out);

/**
 * @brief Recheck the owner before committing the captured upper bound in epoch seconds.
 * Invalid scopes and values above INT64_MAX are rejected before reading the clock.
 * @param[in] actor Authenticated account and epoch.
 * @param[in] kind Checkpoint namespace used at begin.
 * @param[in] scope Same scope key used at begin.
 * @param[in] until Upper bound captured before traversal.
 * @return MEMBER_CORE_OK or the authorization, validation or settings error.
 */
MemberOutcome member_core_check_commit(const MemberActor *actor, MemberCheckKind kind,
                                       const char *scope, uint64_t until);

/**
 * @brief Set the unscoped sequencer for MMM, WANI, NET-COCK, VS, WWIV or ERIKA.
 *
 * Explicit changes can rewind the timestamp. Both WWIV menu and file sequencers are
 * supported. The worker reads the clock before rejecting future timestamps.
 *
 * @param[in] actor Authenticated account and epoch.
 * @param[in] kind Sequencer supporting explicit changes.
 * @param[in] stamp Requested epoch seconds, no later than the station clock.
 * @return MEMBER_CORE_OK or the authorization, validation or settings error.
 */
MemberOutcome member_core_sequencer_set(const MemberActor *actor, MemberCheckKind kind,
                                        uint64_t stamp);

/**
 * @brief Compatibility entry point for an explicit MMM sequencer change.
 * @param[in] actor Authenticated account and epoch.
 * @param[in] stamp Requested epoch seconds, no later than the station clock.
 * @return MEMBER_CORE_OK or the authorization, validation or settings error.
 */
MemberOutcome member_core_mmm_set(const MemberActor *actor, uint64_t stamp);
#endif
