#ifndef LINER_RUNTIME_OPTIONS_H
#define LINER_RUNTIME_OPTIONS_H

/** @file
 * @brief Startup options and the subset retained by the event loop.
 */
#include "connection_core.h"
#include "messages.h"
#include "ssh_transport.h"
#include "terminal.h"

/** Only the helper path borrows argv storage. No pointer into RuntimeOptions
 * itself may escape into the connection defaults.
 */
typedef struct {
    const char *zhelper;
    int menu_mode;
    TerminalMode terminal_mode;
    TerminalEncoding default_encoding;
    Language language;
    ConnectionPolicy policy;
} RuntimeSessionDefaults;

/** Path and setting strings borrow argv or static defaults. The generated
 * chat log path uses chat_default, so do not move the object after startup.
 * The menu and help directories are optional unless explicitly selected.
 */
typedef struct {
    const char *doors_path, *ssh_keys, *help_directory, *user_log, *chat_log;
    const char *limits_path, *database_path, *zone, *site_info, *site_bye;
    const char *ui_policy, *ui_default, *ui_allowed, *login_directory;
    const char *display_standard, *display_local, *language_tag;
    const char *id_prefix, *id_first, *banner_path, *menu_directory;
    const char *bind_address, *vault_directory;
    const char *board_file, *members_file, *catalog_file;
    const char *admins_path, *link_accounts_path;
    RuntimeSessionDefaults session;
    char chat_default[4096];
    unsigned id_digits;
    int help_required, menu_required, structured_database, display_ansi, check_display;
} RuntimeOptions;

/** Consume the leading switches after argv[0], leaving positional arguments alone.
 * The caller supplies defaults and keeps argv alive. Service settings take effect
 * in argument order. On error return -1 and abort startup without retrying.
 * @return Number of consumed arguments excluding the program name, or -1.
 */
int runtime_parse_options(RuntimeOptions *options, LnSshConfig *ssh, int argc, char **argv);

#endif
