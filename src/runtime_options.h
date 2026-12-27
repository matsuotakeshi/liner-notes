#ifndef LINER_RUNTIME_OPTIONS_H
#define LINER_RUNTIME_OPTIONS_H

/** @file
 * @brief Startup options and the subset retained by the event loop.
 */
#include "connection_core.h"
#include "messages.h"
#include "ssh_transport.h"
#include "terminal.h"

/** Connection defaults copied by value. Presentation resolves the language
 * and positional parsing supplies the board and member modes.
 */
typedef struct {
    int board_enabled, member_mode;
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
    const char *bind_address, *vault_directory, *zhelper;
    const char *board_file, *members_file, *catalog_file;
    const char *admins_path, *link_accounts_path;
    RuntimeSessionDefaults session;
    char chat_default[4096];
    unsigned id_digits;
    int help_required, menu_required, structured_database, display_ansi, check_display;
} RuntimeOptions;

/** Initialize options and ssh with station defaults, then consume leading
 * switches after argv[0]. The caller keeps argv alive. Positional arguments
 * are processed later. Service settings take effect in argument order.
 * The resulting SSH config includes the key-map selection. Only a nonzero
 * SSH port enables a listener. The parser does not register or open the map.
 * On error abort startup without retrying, even with fresh output objects.
 * @return Number of consumed arguments excluding the program name, or -1.
 */
int runtime_parse_options(RuntimeOptions *options, LnSshConfig *ssh, int argc, char **argv);

/**
 * @brief Parse the remaining port and site paths without opening any files.
 * @param options Receives borrowed paths on success. Omitted paths become NULL.
 * @param argc Argument count after subtracting the consumed switches.
 * @param argv Shifted by that same count. The port is at index 1. Keep the
 *             argument strings alive, including explicitly empty paths.
 * @return Port in host order (0 to 65535), or -1 after printing usage.
 */
int runtime_parse_positionals(RuntimeOptions *options, int argc, char *const argv[]);

#endif
