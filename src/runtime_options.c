#define _POSIX_C_SOURCE 200809L
#include "runtime_options.h"
#include "activity.h"
#include "board.h"
#include "decimal_input.h"
#include "doors.h"
#include "member_login.h"
#include "member_startup.h"
#include "session_display.h"
#include "store_limits.h"
#include "userlog.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Initialize both outputs together before applying command-line overrides.
 * Implicit fields start at zero even when no switch is present. */
static void initialize_options(RuntimeOptions *options, LnSshConfig *ssh) {
    *ssh = (LnSshConfig){.bind = "127.0.0.1", .attempts = 6, .timeout = 60};
    *options = (RuntimeOptions){
        .session =
            {
                .terminal_mode = TERMINAL_RAW,
                .default_encoding = CHARSET_UTF8,
                .language = LANGUAGE_JA,
                .policy = {.idle_seconds = 600, .warning_seconds = 60, .grace_seconds = 30},
            },
        .help_directory = "help",
        .zone = "UTC",
        .site_info = "sysinfo.txt",
        .site_bye = "goodbye.txt",
        .ui_policy = "FIXED",
        .ui_default = "rtbbs",
        .ui_allowed = "rtbbs",
        .login_directory = ".",
        .language_tag = "ja",
        .id_prefix = MEMBER_ID_DEFAULT_PREFIX,
        .id_first = "",
        .id_digits = MEMBER_ID_DEFAULT_DIGITS,
        .banner_path = "banner.txt",
        .menu_directory = "menus",
        .bind_address = "127.0.0.1",
    };
}

static int apply_flag(RuntimeOptions *options, const char *name) {
    if (!strcmp(name, "--rtbbs-member-policy")) {
        members_rtbbs_policy = 1;
    } else if (!strcmp(name, "--userlog-public")) {
        userlog_public = 1;
    } else if (!strcmp(name, "--display-ansi")) {
        options->display_ansi = 1;
    } else if (!strcmp(name, "--check-display-resources")) {
        options->check_display = 1;
    } else if (!strcmp(name, "--menu")) {
        options->session.menu_mode = 1;
    } else if (!strcmp(name, "--telnet")) {
        options->session.terminal_mode = TERMINAL_TELNET;
    } else {
        return 0;
    }
    return 1;
}

/* Repeated options replace the path, but --database does not clear a
 * previously selected --database-structured mode. */
static int store_argument(RuntimeOptions *options, LnSshConfig *ssh, const char *name,
                          const char *value) {
    struct {
        const char *name;
        const char **target;
        int *selected;
    } const arguments[] = {
        {"--ssh-bind", &ssh->bind, NULL},
        {"--ssh-host-key", &ssh->host_key, NULL},
        {"--ssh-member-keys", &options->ssh_keys, NULL},
        {"--database-structured", &options->database_path, &options->structured_database},
        {"--database", &options->database_path, NULL},
        {"--limits", &options->limits_path, NULL},
        {"--sysinfo", &options->site_info, NULL},
        {"--goodbye", &options->site_bye, NULL},
        {"--timezone", &options->zone, NULL},
        {"--doors", &options->doors_path, NULL},
        {"--user-log", &options->user_log, NULL},
        {"--chat-log", &options->chat_log, NULL},
        {"--id-first", &options->id_first, NULL},
        {"--id-prefix", &options->id_prefix, NULL},
        {"--zmodem-helper", &options->zhelper, NULL},
        {"--admins", &options->admins_path, NULL},
        {"--link-accounts", &options->link_accounts_path, NULL},
        {"--vault-dir", &options->vault_directory, NULL},
        {"--bind", &options->bind_address, NULL},
        {"--login-text-dir", &options->login_directory, NULL},
        {"--banner", &options->banner_path, NULL},
        {"--help-dir", &options->help_directory, &options->help_required},
        {"--menu-dir", &options->menu_directory, &options->menu_required},
        {"--ui-policy", &options->ui_policy, NULL},
        {"--ui-default", &options->ui_default, NULL},
        {"--ui-allow", &options->ui_allowed, NULL},
        {"--display-dir", &options->display_standard, NULL},
        {"--display-local-dir", &options->display_local, NULL},
        {"--lang", &options->language_tag, NULL},
    };
    for (size_t i = 0; i < sizeof(arguments) / sizeof(arguments[0]); i++) {
        if (strcmp(name, arguments[i].name)) {
            continue;
        }
        *arguments[i].target = value;
        if (arguments[i].selected) {
            *arguments[i].selected = 1;
        }
        return 1;
    }
    return 0;
}

static int invalid_option(void) {
    fprintf(
        stderr,
        "invalid option; use --zmodem-helper FILE, --vault-dir DIR, --bind IPv4, --menu-dir DIR, --menu, --telnet, --lang TAG and/or --admins FILE\n");
    return 0;
}

/* These two historical options have distinct syntax. In particular, leading
 * whitespace is accepted for idle seconds, but an initial sign is rejected. */
static int set_idle_seconds(ConnectionPolicy *target, const char *value) {
    char *tail;
    unsigned long seconds = strtoul(value, &tail, 10);
    int valid = *value && !*tail && *value != '-' && *value != '+';
    if (!valid || !connection_set_idle_limit(target, seconds)) {
        fprintf(stderr, "idle-seconds: use 0..%d\n", CONNECTION_MAX_SECONDS);
        return 0;
    }
    return 1;
}

static int set_level_seconds(ConnectionPolicy *target, const char *value) {
    unsigned level;
    unsigned seconds;
    int consumed = 0;
    if (sscanf(value, "%u:%u%n", &level, &seconds, &consumed) != 2 || value[consumed]) {
        return 0;
    }
    return connection_set_level_limit(target, level, seconds);
}

static int apply_limit(ConnectionPolicy *policy, LnSshConfig *ssh, const char *name,
                       const char *value) {
    if (!strcmp(name, "--level-seconds")) {
        return set_level_seconds(policy, value);
    }
    if (!strcmp(name, "--idle-seconds")) {
        return set_idle_seconds(policy, value);
    }

    /* Update just the selected destination after validation. The two pointer
     * types need not be compatible, even on systems where both are 32 bits. */
    static const char count_error[] = "invalid count limit\n";
    const struct {
        const char *name;
        uint32_t maximum;
        const char *error;
        uint32_t *fixed;
        unsigned *native;
    } limits[] = {
        {"--max-articles", CONTENT_ID_MAX, count_error, .fixed = &limit_articles},
        {"--max-mail", CONTENT_ID_MAX, count_error, .fixed = &limit_mail},
        {"--max-user-posts", CONTENT_ID_MAX, count_error, .fixed = &limit_user_posts},
        {"--ssh-port", 65535, NULL, .native = &ssh->port},
        {"--ssh-attempts", 65535, NULL, .native = &ssh->attempts},
        {"--ssh-timeout", 65535, NULL, .native = &ssh->timeout},
        {"--gather-count", 1000, "gather-count: 0..1000 required\n", .native = &gather_limit},
        {"--userlog-keep", 1000000, NULL, .native = &userlog_keep},
        {"--time-warning", 1000000, NULL, .fixed = &policy->warning_seconds},
        {"--time-grace", 1000000, NULL, .fixed = &policy->grace_seconds},
    };
    for (size_t i = 0; i < sizeof(limits) / sizeof(*limits); i++) {
        if (strcmp(name, limits[i].name)) {
            continue;
        }
        uint32_t number;
        if (!decimal_bounded_field(value, 0, limits[i].maximum, &number)) {
            if (limits[i].error) {
                fputs(limits[i].error, stderr);
            }
            return 0;
        }
        if (limits[i].fixed) {
            *limits[i].fixed = number;
        } else {
            *limits[i].native = number;
        }
        return 1;
    }
    return invalid_option();
}

/* The NULL-terminated choices are in Member Core mode order. Apply each
 * accepted option immediately, including repeats, and stop on the first error. */
static int set_member_choice(const char *value, const char *const choices[], void (*apply)(int),
                             const char *error) {
    for (int mode = 0; choices[mode]; mode++) {
        if (!strcmp(value, choices[mode])) {
            apply(mode);
            return 1;
        }
    }
    fputs(error, stderr);
    return 0;
}

static int set_startup_charset(RuntimeOptions *options, const char *value) {
    TerminalCharset probe = {0};
    if (!terminal_encoding_parse(value, &options->session.default_encoding) ||
        !terminal_charset_set(&probe, options->session.default_encoding)) {
        fputs("invalid --charset: use an available UTF-8, CP932, Shift_JIS or EUC-JP converter\n",
              stderr);
        return 0;
    }
    terminal_charset_close(&probe);
    return 1;
}

static int apply_value(RuntimeOptions *options, LnSshConfig *ssh, const char *name,
                       const char *value) {
    /* Each service owns its validation and state. Apply one value at a time
     * so repeated flags and conflicting socket paths retain their order. */
    static const struct {
        const char *name;
        int (*apply)(const char *);
        const char *error;
    } services[] = {
        {"--areapc88-isolation-socket", doors_areapc88_config,
         "AREA-PC88 requires FreeBSD and a valid, distinct socket path\n"},
        {"--door-isolation-socket", doors_isolation_config,
         "Door isolation unsupported or invalid socket\n"},
        {"--disable", board_disable_feature, "disable: chat|mail|vault required\n"},
        {"--display-theme", session_display_default_theme, "invalid --display-theme\n"},
    };
    if (store_argument(options, ssh, name, value)) {
        return 1;
    }
    for (size_t i = 0; i < sizeof(services) / sizeof(*services); i++) {
        if (strcmp(name, services[i].name)) {
            continue;
        }
        if (!services[i].apply(value)) {
            fputs(services[i].error, stderr);
            return 0;
        }
        return 1;
    }
    if (!strcmp(name, "--charset")) {
        return set_startup_charset(options, value);
    }
    if (!strcmp(name, "--registration-form")) {
        static const char *const forms[] = {"simple", "detailed", NULL};
        return set_member_choice(value, forms, members_registration_form,
                                 "registration-form: simple|detailed required\n");
    } else if (!strcmp(name, "--id-digits")) {
        unsigned digits = (unsigned)(value[0] - '0');
        if (!*value || value[1] || !member_id_digits_valid(digits)) {
            return 0;
        }
        options->id_digits = digits;
    } else if (!strcmp(name, "--id-mode")) {
        static const char *const ids[] = {"free", "auto", NULL};
        return set_member_choice(value, ids, members_id_mode, "id-mode: free|auto required\n");
    } else if (!strcmp(name, "--registration")) {
        static const char *const modes[] = {
            [MEMBER_REGISTRATION_OPEN] = "open",
            [MEMBER_REGISTRATION_APPROVAL] = "approval",
            [MEMBER_REGISTRATION_CLOSED] = "closed",
            NULL,
        };
        return set_member_choice(value, modes, members_registration,
                                 "registration: open|approval|closed required\n");
    } else {
        return apply_limit(&options->session.policy, ssh, name, value);
    }
    return 1;
}

/* Consume only the leading options. A value can itself start with "--".
 * Return the number consumed, or -1 after the first rejected argument. */
int runtime_parse_options(RuntimeOptions *options, LnSshConfig *ssh, int argc, char **argv) {
    initialize_options(options, ssh);
    int i = 1;
    while (i < argc && !strncmp(argv[i], "--", 2)) {
        const char *name = argv[i++];
        if (apply_flag(options, name)) {
            continue;
        }
        if (i == argc) {
            invalid_option();
            return -1;
        }
        if (!apply_value(options, ssh, name, argv[i++])) {
            return -1;
        }
    }
    ssh->public_keys = options->ssh_keys != NULL;
    return i - 1;
}

/* The positional port accepts the legacy strtol spelling, including leading
 * whitespace and a sign. Do not apply the stricter numeric option grammar. */
int runtime_parse_positionals(RuntimeOptions *options, int argc, char *const argv[]) {
    char *end = NULL;
    long port = (argc >= 2 && argc <= 5) ? strtol(argv[1], &end, 10) : -1;
    if (port < 0 || port > 65535 || !end || end == argv[1] || *end) {
        fprintf(stderr,
                "usage: runtime [--ui-policy FIXED|MEMBERS|ALL] [--ui-default NAME] "
                "[--ui-allow NAME,...] [--ssh-port PORT --ssh-host-key FILE] [--ssh-bind IPv4] "
                "[--ssh-member-keys FILE] [--ssh-attempts N] [--ssh-timeout SECONDS] "
                "[--database FILE | --database-structured FILE] [--level-seconds LEVEL:SECONDS] "
                "[--time-warning N] [--time-grace N] [--userlog-public] [--userlog-keep N] "
                "[--idle-seconds N] [--user-log FILE|-] [--gather-count N] [--chat-log FILE|-] "
                "[--max-articles N] [--max-mail N] [--max-user-posts N] [--banner FILE] "
                "[--disable chat|mail|vault] [--registration open|approval|closed] "
                "[--id-mode free|auto] [--id-prefix PREFIX] [--id-digits 1..8] [--id-first NAME] "
                "[--rtbbs-member-policy] [--login-text-dir DIR] "
                "[--registration-form simple|detailed] [--door-isolation-socket FILE] "
                "[--areapc88-isolation-socket FILE] [--doors FILE] [--link-accounts FILE] "
                "[--zmodem-helper FILE] [--vault-dir DIR] [--bind IPv4] [--menu] [--menu-dir DIR] "
                "[--help-dir DIR] [--display-dir DIR] [--display-local-dir DIR] [--display-ansi] "
                "[--display-theme default|contrast|monochrome] [--telnet] [--charset NAME] "
                "[--lang TAG] [--admins FILE] PORT [BOARD_FILE [MEMBERS_FILE [CATALOG_FILE]]] "
                "(default bind: 127.0.0.1)\n");
        return -1;
    }
    options->board_file = argc >= 3 ? argv[2] : NULL;
    options->members_file = argc >= 4 ? argv[3] : NULL;
    options->catalog_file = argc == 5 ? argv[4] : NULL;
    /* An explicitly empty path still counts as supplied. */
    options->session.board_enabled = options->board_file != NULL;
    options->session.member_mode = options->session.board_enabled && options->members_file != NULL;
    return (int)port;
}
