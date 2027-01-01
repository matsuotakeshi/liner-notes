#ifndef AUTHENTICATION_CORE_H
#define AUTHENTICATION_CORE_H
#include <stddef.h>
#include <stdint.h>
#include "chat_preferences.h"
#include "member_fields.h"

/**
 * @file
 * @brief Synchronous BBS authentication and registration on the account worker.
 *
 * The caller serializes operations, limits connection attempts and clears
 * credentials after use. Core borrows credentials for the call and never
 * returns them. A successful result grants no OS shell or transport access.
 */

/** @brief Select password login, application processing or SSH key lookup. */
typedef enum { AUTH_LOGIN, AUTH_REGISTER, AUTH_SSH_KEY } AuthenticationMode;

/** @brief Application field IDs beyond the profile and limits on the encoded form. */
enum {
    AUTH_FROM_BBS = PROFILE_FIELDS,
    AUTH_SYSOP_NOTE,
    AUTH_FORM_FIELDS = 2048,
    AUTH_FORM_BYTES = 8192
};

/** @brief One ordered application field. */
typedef struct {
    unsigned field;    /**< Profile field index, AUTH_FROM_BBS or AUTH_SYSOP_NOTE. */
    const char *value; /**< Borrowed NUL-terminated value without a newline. */
} AuthenticationField;

/**
 * @brief Borrowed registration fields in submission order, including duplicates.
 * Saving stops at the first failure. Earlier writes can remain in storage.
 */
typedef struct {
    int valid;    /**< Zero indicates decoding failed. Core also validates the contents. */
    size_t count; /**< Entry count, at most AUTH_FORM_FIELDS. */
    const AuthenticationField *fields; /**< Required for nonzero count. */
} AuthenticationForm;

/** @brief Inputs live through the call and must not overlap the result. */
typedef struct {
    AuthenticationMode mode;        /**< Determines which credentials to check. */
    const char *login;              /**< Required string even when registration assigns the name. */
    const char *password;           /**< Password, or key fingerprint for AUTH_SSH_KEY. */
    const AuthenticationForm *form; /**< Optional application data used only for registration. */
} AuthenticationRequest;

/** @brief Only AUTHENTICATED produces a session snapshot. */
typedef enum {
    AUTHENTICATED,
    AUTH_REJECTED,
    AUTH_APPLICATION_PENDING,
    AUTH_REGISTRATION_CLOSED,
    AUTH_APPLICATION_INVALID,
    AUTH_APPLICATION_STORAGE,
    AUTH_BOARD_STORAGE,
    AUTH_EXTRAS_STORAGE,
    AUTH_MEMBER_STORAGE,
    AUTH_MODERATION_STORAGE
} AuthenticationOutcome;

/** @brief Owned login snapshot. No repository pointers escape the worker. */
typedef struct {
    uint32_t user;            /**< Authenticated member ID. */
    uint32_t epoch;           /**< Account epoch for subsequent operations. */
    uint32_t mail_unread;     /**< Unread mail count when available. */
    uint32_t mail_draft;      /**< Mail draft revision when available. */
    uint32_t saved_draft;     /**< Saved article draft revision when available. */
    uint32_t unread_articles; /**< Unread articles visible to the member. */
    uint32_t unread_boards;   /**< Distinct boards with visible unread articles. */
    int mail_deny;            /**< Member declines mail notifications. */
    uint32_t mail_revision;   /**< Revision of the mail notification preference. */
    int admin;                /**< Administrator status at login. */
    int preferences;          /**< Nonzero when language and pager settings were read. */
    int language;             /**< Saved language setting. */
    int pager;                /**< Saved pager setting. */
    int menu_mode;            /**< Saved menu mode or the standard mode. */
    int birthday;             /**< Birthday matches the host's local month and day. */
    ChatPreferences chat;     /**< Chat notification settings. */
    char login[33];           /**< Login name. */
    char handle[81];          /**< Display name kept separate from the login. */
} AuthenticationSession;

/**
 * @brief Authentication snapshot and separate registration receipt.
 * An assigned login can survive a pending application or a form write error.
 * An empty receipt does not establish that earlier writes were rolled back.
 */
typedef struct {
    AuthenticationSession session; /**< Valid only for AUTHENTICATED. */
    char account_name[33];         /**< Assigned registration name when known, otherwise empty. */
    int automatic_id;              /**< Whether the registration receipt uses automatic IDs. */
} AuthenticationResult;

/**
 * @brief Check storage health before processing a member request.
 * Registration checks station policy before decoding status and field validation.
 * @param[in] request Borrowed worker request and any associated form.
 * @param[out] out Required caller-owned storage. Check the outcome before using the session.
 * @return AUTHENTICATED on success. AUTH_APPLICATION_PENDING and AUTH_APPLICATION_STORAGE
 *         can carry an assigned name without authenticating the applicant. Other
 *         outcomes distinguish rejection, closed registration, invalid data and storage errors.
 */
AuthenticationOutcome authentication_core(const AuthenticationRequest *request,
                                          AuthenticationResult *out);
#endif
