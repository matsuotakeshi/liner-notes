#define _POSIX_C_SOURCE 200809L
#include "session_web_request.h"
#include "session_internal.h"
#include "app_limits.h"
#include "date_filter.h"
#include "mail_query.h"
#include "member_fields.h"
#include "vault_commands.h"
#include <stdio.h>
#include <string.h>

/* Existing VIEW grammar limits and selectors in the worker's 'Z' operation. */
enum {
    VIEW_PATH_BYTES = 48,
    VIEW_LOGIN_BYTES = 32,
    VIEW_GROUP_MAX = 100,
    PROFILE_GROUP_SCOPE = 100,
    QUERY_FIND = 3,
    QUERY_SCAN = 4,
    QUERY_GLOBAL = 5,
    QUERY_PROFILE = 7,
    QUERY_PROFILES = 10,
    QUERY_NEWS = 11
};

/** Both article scans and searches use the same scope, author and title grammar. */
static int article_query(OperationRequest *q, uint32_t board, const char *filter, int action) {
    if (board > CATALOG_MAX || !session_impl_safe_text(filter) ||
        !session_impl_find_arguments(filter, q)) {
        return 0;
    }
    q->op = 'Z';
    q->action = action;
    q->board = board;
    return 1;
}

/** Zero requests the first item in the chosen direction. Only article scans take a filter. */
static int scan_request(OperationRequest *q, const char *kind, uint32_t id, uint32_t cursor,
                        const char *arg) {
    const char *space = strchr(arg, ' ');
    size_t length = space ? (size_t)(space - arg) : strlen(arg);
    if (length == strlen("DESC") && !strncmp(arg, "DESC", length)) {
        q->descending = 1;
    } else if (length != strlen("ASC") || strncmp(arg, "ASC", length)) {
        return 0;
    }
    q->cursor = cursor ? cursor : q->descending ? UINT32_MAX : 1;
    if (!strcmp(kind, "mail_scan")) {
        if (space || id) {
            return 0;
        }
        q->op = 'm';
        q->action = 'f';
        return 1;
    }
    return space && article_query(q, id, space + 1, QUERY_SCAN);
}

static int article_request(OperationRequest *q, const char *kind, uint32_t id, uint32_t cursor,
                           const char *arg) {
    if (!strcmp(kind, "find")) {
        q->cursor = cursor ? cursor : 1;
        return article_query(q, id, arg, QUERY_FIND);
    }
    if (!strcmp(kind, "board_news")) {
        uint64_t stamp;
        if (id > CATALOG_MAX || !date_filter(arg, &stamp)) {
            return 0;
        }
        q->op = 'Z';
        q->action = QUERY_NEWS;
        q->board = id;
        q->cursor = cursor ? cursor : 1;
        strcpy(q->title, arg);
        return 1;
    }
    if (!strcmp(kind, "article_audit")) {
        if (strlen(arg) > VIEW_LOGIN_BYTES || strchr(arg, ' ') || !session_impl_safe_text(arg) ||
            (id && *arg)) {
            return 0;
        }
        q->op = 'A';
        q->audit_article = id;
        q->number = cursor;
        strcpy(q->title, arg);
        return 1;
    }
    if (*arg) {
        return 0;
    }
    if (!strcmp(kind, "article_unread") && id <= CATALOG_MAX) {
        q->op = 'v';
        q->board = id;
        q->cursor = cursor;
    } else if (!strcmp(kind, "article_new") && id <= CATALOG_MAX && !cursor) {
        q->op = 'n';
        q->board = id;
    } else if (!strcmp(kind, "boards") || !strcmp(kind, "notes")) {
        q->op = !strcmp(kind, "boards") ? 'b' : 'O';
        q->number = cursor ? cursor : 1;
    } else if (!strcmp(kind, "read") && id) {
        q->op = 'R';
        q->number = id;
    } else if (!strcmp(kind, "readglobal") && id) {
        q->op = 'Z';
        q->action = QUERY_GLOBAL;
        q->number = id;
    } else if (!strcmp(kind, "tree") && id) {
        q->op = 'T';
        q->number = id;
        q->cursor = cursor;
    } else {
        return 0;
    }
    return 1;
}

/** A vault filter is either a term/date alone or a directory followed by | and the filter. */
static int file_filter(OperationRequest *q, const char *arg, uint32_t cursor, int news) {
    const char *bar = strchr(arg, '|');
    const char *filter = bar ? bar + 1 : arg;
    uint64_t stamp;
    if (!*filter || strlen(filter) > BOARD_TITLE || !session_impl_safe_text(arg) ||
        (bar && (bar == arg || bar - arg > VIEW_PATH_BYTES || strchr(filter, '|'))) ||
        (news && !date_filter(filter, &stamp))) {
        return 0;
    }
    q->action = news ? VAULT_CMD_NEWS : VAULT_CMD_SEARCH;
    q->number = cursor ? cursor : 1;
    strcpy(q->body, arg);
    return 1;
}

static int file_request(OperationRequest *q, const char *kind, uint32_t id, uint32_t cursor,
                        const char *arg) {
    q->op = 'Y';
    if (!strcmp(kind, "files") || !strcmp(kind, "file_children")) {
        if (strlen(arg) > VIEW_PATH_BYTES || strchr(arg, '|') || !session_impl_safe_text(arg)) {
            return 0;
        }
        if (!strcmp(kind, "file_children")) {
            if (id || !*arg) {
                return 0;
            }
            q->action = VAULT_CMD_CHILDREN;
            q->number = cursor;
            strcpy(q->body, arg);
        } else {
            q->action = *arg ? VAULT_CMD_IN : VAULT_CMD_LIST;
            q->number = cursor ? cursor : 1;
            strcpy(q->title, arg);
        }
        return 1;
    }
    if (!strcmp(kind, "file_search") || !strcmp(kind, "file_news")) {
        return !id && file_filter(q, arg, cursor, !strcmp(kind, "file_news"));
    }
    if (*arg) {
        return 0;
    }
    if (!strcmp(kind, "file_boards") && !id) {
        q->action = VAULT_CMD_BOARDS;
        q->number = cursor;
    } else if ((!strcmp(kind, "file_history") || !strcmp(kind, "file_stats")) && !id) {
        q->action = !strcmp(kind, "file_history") ? VAULT_CMD_HISTORY : VAULT_CMD_STATS;
        snprintf(q->title, sizeof(q->title), "%u", cursor);
    } else if (!strcmp(kind, "file_audit") && !id) {
        q->action = VAULT_CMD_AUDIT;
        q->number = cursor;
    } else if (!strcmp(kind, "file_text") && id) {
        q->action = VAULT_CMD_TEXT;
        q->number = id;
        snprintf(q->body, sizeof(q->body), "%u", cursor);
    } else {
        return 0;
    }
    return 1;
}

/** Legacy mailbox listings accept an unused ID. Search and date filters require zero. */
static int mail_request(OperationRequest *q, const char *kind, uint32_t id, uint32_t cursor,
                        const char *arg) {
    q->op = 'm';
    if (!strcmp(kind, "mail_search") || !strcmp(kind, "mail_news")) {
        int news = !strcmp(kind, "mail_news");
        uint64_t stamp;
        if (id || !*arg || strlen(arg) > BOARD_TITLE || !session_impl_safe_text(arg) ||
            (news && !date_filter(arg, &stamp))) {
            return 0;
        }
        q->action = 'L';
        q->number = news ? MAIL_LIST_NEWS : MAIL_LIST_SEARCH;
        q->cursor = cursor;
        strcpy(q->title, arg);
        return 1;
    }
    if (*arg) {
        return 0;
    }
    if (!strcmp(kind, "mail_files") && !id) {
        q->action = 'I';
        q->cursor = cursor;
    } else if (!strcmp(kind, "mail_previous") && id > 1 && !cursor) {
        q->action = 'f';
        q->cursor = id - 1;
        q->descending = 1;
    } else if (!strcmp(kind, "mail_read") && id) {
        q->action = 'R';
        q->number = id;
    } else if (!strcmp(kind, "mail") || !strcmp(kind, "mail_inbox") || !strcmp(kind, "mail_sent") ||
               !strcmp(kind, "mail_unread")) {
        q->action = 'L';
        q->cursor = cursor;
        q->number = !strcmp(kind, "mail_inbox")    ? MAIL_LIST_INBOX
                    : !strcmp(kind, "mail_sent")   ? MAIL_LIST_SENT
                    : !strcmp(kind, "mail_unread") ? MAIL_LIST_UNREAD
                                                   : MAIL_LIST_ALL;
    } else {
        return 0;
    }
    return 1;
}

static int profile_request(OperationRequest *q, const char *kind, uint32_t id, uint32_t cursor,
                           const char *arg) {
    if (!strcmp(kind, "profile")) {
        if (*arg || !id || id > MEMBER_MAX) {
            return 0;
        }
        q->op = 'Z';
        q->action = QUERY_PROFILE;
        q->number = id;
        return 1;
    }
    if (!strcmp(kind, "profile_login")) {
        if (id || cursor || strlen(arg) > VIEW_LOGIN_BYTES || strchr(arg, ' ') ||
            !session_impl_safe_text(arg)) {
            return 0;
        }
        q->op = 'Z';
        q->action = QUERY_PROFILE;
        strcpy(q->username, arg);
        return 1;
    }
    if (cursor > MEMBER_MAX || !session_impl_safe_text(arg)) {
        return 0;
    }
    const char *query = arg;
    if (!strcmp(kind, "profile_group")) {
        if (!id || id > VIEW_GROUP_MAX || *arg) {
            return 0;
        }
        q->scope = PROFILE_GROUP_SCOPE;
        q->number = id;
        query = "*";
    } else if (id) {
        return 0;
    } else if (!strcmp(kind, "profile_find")) {
        const char *space = strchr(arg, ' ');
        char field[32] = {0};
        if (!space || space == arg || (size_t)(space - arg) >= sizeof(field)) {
            return 0;
        }
        memcpy(field, arg, (size_t)(space - arg));
        int index = profile_field(field);
        if (index < 0) {
            return 0;
        }
        q->scope = index + 1;
        query = space + 1;
    } else if (strcmp(kind, "profiles")) {
        return 0;
    }
    if (!*query || strlen(query) > BOARD_TITLE) {
        return 0;
    }
    q->op = 'Z';
    q->action = QUERY_PROFILES;
    q->cursor = cursor ? cursor : 1;
    strcpy(q->title, query);
    return 1;
}

static int member_report(OperationRequest *q, const char *kind, uint32_t id, uint32_t cursor,
                         const char *arg) {
    if (!strcmp(kind, "userlog") || !strcmp(kind, "userstats") || !strcmp(kind, "usertable")) {
        if (id > MEMBER_MAX || (*arg && (id || strcmp(arg, "ALL"))) ||
            (!strcmp(kind, "userstats") && cursor)) {
            return 0;
        }
        q->op = '!';
        q->action = !strcmp(kind, "usertable") ? 'u' : !strcmp(kind, "userstats") ? 'V' : 'U';
        q->number = id;
        q->cursor = cursor;
        q->notes_unread = !!*arg;
        return 1;
    }
    if (*arg) {
        return 0;
    }
    if (!strcmp(kind, "application") && id && id <= MEMBER_MAX && !cursor) {
        q->op = '}';
        q->action = 'A';
        q->number = id;
    } else if (!strcmp(kind, "applications") && !id && cursor <= MEMBER_MAX) {
        q->op = '%';
        q->action = 'P';
        q->cursor = cursor;
    } else if (!strcmp(kind, "member_list") && !id && cursor <= MEMBER_MAX) {
        q->op = 'l';
        q->number = cursor;
    } else {
        return 0;
    }
    return 1;
}

static int conference_request(OperationRequest *q, const char *kind, uint32_t id, uint32_t cursor) {
    if (!strcmp(kind, "topic_history") && !id) {
        q->conference.action = TOPIC_HISTORY;
    } else if (!strcmp(kind, "topic_unread") && !id) {
        q->conference.action = TOPIC_UNREAD;
    } else if (!strcmp(kind, "conf_rooms") && !id) {
        q->conference.action = CONFERENCE_LIST;
    } else if (!strcmp(kind, "conf_history") && id) {
        q->conference.action = CONFERENCE_HISTORY;
    } else if (!strcmp(kind, "conf_unread")) {
        q->conference.action = CONFERENCE_UNREAD;
    } else if (!strcmp(kind, "conf_position") && id && !cursor) {
        q->conference.action = CONFERENCE_POSITION;
    } else {
        return 0;
    }
    q->op = BOARD_CONFERENCE;
    q->conference.room = id;
    q->conference.cursor = cursor;
    return 1;
}

/** Fixed forms take no argument or cursor. A required ID always maps to number. */
static int fixed_request(OperationRequest *q, const char *kind, uint32_t id) {
    static const struct {
        const char *kind;
        int needs_id;
        char op;
        int action;
    } forms[] = {
        {"chat_online", 0, '&', 'O'},
        {"chat_prefs", 0, '&', 'p'},
        {"chat_room", 0, '&', 'W'},
        {"chat_status", 0, '!', 'V'},
        {"article_draft", 0, 'o', 0},
        {"mail_draft", 0, 'm', 'O'},
        {"mail_next", 0, 'm', 'N'},
        {"connections", 0, '!', 'L'},
        {"preferences", 0, BOARD_PREFERENCES, 0},
        {"upload_status", 1, '^', 'S'},
        {"mail_upload", 1, BOARD_MAIL_TRANSFER, 'S'},
        {"file_detail", 1, 'Y', VAULT_CMD_INFO},
        {"article_prev", 1, 'B', 0},
        {"article_next", 1, 'N', 0},
        {"article_parent", 1, 'U', 0},
        {"article_child", 1, 'C', 0},
    };
    for (size_t i = 0; i < sizeof(forms) / sizeof(*forms); i++) {
        if (forms[i].needs_id == (id != 0) && !strcmp(kind, forms[i].kind)) {
            q->op = forms[i].op;
            q->action = forms[i].action;
            q->number = id;
            return 1;
        }
    }
    return 0;
}

/** Prefixes select a parser only. Each parser must match a complete view name. */
static int has_prefix(const char *kind, const char *prefix) {
    return strncmp(kind, prefix, strlen(prefix)) == 0;
}

int session_web_request(OperationRequest *q, const char *kind, uint32_t id, uint32_t cursor,
                        const char *arg) {
    if (!*arg && !cursor && fixed_request(q, kind, id)) {
        return 1;
    }
    if (!strcmp(kind, "article_scan") || !strcmp(kind, "mail_scan")) {
        return scan_request(q, kind, id, cursor, arg);
    }
    if (!strcmp(kind, "files") || has_prefix(kind, "file_")) {
        return file_request(q, kind, id, cursor, arg);
    }
    if (!strcmp(kind, "mail") || has_prefix(kind, "mail_")) {
        return mail_request(q, kind, id, cursor, arg);
    }
    if (has_prefix(kind, "profile")) {
        return profile_request(q, kind, id, cursor, arg);
    }
    if (has_prefix(kind, "user") || has_prefix(kind, "application") ||
        !strcmp(kind, "member_list")) {
        return member_report(q, kind, id, cursor, arg);
    }
    if (has_prefix(kind, "topic_") || has_prefix(kind, "conf_")) {
        return !*arg && conference_request(q, kind, id, cursor);
    }
    if (!strcmp(kind, "gather") && !*arg && !id) {
        q->op = '!';
        q->action = 'G';
        q->cursor = cursor;
        return 1;
    }
    return article_request(q, kind, id, cursor, arg);
}
