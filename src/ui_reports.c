#define _POSIX_C_SOURCE 200809L
#include "ui_format_internal.h"
#include "date_filter.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

static void report_stamp(unsigned long long value, char out[40]) {
    time_t at = (time_t)value;
    struct tm tm;
#ifdef _WIN32
    int ok = value && !localtime_s(&tm, &at);
#else
    int ok = value && localtime_r(&at, &tm) != NULL;
#endif
    if (!ok || !strftime(out, 40, date_pattern(), &tm)) {
        strcpy(out, "-");
    }
}
static void report_next(UiOutput *t, const Ui *u, unsigned id) {
    if (!ui_render_reply(t, MSG_REPORT_NEXT, &(UiReplyData){.item = id})) {
        ui_append(t, ui_text(u, MSG_REPORT_NEXT), id);
    }
}

static int station_report(const Ui *u, const char *wire, UiOutput *t) {
    unsigned id, user;
    if (!strcmp(wire, "MENU MODE SAVED\r\n") || !strcmp(wire, "MENU MODE CHANGED\r\n")) {
        ui_reply(t, u, MSG_MENU_MODE_CHANGED, 0, 0);
        return 1;
    }
    if (!strcmp(wire, "BOARD GUEST SAVED\r\n")) {
        ui_reply(t, u, MSG_BOARD_GUEST_SAVED, 0, 0);
        return 1;
    }
    if (!strcmp(wire, "BOARD TREE DELETED\r\n")) {
        ui_append(t, "%s",
                  u->language == LANGUAGE_JA ? "ボードと配下を削除し、記事を取り消しました。\r\n"
                                             : "Board tree deleted; articles withdrawn.\r\n");
        return 1;
    }
    if (sscanf(wire, "AUTHOR CHANGED %u %u", &id, &user) == 2) {
        ui_reply(t, u, MSG_AUTHOR_CHANGED, id, user);
        return 1;
    }
    if (!strncmp(wire, "GUEST HANDLE ", 13)) {
        ui_append(t, u->language == LANGUAGE_JA ? "接続中ハンドル: %s" : "Connection handle: %s",
                  wire + 13);
        return 1;
    }
    if (!strncmp(wire, "GAMES\r\n", 7)) {
        ui_append(t, "%s",
                  u->language == LANGUAGE_JA
                      ? "外部ゲーム（ゲームメニューでは番号、直接起動は DOOR 番号）\r\n"
                      : "Native games (number in game menu; DOOR id for direct launch)\r\n");
        if (!strncmp(wire + 7, "END GAMES", 9)) {
            ui_append(t, "%s",
                      u->language == LANGUAGE_JA ? "現在利用できるゲームはありません。\r\n"
                                                 : "No games are available for this account.\r\n");
        }
        const char *p = wire + 7;
        while (!strncmp(p, "GAME ", 5)) {
            unsigned game, seconds;
            int n = 0;
            if (sscanf(p, "GAME %u %u %n", &game, &seconds, &n) != 2) {
                break;
            }
            const char *end = strstr(p + n, "\r\n");
            if (!end) {
                break;
            }
            ui_append(t,
                      u->language == LANGUAGE_JA ? "%u: %.*s（制限 %u 秒）\r\n"
                                                 : "%u: %.*s (limit %u seconds)\r\n",
                      game, (int)(end - p - n), p + n, seconds);
            p = end + 2;
        }
        return 1;
    }
    return 0;
}

static int file_report(const Ui *u, const char *wire, UiOutput *t) {
    unsigned id, bytes;
    if (!strcmp(wire, "DOCUMENT EDIT\r\n")) {
        ui_reply(t, u, MSG_DOCUMENT_EDIT_STARTED, 0, 0);
        return 1;
    }
    if (!strcmp(wire, "BUFFER IMPORTED\r\n")) {
        ui_reply(t, u, MSG_SHARED_BUFFER_IMPORTED, 0, 0);
        return 1;
    }
    if (!strcmp(wire, "GROUP MOVED\r\n")) {
        ui_reply(t, u, MSG_GROUP_MOVED, 0, 0);
        return 1;
    }
    if (sscanf(wire, "FILE OWNER CHANGED %u", &id) == 1) {
        ui_reply(t, u, MSG_FILE_OWNER_CHANGED, id, 0);
        return 1;
    }
    if (sscanf(wire, "FILE ATTRIBUTE CHANGED %u", &id) == 1) {
        ui_reply(t, u, MSG_FILE_ATTRIBUTE_CHANGED, id, 0);
        return 1;
    }
    if (sscanf(wire, "FILETEXT %u %u", &id, &bytes) == 2) {
        const char *body = strstr(wire, "\r\n"), *end = NULL, *next = wire;
        while ((next = strstr(next, "\r\nEND TEXT NEXT ")) != NULL) {
            end = next;
            next += 2;
        }
        if (body && end && end >= body + 2) {
            ui_append(t,
                      u->language == LANGUAGE_JA ? "ファイル %u（位置 %u バイト）\r\n"
                                                 : "File %u (byte offset %u)\r\n",
                      id, bytes);
            ui_append(t, "%.*s\r\n", (int)(end - (body + 2)), body + 2);
            if (sscanf(end + 2, "END TEXT NEXT %u", &id) == 1 && id) {
                report_next(t, u, id);
            }
            return 1;
        }
    }
    return 0;
}

static int board_report(const Ui *u, const char *wire, UiOutput *t) {
    unsigned id, user;
    if (!strcmp(wire, "BOARD OPTIONS SAVED\r\n")) {
        ui_append(t, "%s", ui_text(u, MSG_BOARD_OPTIONS_SAVED));
        return 1;
    }
    if (!strcmp(wire, "BOARD PASSWORD SAVED\r\n")) {
        ui_append(t, "%s", ui_text(u, MSG_BOARD_PASSWORD_SAVED));
        return 1;
    }
    if (!strcmp(wire, "BOARD PASSWORD\r\n")) {
        ui_append(t, "%s", ui_text(u, MSG_BOARD_PASSWORD_PROMPT));
        return 1;
    }
    if (!strcmp(wire, "BOARD INFO EDIT\r\n")) {
        ui_reply(t, u, MSG_BOARD_INFO_EDIT, 0, 0);
        return 1;
    }
    if (!strcmp(wire, "BOARD INFO SAVED\r\n")) {
        ui_append(t, "%s", ui_text(u, MSG_BOARD_INFO_SAVED));
        return 1;
    }
    if (!strcmp(wire, "ARTICLE IMPORTED TO BUFFER\r\n")) {
        ui_reply(t, u, MSG_ARTICLE_IMPORTED, 0, 0);
        return 1;
    }
    if (!strcmp(wire, "BOARD DELETED\r\n")) {
        ui_append(t, "%s", ui_text(u, MSG_BOARD_DELETED));
        return 1;
    }

    if (!strncmp(wire, "BOARDOPTIONS ", 13)) {
        ui_append(t, ui_text(u, MSG_BOARD_OPTIONS), wire + 13);
        return 1;
    }
    if (sscanf(wire, "THREAD MOVED %u %u", &id, &user) == 2) {
        ui_reply(t, u, MSG_THREAD_MOVED, id, user);
        return 1;
    }
    if (sscanf(wire, "POST SAVED LOG FAILED %u", &id) == 1) {
        ui_reply(t, u, MSG_POST_LOG_FAILED, id, 0);
        return 1;
    }
    return 0;
}

static int access_report(const Ui *u, const char *wire, UiOutput *t) {
    unsigned id;
    char stamp[40];
    if (sscanf(wire, "BOARDACCESS %u", &id) == 1) {
        ui_append(t, ui_text(u, MSG_BOARD_ACCESS), id);
        const char *p = strstr(wire, "\r\n");
        if (p) {
            p += 2;
        }
        while (p && *p) {
            unsigned row, article, actor;
            char action;
            unsigned long long when;
            if (sscanf(p, "ACCESSROW %u %u %u %c %llu", &row, &article, &actor, &action, &when) ==
                5) {
                report_stamp(when, stamp);
                ui_append(t, ui_text(u, MSG_BOARD_ACCESS_ROW), row, stamp, actor,
                          action == 'P' ? ui_text(u, MSG_ACCESS_POST) : ui_text(u, MSG_ACCESS_READ),
                          article);
            }
            if (sscanf(p, "END NEXT %u", &id) == 1 && id) {
                report_next(t, u, id);
            }
            p = strstr(p, "\r\n");
            if (p) {
                p += 2;
            }
        }
        return 1;
    }
    return 0;
}

static int management_report(const Ui *u, const char *wire, UiOutput *t) {
    unsigned id, user;
    if (sscanf(wire, "PASSWORD RESET %u", &id) == 1) {
        ui_reply(t, u, MSG_PASSWORD_RESET, id, 0);
        return 1;
    }
    if (sscanf(wire, "SIGOP SET %u %u", &id, &user) == 2) {
        ui_reply(t, u, MSG_SIGOP_SET, id, user);
        return 1;
    }
    if (!strncmp(wire, "SIGOPS\r\n", 8)) {
        ui_append(t, "%s", ui_text(u, MSG_SIGOPS_HEADER));
        const char *p = wire + 8;
        while (*p) {
            if (sscanf(p, "SIGOP %u %u", &id, &user) == 2) {
                ui_append(t, ui_text(u, MSG_SIGOP_ROW), id, user);
            }
            const char *end = strstr(p, "\r\n");
            if (!end) {
                break;
            }
            p = end + 2;
        }
        return 1;
    }
    if (sscanf(wire, "BOARD UPDATED %u", &id) == 1) {
        ui_reply(t, u, MSG_BOARD_UPDATED, id, 0);
        return 1;
    }
    if (!strncmp(wire, "FILEBOARD UPDATED", 17)) {
        ui_reply(t, u, MSG_FILEBOARD_UPDATED, 0, 0);
        return 1;
    }
    if (!strncmp(wire, "FILEBOARDSETTING ", 17)) {
        ui_append(t, ui_text(u, MSG_FILEBOARD_SETTING), wire + 17);
        return 1;
    }
    if (!strncmp(wire, "BOARDSETTING ", 13)) {
        ui_append(t, ui_text(u, MSG_BOARD_SETTING), wire + 13);
        return 1;
    }
    return 0;
}

static int activity_report(const Ui *u, const char *wire, UiOutput *t) {
    unsigned id, connection, user;
    unsigned long long value, elapsed, at;
    char stamp[40];
    if (sscanf(wire, "USERSTATS %u LOGINS %llu SECONDS %llu LAST %llu", &user, &value, &elapsed,
               &at) == 4) {
        report_stamp(at, stamp);
        ui_append(t, ui_text(u, MSG_USER_STATS), user, value, elapsed, stamp);
        return 1;
    }
    if (!strncmp(wire, "USERTABLE ", 10)) {
        ui_append(
            t,
            u->language == LANGUAGE_JA
                ? "接続  会員  ログイン / 終了 (%s)  秒数  回数  接続方式\r\n"
                : "Connection / member / login / logout (%s) / seconds / count / transport\r\n",
            date_zone());
        const char *p = strstr(wire, "\r\n");
        if (p) {
            p += 2;
        }
        while (p && *p) {
            unsigned long long login, logout, seconds, count;
            char transport[12], start[40], end[40];
            if (sscanf(p, "SESSIONROW %u %u %llu %llu %llu %llu %11s", &connection, &user, &login,
                       &logout, &seconds, &count, transport) == 7) {
                report_stamp(login, start);
                report_stamp(logout, end);
                ui_append(t, "%u / %u / %s / %s / %llu / %llu / %s\r\n", connection, user, start,
                          logout                       ? end
                          : u->language == LANGUAGE_JA ? "接続中"
                                                       : "online",
                          seconds, count, transport);
            }
            if (sscanf(p, "END NEXT %u", &id) == 1 && id) {
                report_next(t, u, id);
            }
            p = strstr(p, "\r\n");
            if (p) {
                p += 2;
            }
        }
        return 1;
    }
    return 0;
}

static int history_report(const Ui *u, const char *wire, UiOutput *t) {
    unsigned id, connection, user, file, bytes;
    unsigned long long value, elapsed, at;
    char stamp[40], subject[80], protocol[12], kind;
    int used = 0;

    MessageId header;
    if (!strncmp(wire, "USERLOG\r\n", 9)) {
        header = MSG_USERLOG_HEADER;
    } else if (!strncmp(wire, "FILEHISTORY\r\n", 13)) {
        header = MSG_DOWNLOAD_HISTORY_HEADER;
    } else if (!strncmp(wire, "FILESTATS\r\n", 11)) {
        header = MSG_DOWNLOAD_STATS_HEADER;
    } else if (!strncmp(wire, "BOARDLOG\r\n", 10)) {
        header = MSG_BOARDLOG_HEADER;
    } else {
        return 0;
    }
    ui_append(t, "%s", ui_text(u, header));
    const char *p = strstr(wire, "\r\n");
    while (p && *(p += 2)) {
        char row[1200];
        size_t n = strcspn(p, "\r\n");
        if (n >= sizeof(row)) {
            return 0;
        }
        memcpy(row, p, n);
        row[n] = 0;
        if (sscanf(row, "USERROW %u %u %u %c %llu %llu", &id, &connection, &user, &kind, &at,
                   &elapsed) == 6) {
            MessageId label = kind == 'C'   ? MSG_LOG_CONNECT
                              : kind == 'L' ? MSG_LOG_LOGIN
                              : kind == 'O' ? MSG_LOG_LOGOUT
                              : kind == 'X' ? MSG_LOG_CRASH
                                            : MSG_LOG_END;
            report_stamp(at, stamp);
            ui_append(t, ui_text(u, MSG_USERLOG_ROW), id, connection, user, ui_text(u, label),
                      stamp, elapsed);
        } else if (sscanf(row, "DOWNLOADCOUNT %u %llu", &file, &value) == 2) {
            ui_append(t, ui_text(u, MSG_DOWNLOAD_COUNT), file, value);
        } else if (sscanf(row, "DOWNLOADROW %u %u %79s %llu %u %11s", &id, &file, subject, &at,
                          &bytes, protocol) == 6) {
            report_stamp(at, stamp);
            ui_append(t, ui_text(u, MSG_DOWNLOAD_ROW), id, file, subject, stamp, bytes);
            ui_append(t, "  %s\r\n", protocol);
        } else if (sscanf(row, "BOARDCHANGE %u %u %llu %n", &id, &user, &at, &used) == 3 && used) {
            report_stamp(at, stamp);
            ui_append(t, ui_text(u, MSG_BOARDLOG_ROW), id, user, stamp, row + used);
        } else if (sscanf(row, "END NEXT %u", &id) == 1) {
            if (id) {
                report_next(t, u, id);
            } else {
                ui_reply(t, u, MSG_REPORT_END, 0, 0);
            }
        }
        p = strstr(p, "\r\n");
    }
    return 1;
}

/* Match the complete response before trying first-line-only commands.
 * Keep the historic unrecognized result for an oversized history row. */
int ui_format_report(const Ui *u, const char *wire, UiOutput *t) {
    return station_report(u, wire, t) || file_report(u, wire, t) || board_report(u, wire, t) ||
           access_report(u, wire, t) || management_report(u, wire, t) ||
           activity_report(u, wire, t) || history_report(u, wire, t);
}
