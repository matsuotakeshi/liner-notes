#ifndef MEMBER_SETTINGS_REPOSITORY_H
#define MEMBER_SETTINGS_REPOSITORY_H
#include <stdint.h>
#include "locale_tag.h"
#include "display_theme.h"
#include "terminal_encoding.h"

/** @file
 * @brief SQLite persistence for settings and scan cursors on the single board worker.
 * Member Core authenticates the owner and validates scope keys before calling.
 * The worker owns the connection and any enclosing transaction. A successful
 * write inside a transaction can still be rolled back by the caller.
 * Strings are borrowed, NUL-terminated and never retained. The caller owns
 * all output storage and must check the result before using its contents.
 * Missing rows select defaults. SQL errors are failures.
 */

/**
 * @brief Check the worker connection state.
 * @return Nonzero if the feature database is open and has not been marked broken.
 */
int member_settings_repository_ready(void);

/**
 * @brief Sample the clock used to bound scan windows.
 * @param[out] stamp Current time in seconds since the Unix epoch.
 * @return Nonzero if the output pointer is valid and the clock returned a nonnegative time.
 */
int member_settings_repository_now(uint64_t *stamp);

/**
 * @brief Read the menu display mode.
 * @param user Authenticated nonzero member ID.
 * @param[out] mode Stored mode from 0 through 2, defaulting to 1.
 * @return Nonzero on a valid row or a missing preference.
 */
int member_settings_repository_menu_get(uint32_t user, unsigned *mode);

/**
 * @brief Set the menu display mode.
 * @param user Authenticated nonzero member ID.
 * @param mode Stored mode from 0 through 2.
 * @return Nonzero on a successful write.
 */
int member_settings_repository_menu_save(uint32_t user, unsigned mode);

/**
 * @brief Copy the preferred UI identifier.
 * @param user Authenticated nonzero member ID.
 * @param[out] out At least 32 bytes. An empty string means no selection.
 * @return Nonzero on a valid row or a missing preference.
 */
int member_settings_repository_ui_get(uint32_t user, char out[32]);

/**
 * @brief Store or clear the UI preference. Core checks the selection policy.
 * @param user Authenticated nonzero member ID.
 * @param name Valid profile name, or an empty string to remove the preference.
 * @return Nonzero on success, including removal of an absent preference.
 */
int member_settings_repository_ui_save(uint32_t user, const char *name);

/** Schema for the per-member display language. */
#define MEMBER_LOCALE_SCHEMA                                                                       \
    "CREATE TABLE IF NOT EXISTS display_languages(user INTEGER PRIMARY KEY CHECK(user>0),tag TEXT NOT NULL CHECK(length(tag) BETWEEN 2 AND 23));"

/**
 * @brief Copy the display language tag.
 * @param user Authenticated nonzero member ID.
 * @param[out] out LOCALE_TAG_SIZE bytes. An empty string means no selection.
 * @return Nonzero on a valid row or a missing preference.
 */
int member_settings_repository_language_get(uint32_t user, char out[LOCALE_TAG_SIZE]);

/**
 * @brief Set the display language independently of terminal encoding.
 * @param user Authenticated nonzero member ID.
 * @param tag Nonempty canonical locale tag.
 * @return Nonzero on a successful write.
 */
int member_settings_repository_language_save(uint32_t user, const char *tag);

/** Schema for the per-member display theme. */
#define MEMBER_THEME_SCHEMA                                                                        \
    "CREATE TABLE IF NOT EXISTS display_themes(user INTEGER PRIMARY KEY CHECK(user>0),theme INTEGER NOT NULL CHECK(theme BETWEEN 1 AND 3));"

/**
 * @brief Read the display theme.
 * @param user Authenticated nonzero member ID.
 * @param[out] out Stored choice, or DISPLAY_THEME_UNSET for a missing preference.
 * @return Nonzero on success. A zero return with an unset value still indicates failure.
 */
int member_settings_repository_theme_get(uint32_t user, DisplayTheme *out);

/**
 * @brief Set or clear the display theme.
 * @param user Authenticated nonzero member ID.
 * @param theme Valid choice, or DISPLAY_THEME_UNSET to remove the preference.
 * @return Nonzero on success, including removal of an absent preference.
 */
int member_settings_repository_theme_save(uint32_t user, DisplayTheme theme);

/** Schema for the per-member terminal encoding. */
#define MEMBER_CHARSET_SCHEMA                                                                      \
    "CREATE TABLE IF NOT EXISTS terminal_charsets(user INTEGER PRIMARY KEY CHECK(user>0),encoding INTEGER NOT NULL CHECK(encoding BETWEEN 0 AND 3));"

/**
 * @brief Read the terminal encoding.
 * @param user Authenticated nonzero member ID.
 * @param[out] out Stored choice, or CHARSET_UNSET for a missing preference.
 * @return Nonzero on success. A zero return with an unset value still indicates failure.
 */
int member_settings_repository_charset_get(uint32_t user, TerminalEncoding *out);

/**
 * @brief Set or clear the terminal encoding.
 * @param user Authenticated nonzero member ID.
 * @param encoding Valid choice, or CHARSET_UNSET to remove the preference.
 * @return Nonzero on success, including removal of an absent preference.
 */
int member_settings_repository_charset_save(uint32_t user, TerminalEncoding encoding);

/**
 * @brief Read a check cursor without advancing it.
 * @param user Authenticated nonzero member ID.
 * @param kind Check category compatible with the scope.
 * @param scope Validated legacy key, or the empty string for the unscoped cursor.
 * @param[out] stamp Stored nonnegative value, or zero if absent.
 * @return Nonzero on a valid row or a missing cursor.
 */
int member_settings_repository_check_get(uint32_t user, unsigned kind, const char *scope,
                                         uint64_t *stamp);

/**
 * @brief Advance a cursor only if the supplied stamp is greater.
 * @param user Authenticated nonzero member ID.
 * @param kind Check category compatible with the scope.
 * @param scope Validated legacy key, or the empty string for the unscoped cursor.
 * @param stamp Candidate value no greater than INT64_MAX.
 * @return Nonzero on success, including repeated or older stamps.
 * @see member_settings_repository_sequencer_set
 */
int member_settings_repository_check_save(uint32_t user, unsigned kind, const char *scope,
                                          uint64_t stamp);

/**
 * @brief Replace an unscoped sequencer position. Rewinding is intentional.
 * @param user Authenticated nonzero member ID.
 * @param kind Sequencer category selected by Member Core.
 * @param stamp Replacement value no greater than INT64_MAX.
 * @return Nonzero on a successful write.
 * @see member_settings_repository_check_save
 */
int member_settings_repository_sequencer_set(uint32_t user, unsigned kind, uint64_t stamp);
#endif
