/* Parse startup arguments without installing a key map or opening listeners. */
#define _POSIX_C_SOURCE 200809L
#include "runtime_options.h"
#include "activity.h"
#include "doors.h"
#include "member_startup.h"
#include "session_display.h"
#include "store_limits.h"
#include "userlog.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

uint32_t limit_articles, limit_mail, limit_user_posts;
unsigned gather_limit, userlog_keep;
int userlog_public;
static RuntimeOptions options;
static LnSshConfig ssh;
static unsigned services;

/* Record the order of service calls without touching the station. */
int doors_isolation_config(const char *path) {
    assert(services++ == 0 && !strcmp(path, "general"));
    return 1;
}

int doors_areapc88_config(const char *path) {
    assert(services++ == 1 && !strcmp(path, "area"));
    return 1;
}

int board_disable_feature(const char *feature) {
    assert(services++ == 2 && !strcmp(feature, "mail"));
    return 1;
}

int session_display_default_theme(const char *name) {
    assert(services++ == 3 && !strcmp(name, "bad"));
    return 0;
}

static void endpoints(void) {
    char *defaults[] = {"runtime", "0"};
    memset(&options, 0x55, sizeof(options));
    memset(&ssh, 0x55, sizeof(ssh));
    assert(runtime_parse_options(&options, &ssh, 2, defaults) == 0);
    assert(!ssh.port && !ssh.host_key && !ssh.public_keys && !options.ssh_keys);
    assert(!strcmp(ssh.bind, "127.0.0.1") && ssh.attempts == 6 && ssh.timeout == 60);
    assert(options.session.terminal_mode == TERMINAL_RAW);
    assert(runtime_parse_positionals(&options, 2, defaults) == 0);
    assert(!options.session.board_enabled && !options.session.member_mode);

    char *args[] = {"runtime",
                    "--ssh-bind",
                    "127.0.0.2",
                    "--ssh-host-key",
                    "key",
                    "--ssh-member-keys",
                    "map",
                    "--ssh-port",
                    "2222",
                    "--telnet",
                    "--ssh-attempts",
                    "4",
                    "--ssh-timeout",
                    "59",
                    "--ssh-port",
                    "65535",
                    " +23",
                    "",
                    "members",
                    "--catalog"};
    int argc = (int)(sizeof(args) / sizeof(*args));
    int used = runtime_parse_options(&options, &ssh, argc, args);
    assert(used == 15 && ssh.port == 65535 && ssh.attempts == 4 && ssh.timeout == 59);
    assert(ssh.bind == args[2] && ssh.host_key == args[4]);
    assert(ssh.public_keys && options.ssh_keys == args[6]);
    assert(options.session.terminal_mode == TERMINAL_TELNET);
    assert(runtime_parse_positionals(&options, argc - used, args + used) == 23);
    assert(options.session.board_enabled && options.session.member_mode);
    assert(options.board_file == args[17] && options.members_file == args[18]);
    assert(options.catalog_file == args[19]);

    char *map[] = {"runtime", "--ssh-member-keys", "--menu", "65535"};
    assert(runtime_parse_options(&options, &ssh, 4, map) == 2);
    assert(ssh.public_keys && options.ssh_keys == map[2] && !ssh.port);
    assert(!options.session.menu_mode);
}

static void member_choices(void) {
    char *closed[] = {"runtime", "--registration", "closed", "--registration-form",
                      "simple",  "--id-mode",      "auto",   "--id-digits",
                      "8"};
    assert(runtime_parse_options(&options, &ssh, 9, closed) == 8);
    assert(members_registration_mode() == MEMBER_REGISTRATION_CLOSED);
    assert(!members_detailed_form() && members_auto_ids() && options.id_digits == 8);
    char *wrong[] = {"runtime", "--registration", "open", "--id-mode", "AUTO", "--id-mode", "free"};
    assert(runtime_parse_options(&options, &ssh, 7, wrong) == -1);
    assert(members_registration_mode() == MEMBER_REGISTRATION_OPEN && members_auto_ids());
}

static void station_settings(void) {
    char *args[] = {"runtime",  "--registration",
                    "closed",   "--registration-form",
                    "detailed", "--id-mode",
                    "auto",     "--id-digits",
                    "5",        "--database-structured",
                    "first",    "--database",
                    "last",     "--id-mode",
                    "free",     "--charset",
                    "UTF-8",    "--registration",
                    "approval", "--level-seconds",
                    "5:86400",  "23"};
    int argc = (int)(sizeof(args) / sizeof(*args));
    assert(runtime_parse_options(&options, &ssh, argc, args) == argc - 2);
    assert(members_registration_mode() == MEMBER_REGISTRATION_APPROVAL);
    assert(members_detailed_form() && !members_auto_ids() && options.id_digits == 5);
    assert(options.structured_database && options.database_path == args[12]);
    assert(options.session.policy.level_seconds[5] == 86400);
    assert(options.session.default_encoding == CHARSET_UTF8);

    char *stop[] = {"runtime", "--door-isolation-socket",
                    "general", "--areapc88-isolation-socket",
                    "area",    "--disable",
                    "mail",    "--display-theme",
                    "bad",     "--registration",
                    "open"};
    assert(runtime_parse_options(&options, &ssh, 11, stop) == -1);
    assert(services == 4 && members_registration_mode() == MEMBER_REGISTRATION_APPROVAL);
}

static void bad_input(void) {
    members_registration_form(1);
    members_registration(MEMBER_REGISTRATION_APPROVAL);
    char *invalid[] = {"", "65536", "+1", " 42", "-1", "3x", "4294967296"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        char *args[] = {"runtime", "--ssh-port", "22", "--ssh-port", invalid[i], "--menu"};
        assert(runtime_parse_options(&options, &ssh, 6, args) == -1);
        assert(ssh.port == 22 && !options.session.menu_mode);
    }
    char *missing[] = {"runtime", "--ssh-host-key"};
    assert(runtime_parse_options(&options, &ssh, 2, missing) == -1);
    char *invalid_form[] = {"runtime", "--registration-form", "unknown", "--registration", "open"};
    assert(runtime_parse_options(&options, &ssh, 5, invalid_form) == -1);
    assert(members_detailed_form() && members_registration_mode() == MEMBER_REGISTRATION_APPROVAL);
    char *invalid_port[] = {"runtime", "65536"};
    assert(runtime_parse_positionals(&options, 2, invalid_port) == -1);
}

int main(void) {
    endpoints();
    member_choices();
    station_settings();
    bad_input();
    puts("PASS: startup paths, option order, SSH defaults and rejected arguments");
    return 0;
}
