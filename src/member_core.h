#ifndef MEMBER_CORE_H
#define MEMBER_CORE_H
#include <stdint.h>
#include "locale_tag.h"
#include "display_theme.h"
#include "terminal_encoding.h"
#include <stddef.h>
#include "chat_preferences.h"
#include "member_fields.h"

/** @file
 * @brief Internal, worker-owned account service. Trusted session supplies its
 * authenticated ID/epoch; no caller admin flag or cached authorization. No
 * socket/UI dependency. Caller supplies non-NULL output storage. Read results only on OK.
 * Input/output storage must not overlap; no pointer is retained. Actor and strings
 * are borrowed for the duration of a call. NULL actor denotes a guest. Zeroed
 * results on failure do not imply rollback of a write followed by a failed read.
 * All commands return MemberOutcome; member_profile_value borrows its result.
 */
typedef struct {
    uint32_t user, epoch;
} MemberActor;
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
typedef enum {
    MEMBER_ROLE_NONE,
    MEMBER_ROLE_GUEST,
    MEMBER_ROLE_MEMBER,
    MEMBER_ROLE_ADMIN
} MemberRole;
typedef enum { MEMBER_STATE_ACTIVE, MEMBER_STATE_PENDING, MEMBER_STATE_SUSPENDED } MemberState;
typedef struct {
    uint32_t id;
    char name[33];
    MemberState state;
} MemberSummary;
typedef struct {
    uint32_t next;
    unsigned count;
    MemberSummary rows[8];
} MemberPage;

/** Own role only, including a guest. NONE on error is never a guest success. */
MemberOutcome member_core_role(const MemberActor *actor, MemberRole *out);
/** Administrator-only directory/status. start=0 means 1, otherwise inclusive;
 * next is the first undisplayed existing ID. Beyond-end pages remain empty.
 * Preserve stored member names and pending-before-suspended state precedence;
 * these summaries do not assert login eligibility or expose private profiles. */
MemberOutcome member_core_list(const MemberActor *actor, uint32_t start, MemberPage *out);
/** Look up one stored ID as administrator. Missing IDs return NOT_FOUND. */
MemberOutcome member_core_get(const MemberActor *actor, uint32_t target, MemberSummary *out);
/** Admin-only durable suspend/resume. suspend must be 0 or 1. Self/protected
 * targets are rejected, and combined audit capacity is checked before append.
 * Existing store owns idempotence, audit publication and credential epochs.
 * On success forward the committed target/epoch to existing connection
 * invalidation. No success data is returned on failure; no socket is touched.
 * Resume clears the suspension flag, not pending/deleted-account restrictions. */
typedef struct {
    uint32_t user, epoch;
} MemberChange;
/** Return the epoch from the moderation store. The caller invalidates connections. */
MemberOutcome member_core_suspend(const MemberActor *actor, uint32_t target, int suspend,
                                  MemberChange *out);
/** Admin-only pending applications, with the same inclusive paging contract.
 * Guests receive LOGIN_REQUIRED; only active pending accounts are returned. */
MemberOutcome member_core_applications(const MemberActor *actor, uint32_t start, MemberPage *out);
/** Approve an active pending account. The member store owns durable publication;
 * Core advances the credential epoch only after a changed result. Repeated
 * approval is a state error, not a successful no-op. Forward MemberChange via
 * the existing runtime notification path. No other rights are modified. */
MemberOutcome member_core_approve(const MemberActor *actor, uint32_t target, MemberChange *out);
/** Own rights, or another active account for a global administrator. target is
 * explicit (not zero-as-self). Group indexes 0..99 represent groups 1..100.
 * This snapshot is descriptive, never an authorization token. */
typedef struct {
    uint32_t user;
    int level;
    unsigned char groups[100];
    MemberState state;
} MemberRights;
/** Read own or administrator-authorized rights, clearing the snapshot on failure. */
MemberOutcome member_core_rights(const MemberActor *actor, uint32_t target, MemberRights *out);
/** Global admin only. Preserve all group memberships and pending/suspended
 * state. Same level succeeds with a zero change result and no epoch update;
 * changed results advance the epoch once, after durable member-store success. */
MemberOutcome member_core_level(const MemberActor *actor, uint32_t target, unsigned level,
                                MemberChange *out);
/** GROUP/UNGROUP on the caller's board context. Global admins may manage any
 * active target; a SIGOP needs catalog authority on this board and a group in
 * this board's ACL, and cannot modify protected accounts. Rechecked per call,
 * no caller-provided delegation flag. add must be 0/1, group 1..100.
 * Only changed durable writes publish a new epoch; no-ops return zero change. */
MemberOutcome member_core_group(const MemberActor *actor, uint32_t board, uint32_t target,
                                unsigned group, int add, MemberChange *out);
typedef enum {
    MEMBER_RIGHTS_QUERY,
    MEMBER_RIGHTS_ADMIN_QUERY,
    MEMBER_RIGHTS_APPROVE,
    MEMBER_RIGHTS_LEVEL,
    MEMBER_RIGHTS_ADD_GROUP,
    MEMBER_RIGHTS_DROP_GROUP
} MemberRightsAction;

typedef struct {
    MemberRightsAction action;
    uint32_t target, board;
    unsigned value; /* Level or group, depending on the action. */
} MemberRightsRequest;

typedef struct {
    MemberRights rights;
    MemberChange change;
} MemberRightsResult;

/** Return the current rights with the result of the authorized operation.
 * A successful no-op has rights but no change. An update may invalidate the
 * actor's epoch. Never submit a separate query to build its reply. A SIGOP
 * receiving a group update result does not acquire general query access. */
MemberOutcome member_core_manage_rights(const MemberActor *actor,
                                        const MemberRightsRequest *request,
                                        MemberRightsResult *out);

/** Global-admin bulk group migration, groups 1..100 and distinct. Store commits
 * one record even with no source memberships. Then all named account epochs
 * advance, including pending/suspended/retired/protected accounts. Caller
 * publishes vault notifications through the inclusive bound and revokes other
 * connections; actor_epoch keeps this administrator's current connection alive.
 * Worker serializes the commit and publication; this result is not reusable. */
typedef struct {
    uint32_t through, actor_epoch;
} MemberGroupMove;
/** Move group membership in bulk and return the inclusive publication bound. */
MemberOutcome member_core_group_move(const MemberActor *actor, unsigned from, unsigned to,
                                     MemberGroupMove *out);
/** Durable terminal account transitions, retaining IDs/names. Only RETIRE is
 * available to a non-admin and always targets the authenticated actor (the
 * supplied target is ignored). Other kinds require global admin authority.
 * Protected accounts cannot be removed; admins cannot delete themselves via
 * non-retirement operations. Store validates pending/nonpending state.
 * Successful completion advances one epoch and returns its notification. */
typedef enum {
    MEMBER_REJECT = 1,
    MEMBER_DELETE_APPLICATION = 2,
    MEMBER_RETIRE = 3,
    MEMBER_DELETE = 4
} MemberRemoval;
/** Apply a terminal transition. Retirement always targets the actor. */
MemberOutcome member_core_remove(const MemberActor *actor, uint32_t target, unsigned kind,
                                 MemberChange *out);
/** Reset prompt authorization is read-only, and is repeated on commit. Existing
 * name/protected-target policy is preserved; the store owns target eligibility.
 * Password arguments are borrowed NUL-terminated strings, never copied/retained
 * or logged here. Caller owns secure cleanup on every path; output cannot alias
 * inputs. Store retains current-password verification, hashing and durable sync.
 * Only success publishes an epoch. Own-password caller keeps its connection via
 * the existing adapter flag; reset revokes the target's old connections. */
MemberOutcome member_core_reset_check(const MemberActor *actor, uint32_t target);
/** Reauthorize before applying an administrator reset. The caller clears the secret. */
MemberOutcome member_core_reset_password(const MemberActor *actor, uint32_t target,
                                         const char *replacement, MemberChange *out);
/** Verify the current password and return the new epoch only on durable success. */
MemberOutcome member_core_password(const MemberActor *actor, const char *current,
                                   const char *replacement, MemberChange *out);
/** Actor-owned display preferences; no target parameter or credential changes.
 * present=0 is a successful missing record. Legacy zero dimensions are kept.
 * Save ignores input.present and returns the persisted snapshot. Inputs/outputs
 * must not overlap. Store owns auxiliary bounds and duplicate suppression. */
typedef struct {
    int present, language, pager, editor;
    unsigned columns, rows, aux;
} MemberPreferences;
/** Read persisted display preferences. Missing data succeeds with present set to zero. */
MemberOutcome member_core_preferences(const MemberActor *actor, MemberPreferences *out);
/** Save the settings then reread the persisted values. No automatic retry. */
MemberOutcome member_core_save_preferences(const MemberActor *actor, const MemberPreferences *input,
                                           MemberPreferences *out);
/** Empty preference means the station default; only the authenticated owner. */
MemberOutcome member_core_ui_get(const MemberActor *actor, char out[32]);
/** Store a syntactically valid UI identifier or clear it with the empty string. */
MemberOutcome member_core_ui_save(const MemberActor *actor, const char *name);
/** Read the saved language tag into caller storage, including its terminator. */
MemberOutcome member_core_language_get(const MemberActor *actor, char out[LOCALE_TAG_SIZE]);
/** Validate and save a locale tag. This does not switch the live UI. */
MemberOutcome member_core_language_save(const MemberActor *actor, const char *tag);
/** Fetch the stored theme. The output starts at DISPLAY_THEME_UNSET. */
MemberOutcome member_core_theme_get(const MemberActor *actor, DisplayTheme *out);
/** Save a valid theme or clear the preference with DISPLAY_THEME_UNSET. */
MemberOutcome member_core_theme_save(const MemberActor *actor, DisplayTheme theme);
/** Fetch the saved terminal encoding, starting with CHARSET_UNSET. */
MemberOutcome member_core_charset_get(const MemberActor *actor, TerminalEncoding *out);
/** Store a valid encoding or CHARSET_UNSET. No bytes are transcoded here. */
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
typedef struct {
    uint32_t user, revision;
    int deny;
} MemberMailNotify;
/** Return the owner and revision for publication only after successful readback. */
MemberOutcome member_core_mail_notify(const MemberActor *actor, MemberNotifyAction action,
                                      MemberMailNotify *out);
/** Admin-only chat removal order, committed to moderation audit before output.
 * login is borrowed (1..32 bytes, exact case); no pointer is retained. Existing
 * named targets remain eligible regardless of connection/account status.
 * Self/protected targets are denied. Caller applies the successful order only
 * to chat connections; this does not suspend accounts or change epochs. */
typedef struct {
    uint32_t user;
    char name[33];
} MemberChatKick;
/** Commit a chat removal order and return an owned copy of the target name. */
MemberOutcome member_core_chat_kick(const MemberActor *actor, const char *login,
                                    MemberChatKick *out);
/** Own chat preferences. QUERY/receive actions require NULL login; mute actions
 * require an exact 1..32-byte login. Output owns the complete 32-slot snapshot.
 * Failures clear output; settings revisions never alter credential epochs. */
MemberOutcome member_core_chat_preferences(const MemberActor *actor, ChatPreferenceAction action,
                                           const char *login, ChatPreferences *out);
/** Own profile mutations: no target or caller-provided policy/role flag. Current
 * actor and live compatibility policy are checked for each write. Text is a
 * borrowed NUL-terminated string; field validation/UTF-8, durable journal and
 * audit attribution remain in profile_store. No private text is returned.
 * Profile fields and the shared buffer use member_fields.h field identifiers.
 * Visibility excludes the buffer; mode 0=private, 1=members, 2=birthday month/day.
 * Only successful visibility updates require the adapter's board refresh. */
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
/** Update visibility on an owned field. The editing buffer is excluded. */
MemberOutcome member_core_profile_visibility(const MemberActor *actor, unsigned field,
                                             unsigned mode);
/** Visible, owned snapshot: at most 12 KiB, never all private store fields.
 * target=0/login=NULL selects self; otherwise exactly one ID or exact login.
 * The caller must authorize an article before resolving its author here.
 * Value pointers belong to out, never the store's rotating scratch cache.
 * All outputs clear on failure; input/output memory must not overlap. */
typedef struct {
    uint32_t user;
    char name[33], handle[81], bio[8193];
    char fields[PROFILE_FIELDS - 2][321];
} MemberProfile;
/** Read policy-filtered fields. Only application review can request a private snapshot. */
MemberOutcome member_core_profile_get(const MemberActor *actor, uint32_t target, const char *login,
                                      MemberProfile *out);
/** @return A string borrowed from profile until overwritten, or an empty literal
 * for NULL or an invalid field. The private editing buffer is never exposed. */
const char *member_profile_value(const MemberProfile *profile, unsigned field);
/** Typed search (field is zero based). Inclusive start; zero starts at 1.
 * limit=1..8; next is the next unscanned ID, preserving legacy paging.
 * Policy/ACL is rechecked per page. No total count or hidden matching values. */
typedef enum { MEMBER_PROFILE_ALL, MEMBER_PROFILE_FIELD, MEMBER_PROFILE_GROUP } MemberProfileScope;
typedef struct {
    MemberProfileScope scope;
    unsigned field, group;
    uint32_t start;
    unsigned limit;
    const char *text;
} MemberProfileQuery;
typedef struct {
    uint32_t user;
    char name[33], handle[81];
} MemberProfileRow;
typedef struct {
    uint32_t next;
    unsigned count;
    MemberProfileRow rows[8];
} MemberProfilePage;
/** Search visible profiles. The cursor names the next unscanned ID, even across gaps. */
MemberOutcome member_core_profile_search(const MemberActor *actor, const MemberProfileQuery *query,
                                         MemberProfilePage *out);
/** Global-admin editing, including own/protected/pending/suspended active accounts.
 * No shared-buffer edit or epoch change. Store retains validation and actor audit. */
MemberOutcome member_core_profile_admin_set(const MemberActor *actor, uint32_t target,
                                            unsigned field, const char *text);
/** Full pending-application view is a separate administrator-only operation.
 * It includes private profile fields and optional FROMBBS/SYSOPNOTE; never use
 * this result as an ordinary member profile. Approval/removal invalidates review
 * eligibility immediately. Results own their memory and clear on every failure.
 * Notes edits preserve profile visibility, membership state and auth epochs. */
typedef struct {
    MemberProfile profile;
    ApplicationNotes notes;
} MemberApplication;
/** Return private application details only for a current pending account. */
MemberOutcome member_core_application_get(const MemberActor *actor, uint32_t target,
                                          MemberApplication *out);
/** Recheck pending status before saving an administrator note or referring BBS. */
MemberOutcome member_core_application_set(const MemberActor *actor, uint32_t target,
                                          ApplicationNoteField field, const char *value);
/** Own private editing documents only; no target-member/admin override. Kind is
 * independent of profile field numbers. Reads copy to caller-owned storage and
 * clear it on all errors. Save/clear do not alter draft revisions or visibility.
 * Buffers must be distinct from input/store memory. Calls remain worker-serialized. */
typedef enum { MEMBER_DOCUMENT_BIO, MEMBER_DOCUMENT_BUFFER } MemberDocument;
/** Read an owner document. Capacity includes the trailing NUL. */
MemberOutcome member_core_document_get(const MemberActor *actor, MemberDocument kind, char *body,
                                       size_t capacity);
/** Write an owner document, then check storage health without retrying. */
MemberOutcome member_core_document_save(const MemberActor *actor, MemberDocument kind,
                                        const char *body);
/** Persisted guidance policy, not a permission or guest preference. */
typedef enum { MEMBER_MENU_BEGINNER, MEMBER_MENU_STANDARD, MEMBER_MENU_EXPERT } MemberMenuMode;
/** Read the owner guidance mode. Invalid stored values are storage errors. */
MemberOutcome member_core_menu_get(const MemberActor *actor, MemberMenuMode *out);
/** Save an owner guidance mode in the inclusive BEGINNER through EXPERT range. */
MemberOutcome member_core_menu_save(const MemberActor *actor, MemberMenuMode mode);
/** Actor-owned checkpoint keys retain legacy storage: empty = all; article
 * and VS scope = canonical board:0 (here) or board:2 (subtree); files = path <=48 bytes;
 * all other kinds only accept empty. Keys select cursors, NEVER authorize content access.
 * Begin is read-only; caller commits the captured until after traversal ends.
 * Commit is monotonic, rejects future/out-of-SQLite-range stamps and rechecks
 * credentials. Concurrent older completions cannot move a newer cursor back. */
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
typedef struct {
    uint64_t since, until;
} MemberCheckWindow;
/** Read a window without advancing it. Clock rollback may leave until below since. */
MemberOutcome member_core_check_begin(const MemberActor *actor, MemberCheckKind kind,
                                      const char *scope, MemberCheckWindow *out);
/** Recheck the owner before committing the captured upper bound in epoch seconds.
 * Invalid scopes and values above INT64_MAX are rejected before reading the clock. */
MemberOutcome member_core_check_commit(const MemberActor *actor, MemberCheckKind kind,
                                       const char *scope, uint64_t until);
/** Set the unscoped sequencer for MMM, WANI, NET-COCK, VS, WWIV menu/files or
 * ERIKA mode. Unlike an ordinary commit this may move the timestamp backward.
 * The clock is read before rejecting future values. */
MemberOutcome member_core_sequencer_set(const MemberActor *actor, MemberCheckKind kind,
                                        uint64_t stamp);
/** Compatibility entry point for an explicit MMM sequencer change. */
MemberOutcome member_core_mmm_set(const MemberActor *actor, uint64_t stamp);
#endif
