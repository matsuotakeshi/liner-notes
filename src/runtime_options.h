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
    int board_enabled,                 /**< The board path argument was supplied. */
        member_mode;                   /**< The member path was also supplied. */
    int menu_mode;                     /**< Enable the terminal menu interface. */
    TerminalMode terminal_mode;        /**< Protocol on the main listener. */
    TerminalEncoding default_encoding; /**< Site codec before a per-connection choice. */
    Language language;                 /**< Resolved fallback for legacy messages. */
    ConnectionPolicy policy;           /**< Session limits and warning intervals. */
} RuntimeSessionDefaults;

/** Path and setting strings borrow argv or static defaults. The generated
 * chat log path uses chat_default, so do not move the object after startup.
 * The menu and help directories are optional unless explicitly selected.
 */
typedef struct {
    const char *doors_path,  /**< Optional door catalog. */
        *ssh_keys,           /**< Optional SSH member public key map. */
        *help_directory,     /**< Legacy help directory. */
        *user_log,           /**< Connection journal override. A dash disables it. */
        *chat_log;           /**< Chat journal override or generated path. A dash disables it. */
    const char *limits_path, /**< Optional runtime quota file. */
        *database_path,      /**< SQLite path when configured. */
        *zone,               /**< Site time zone, initially UTC. */
        *site_info,          /**< Site information file. */
        *site_bye;           /**< Site farewell file. */
    const char *ui_policy,   /**< UI selection policy name. */
        *ui_default,         /**< Default adapter identifier. */
        *ui_allowed,         /**< Comma-separated adapter allowlist. */
        *login_directory;    /**< Site login text directory. */
    const char *display_standard,   /**< Explicit standard resources, or NULL for stock lookup. */
        *display_local,             /**< Optional local overrides. */
        *language_tag;              /**< Requested locale before validation. */
    const char *id_prefix,          /**< Prefix for automatically assigned login names. */
        *id_first,                  /**< Optional first login override, empty by default. */
        *banner_path,               /**< Connection banner file. */
        *menu_directory;            /**< Legacy menu directory. */
    const char *bind_address,       /**< Main listener IPv4 address, independent of SSH. */
        *vault_directory,           /**< Optional file storage root. */
        *zhelper;                   /**< Optional ZMODEM helper path. */
    const char *board_file,         /**< First optional positional path. */
        *members_file,              /**< Second optional positional path. */
        *catalog_file;              /**< Third optional positional path. */
    const char *admins_path,        /**< Optional administrator list. */
        *link_accounts_path;        /**< Optional board link account allowlist. */
    RuntimeSessionDefaults session; /**< Defaults for new connections. */
    char chat_default[4096];        /**< Owned buffer for the derived chat journal path. */
    unsigned id_digits;             /**< Minimum decimal width for automatic logins. */
    int help_required,              /**< The operator supplied an explicit help directory. */
        menu_required,              /**< The operator supplied an explicit menu directory. */
        structured_database,        /**< Structured mode stays selected across path overrides. */
        display_ansi,               /**< Enable ANSI rendering for capable terminals. */
        check_display; /**< Validate presentation settings and exit before opening listeners. */
} RuntimeOptions;

/**
 * @brief Initialize both outputs and consume leading switches in argument order.
 *
 * A required value may itself start with two hyphens. The first positional
 * argument ends option parsing. Service settings take effect immediately.
 * On failure abort startup without retrying or using the partial outputs.
 * @param options Caller-owned settings. Keep this object at a stable address
 *                once site startup may refer to its internal chat path.
 * @param ssh Caller-owned listener settings. A member key map selects public
 *            keys alongside passwords. This function opens neither the map
 *            nor a listener. A zero port leaves the listener disabled.
 * @param argc Argument count including the program name.
 * @param argv Program name followed by options and positional arguments.
 *             Retain the strings for the lifetime of both output objects.
 * @return Number of consumed arguments excluding the program name, or -1
 *         at the first invalid option, missing value or rejected setting.
 */
int runtime_parse_options(RuntimeOptions *options, LnSshConfig *ssh, int argc, char **argv);

/**
 * @brief Parse the remaining port and site paths without opening any files.
 * @param options Receives borrowed paths on success. Omitted paths become NULL.
 *                A port or argument count error leaves the object unchanged.
 * @param argc Argument count after subtracting the consumed switches.
 * @param argv Shifted by that same count. The port is at index 1. Keep the
 *             argument strings alive, including explicitly empty paths.
 * @return Port in host order (0 to 65535), or -1 after printing usage.
 */
int runtime_parse_positionals(RuntimeOptions *options, int argc, char *const argv[]);

#endif
