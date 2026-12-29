#define _POSIX_C_SOURCE 200809L
#include "session_web_request.h"
#include "session_internal.h"
#include "bounded_text.h"
#include "app_limits.h"
#include "command_word.h"
#include "date_filter.h"
#include "mail_query.h"
#include "member_fields.h"
#include "session_profile_request.h"
#include "vault_commands.h"
#include "session_vault_request.h"
#include <stdio.h>
#include <string.h>

enum { VIEW_LOGIN_BYTES = 32 };

/** The audit and profile views accept an empty field but never a second word. */
static int view_login_field(const char *arg) {
    return bounded_text_line(arg, VIEW_LOGIN_BYTES) && !strchr(arg, ' ');
}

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
    const char *filter;
    if (!session_impl_scan_direction(arg, &q->descending, &filter)) {
        return 0;
    }
    q->cursor = cursor ? cursor : (q->descending ? UINT32_MAX : 1);
    if (!strcmp(kind, "mail_scan")) {
        if (filter || id) {
            return 0;
        }
        q->op = 'm';
        q->action = 'f';
        return 1;
    }
    return filter && article_query(q, id, filter, EXTRA_SCAN);
}

/** Reads use a nonzero article number. Only a tree consumes the page cursor. */
static int article_by_number(OperationRequest *q, const char *kind, uint32_t id, uint32_t cursor) {
    if (!id) {
        return 0;
    }
    if (!strcmp(kind, "read")) {
        q->op = 'R';
    } else if (!strcmp(kind, "readglobal")) {
        q->op = 'Z';
        q->action = EXTRA_DIRECT;
    } else if (!strcmp(kind, "tree")) {
        q->op = 'T';
        q->cursor = cursor;
    } else {
        return 0;
    }
    q->number = id;
    return 1;
}

/** Catalog pages ignore the legacy ID. Unread and new views take a board scope. */
static int article_browse(OperationRequest *q, const char *kind, uint32_t id, uint32_t cursor) {
    if (!strcmp(kind, "boards") || !strcmp(kind, "notes")) {
        q->op = !strcmp(kind, "boards") ? 'b' : 'O';
        q->number = cursor ? cursor : 1;
        return 1;
    }
    if (!strcmp(kind, "article_unread") && id <= CATALOG_MAX) {
        q->op = 'v';
        q->board = id;
        q->cursor = cursor;
        return 1;
    }
    if (!strcmp(kind, "article_new") && id <= CATALOG_MAX && !cursor) {
        q->op = 'n';
        q->board = id;
        return 1;
    }
    return article_by_number(q, kind, id, cursor);
}

static int article_request(OperationRequest *q, const char *kind, uint32_t id, uint32_t cursor,
                           const char *arg) {
    if (!strcmp(kind, "find")) {
        q->cursor = cursor ? cursor : 1;
        return article_query(q, id, arg, EXTRA_FIND);
    }
    if (!strcmp(kind, "board_news")) {
        uint64_t stamp;
        if (id > CATALOG_MAX || !date_filter(arg, &stamp)) {
            return 0;
        }
        q->op = 'Z';
        q->action = EXTRA_NEWS;
        q->board = id;
        q->cursor = cursor ? cursor : 1;
        strcpy(q->title, arg);
        return 1;
    }
    if (!strcmp(kind, "article_audit")) {
        if (!view_login_field(arg) || (id && *arg)) {
            return 0;
        }
        q->op = 'A';
        q->audit_article = id;
        q->number = cursor;
        strcpy(q->title, arg);
        return 1;
    }
    return !*arg && article_browse(q, kind, id, cursor);
}

/** A vault filter is either a term/date alone or a directory followed by | and the filter. */
static int file_filter(OperationRequest *q, const char *arg, uint32_t cursor, int news) {
    const char *bar = strchr(arg, '|');
    const char *filter = bar ? bar + 1 : arg;
    uint64_t stamp;
    if (!*filter || strlen(filter) > BOARD_TITLE || !session_impl_safe_text(arg) ||
        (bar && (bar == arg || bar - arg > VAULT_CATEGORY_BYTES || strchr(filter, '|'))) ||
        (news && !date_filter(filter, &stamp))) {
        return 0;
    }
    q->action = news ? VAULT_CMD_NEWS : VAULT_CMD_SEARCH;
    q->number = cursor ? cursor : 1;
    strcpy(q->body, arg);
    return 1;
}

/** The legacy file list ignores ID and accepts the root. Children require a named parent. */
static int file_directory(OperationRequest *q, const char *path, uint32_t id, uint32_t cursor,
                          int children) {
    if (!bounded_text_pipe_field(path, VAULT_CATEGORY_BYTES)) {
        return 0;
    }
    if (children) {
        if (id || !*path) {
            return 0;
        }
        session_vault_children_request(q, path, cursor);
    } else {
        q->action = *path ? VAULT_CMD_IN : VAULT_CMD_LIST;
        q->number = cursor ? cursor : 1;
        strcpy(q->title, path);
    }
    return 1;
}

/** History and statistics carry their position as decimal text in the worker request. */
static int file_report(OperationRequest *q, const char *kind, uint32_t cursor) {
    if (!strcmp(kind, "file_history") || !strcmp(kind, "file_stats")) {
        q->action = !strcmp(kind, "file_history") ? VAULT_CMD_HISTORY : VAULT_CMD_STATS;
        snprintf(q->title, sizeof(q->title), "%u", cursor);
        return 1;
    }
    if (!strcmp(kind, "file_boards")) {
        q->action = VAULT_CMD_BOARDS;
    } else if (!strcmp(kind, "file_audit")) {
        q->action = VAULT_CMD_AUDIT;
    } else {
        return 0;
    }
    q->number = cursor;
    return 1;
}

static int file_request(OperationRequest *q, const char *kind, uint32_t id, uint32_t cursor,
                        const char *arg) {
    q->op = 'Y';
    int children = !strcmp(kind, "file_children");
    if (children || !strcmp(kind, "files")) {
        return file_directory(q, arg, id, cursor, children);
    }
    if (!strcmp(kind, "file_search") || !strcmp(kind, "file_news")) {
        return !id && file_filter(q, arg, cursor, !strcmp(kind, "file_news"));
    }
    if (*arg) {
        return 0;
    }
    if (!id) {
        return file_report(q, kind, cursor);
    }
    if (strcmp(kind, "file_text")) {
        return 0;
    }
    q->action = VAULT_CMD_TEXT;
    q->number = id;
    snprintf(q->body, sizeof(q->body), "%u", cursor);
    return 1;
}

/** Legacy mailbox listings accept an unused ID. Search and date filters require zero. */
static int mail_listing(OperationRequest *q, MailListMode mode, uint32_t id, uint32_t cursor,
                        const char *arg) {
    if (mail_list_uses_filter(mode)) {
        uint64_t stamp;
        if (id || !mail_filter_text_valid(arg) ||
            (mode == MAIL_LIST_NEWS && !date_filter(arg, &stamp))) {
            return 0;
        }
        _Static_assert(sizeof(q->title) > MAIL_FILTER_BYTES, "mail filter must fit the request");
        strcpy(q->title, arg);
    } else if (*arg) {
        return 0;
    }
    q->action = 'L';
    q->number = mode;
    q->cursor = cursor;
    return 1;
}

static int mail_request(OperationRequest *q, const char *kind, uint32_t id, uint32_t cursor,
                        const char *arg) {
    static const struct {
        const char *kind;
        MailListMode mode;
    } lists[] = {
        {"mail", MAIL_LIST_ALL},           {"mail_inbox", MAIL_LIST_INBOX},
        {"mail_sent", MAIL_LIST_SENT},     {"mail_unread", MAIL_LIST_UNREAD},
        {"mail_search", MAIL_LIST_SEARCH}, {"mail_news", MAIL_LIST_NEWS},
    };
    q->op = 'm';
    for (size_t i = 0; i < sizeof(lists) / sizeof(*lists); i++) {
        if (!strcmp(kind, lists[i].kind)) {
            return mail_listing(q, lists[i].mode, id, cursor, arg);
        }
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
    } else {
        return 0;
    }
    return 1;
}

static int profile_listing(OperationRequest *q, const char *kind, uint32_t id, uint32_t cursor,
                           const char *arg) {
    if (cursor > MEMBER_MAX || !session_impl_safe_text(arg)) {
        return 0;
    }
    uint32_t start = cursor ? cursor : 1;
    if (!strcmp(kind, "profile_group")) {
        return !*arg && session_profile_group_request(q, id, start);
    }
    if (id) {
        return 0;
    }
    const char *query = arg;
    if (!strcmp(kind, "profile_find")) {
        char field[32];
        if (!command_key_value(arg, field, sizeof(field), &query) || !query) {
            return 0;
        }
        int index = profile_field(field);
        if (index < 0) {
            return 0;
        }
        q->scope = index + 1;
    } else if (strcmp(kind, "profiles")) {
        return 0;
    }
    if (!*query || strlen(query) > BOARD_TITLE) {
        return 0;
    }
    session_profile_page_request(q, q->scope, 0, start, query);
    return 1;
}

/** Only a login lookup forbids the cursor outright. Numeric lookups ignore it. */
static int profile_request(OperationRequest *q, const char *kind, uint32_t id, uint32_t cursor,
                           const char *arg) {
    if (!strcmp(kind, "profile")) {
        if (*arg || !id || id > MEMBER_MAX) {
            return 0;
        }
        q->op = 'Z';
        q->action = EXTRA_PROFILE;
        q->number = id;
        return 1;
    }
    if (!strcmp(kind, "profile_login")) {
        if (id || cursor || !view_login_field(arg)) {
            return 0;
        }
        q->op = 'Z';
        q->action = EXTRA_PROFILE;
        strcpy(q->username, arg);
        return 1;
    }
    return profile_listing(q, kind, id, cursor, arg);
}

/* Only activity reports accept ALL, and only in place of a member ID. */
static int activity_report(OperationRequest *q, const char *kind, uint32_t id, uint32_t cursor,
                           const char *arg) {
    if (id > MEMBER_MAX || (*arg && (id || strcmp(arg, "ALL")))) {
        return 0;
    }
    if (!strcmp(kind, "userlog")) {
        q->action = 'U';
    } else if (!strcmp(kind, "usertable")) {
        q->action = 'u';
    } else if (!strcmp(kind, "userstats") && !cursor) {
        q->action = 'V';
    } else {
        return 0;
    }
    q->op = '!';
    q->number = id;
    q->cursor = cursor;
    q->notes_unread = !!*arg;
    return 1;
}

static int member_report(OperationRequest *q, const char *kind, uint32_t id, uint32_t cursor) {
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
    if (has_prefix(kind, "user")) {
        return activity_report(q, kind, id, cursor, arg);
    }
    if (has_prefix(kind, "application") || !strcmp(kind, "member_list")) {
        return !*arg && member_report(q, kind, id, cursor);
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
