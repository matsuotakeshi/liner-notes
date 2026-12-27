/** @file
 * @brief Process-wide site policy, worker and journal startup, independent of socket state.
 */
#define _POSIX_C_SOURCE 200809L
#include "runtime_site.h"
#include "runtime_limits.h"
#include "runtime_presentation.h"
#include "board.h"
#include "chat.h"
#include "members.h"
#include "storage_sqlite.h"
#include "userlog.h"
#include "vault_bridge.h"
#include "zmodem_host.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int runtime_site_prepare(const RuntimeOptions *options) {
    if (options->session.zhelper && !zhost_supported(options->session.zhelper)) {
        fprintf(stderr, "zmodem: requires an executable absolute helper path on POSIX\n");
        return 2;
    }
    int result = runtime_load_legacy_menus(options);
    if (result) {
        return result;
    }
    if (!members_id_format(options->id_prefix, options->id_digits) ||
        !members_first_id(options->id_first)) {
        fprintf(stderr, "invalid ID format\n");
        return 2;
    }
    if (options->database_path) {
        if (!(options->structured_database ? storage_init_structured(options->database_path)
                                           : storage_init(options->database_path))) {
            fprintf(stderr, "database: cannot open/lock/validate\n");
            return 2;
        }
        atexit(storage_shutdown);
    }
    if (options->limits_path && !ln_limits_load(options->limits_path)) {
        fprintf(stderr, "limits: invalid configuration\n");
        return 2;
    }
    return 0;
}

/* Only UTC can be selected without an installed zone file. Check the
 * zone before changing the process environment for all workers. */
static int valid_timezone(const char *zone) {
    if (!strcmp(zone, "UTC")) {
        return 1;
    }
    static const char allowed[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789/_+-";
    char path[512];
    if (!*zone || *zone == '/' || strstr(zone, "..") || strspn(zone, allowed) != strlen(zone) ||
        snprintf(path, sizeof(path), "/usr/share/zoneinfo/%s", zone) >= (int)sizeof(path)) {
        return 0;
    }
    FILE *file = fopen(path, "rb");
    if (!file) {
        fprintf(stderr, "timezone: unknown IANA zone\n");
        return 0;
    }
    char magic[4];
    int valid = fread(magic, 1, sizeof(magic), file) == sizeof(magic) &&
                !memcmp(magic, "TZif", sizeof(magic));
    fclose(file);
    return valid;
}

static int configure_timezone(const char *zone) {
    if (!valid_timezone(zone)) {
        return 2;
    }
#ifdef _WIN32
    if (_putenv_s("TZ", zone)) {
        return 2;
    }
    _tzset();
#else
    if (setenv("TZ", zone, 1)) {
        return 2;
    }
    tzset();
#endif
    return 0;
}

int runtime_site_load(const RuntimeOptions *options, void (*stop_handler)(int)) {
    int result = configure_timezone(options->zone);
    if (result) {
        return result;
    }
    result = runtime_load_site_text(options);
    if (result) {
        return result;
    }
    if (options->vault_directory &&
        (!options->members_file || !vault_bridge_open(options->vault_directory))) {
        fprintf(stderr, "vault: requires initialized directory and board/member files\n");
        return 2;
    }
    signal(SIGINT, stop_handler);
    signal(SIGTERM, stop_handler);
    if (options->admins_path && !options->members_file) {
        fprintf(stderr, "admins: requires board and member files\n");
        return 2;
    }
    if (options->link_accounts_path &&
        (!options->members_file || !board_link_config(options->link_accounts_path))) {
        fprintf(stderr, "link: invalid board/account allowlist\n");
        return 2;
    }
    return 0;
}

static int log_disabled(const char *path) {
    return path && !strcmp(path, "-");
}

static int open_startup_user_log(const RuntimeOptions *options) {
    if (!options->board_file || log_disabled(options->user_log)) {
        return 1;
    }
    if (options->user_log) {
        return userlog_open_file(options->user_log);
    }
    return userlog_open(options->members_file ? options->members_file : options->board_file);
}

/* Build the default before checking the chat switch. An overlong path is
 * a configuration error even when chat is disabled. */
static int resolve_chat_log_path(RuntimeOptions *options) {
    if (options->chat_log || !options->members_file) {
        return 1;
    }
    int length = snprintf(options->chat_default, sizeof(options->chat_default), "%s.chatlog",
                          options->members_file);
    if (length < 0 || (size_t)length >= sizeof(options->chat_default)) {
        return 0;
    }
    options->chat_log = options->chat_default;
    return 1;
}

int runtime_site_start_board(RuntimeOptions *options) {
    const char *members = options->members_file;
    if (options->board_file && !board_start_config(options->board_file, members,
                                                   options->catalog_file, options->admins_path)) {
        return 1;
    }
    if (!open_startup_user_log(options)) {
        fprintf(stderr, "userlog: cannot open/lock/validate\n");
        board_stop();
        return 1;
    }
    if (!resolve_chat_log_path(options)) {
        return 2;
    }
    const char *chat_path = options->chat_log;
    if (chat_path && !log_disabled(chat_path) && board_feature_enabled("chat") &&
        !chat_log_open(chat_path)) {
        fprintf(stderr, "chat log: cannot open/lock/validate\n");
        board_stop();
        return 1;
    }
    return 0;
}

void runtime_site_close(void) {
    userlog_close();
    board_stop();
    vault_bridge_close();
    chat_log_close();
}
