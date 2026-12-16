#ifndef MEMBER_SETTINGS_REPOSITORY_H
#define MEMBER_SETTINGS_REPOSITORY_H
#include <stdint.h>
#include "locale_tag.h"
#include "display_theme.h"
#include "terminal_encoding.h"
/* Internal persistence boundary. Core supplies an authenticated owner and a
 * validated legacy scope key. Missing rows are successful defaults, SQL/type
 * errors are failures. Single board worker owns the SQLite connection. */
int member_settings_repository_ready(void);
int member_settings_repository_now(uint64_t *stamp);
int member_settings_repository_menu_get(uint32_t user, unsigned *mode);
int member_settings_repository_menu_save(uint32_t user, unsigned mode);
int member_settings_repository_ui_get(uint32_t user, char out[32]);
int member_settings_repository_ui_save(uint32_t user, const char *name);
#define MEMBER_LOCALE_SCHEMA                                                                       \
    "CREATE TABLE IF NOT EXISTS display_languages(user INTEGER PRIMARY KEY CHECK(user>0),tag TEXT NOT NULL CHECK(length(tag) BETWEEN 2 AND 23));"
int member_settings_repository_language_get(uint32_t user, char out[LOCALE_TAG_SIZE]);
int member_settings_repository_language_save(uint32_t user, const char *tag);
#define MEMBER_THEME_SCHEMA                                                                        \
    "CREATE TABLE IF NOT EXISTS display_themes(user INTEGER PRIMARY KEY CHECK(user>0),theme INTEGER NOT NULL CHECK(theme BETWEEN 1 AND 3));"
int member_settings_repository_theme_get(uint32_t user, DisplayTheme *);
int member_settings_repository_theme_save(uint32_t user, DisplayTheme);
#define MEMBER_CHARSET_SCHEMA                                                                      \
    "CREATE TABLE IF NOT EXISTS terminal_charsets(user INTEGER PRIMARY KEY CHECK(user>0),encoding INTEGER NOT NULL CHECK(encoding BETWEEN 0 AND 3));"
int member_settings_repository_charset_get(uint32_t user, TerminalEncoding *);
int member_settings_repository_charset_save(uint32_t user, TerminalEncoding);
int member_settings_repository_check_get(uint32_t user, unsigned kind, const char *scope,
                                         uint64_t *stamp);
int member_settings_repository_check_save(uint32_t user, unsigned kind, const char *scope,
                                          uint64_t stamp);
int member_settings_repository_sequencer_set(uint32_t user, unsigned kind, uint64_t stamp);
#endif
