/* Fix the Web VIEW -> worker contract independently of storage and rendering. */
#include "session_web_request.h"
#include "app_limits.h"
#include "mail_query.h"
#include "vault_commands.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *name;
    uint32_t id;
    uint32_t cursor;
    const char *arg;
    char op;
    int action;
} ViewCase;

static void accepted_views(OperationRequest *q) {
    static const ViewCase cases[] = {
        {"application", MEMBER_MAX, 0, "", '}', 'A'},
        {"applications", 0, MEMBER_MAX, "", '%', 'P'},
        {"article_audit", 0, 3, "Name", 'A', 0},
        {"article_child", 2, 0, "", 'C', 0},
        {"article_draft", 0, 0, "", 'o', 0},
        {"article_new", 0, 0, "", 'n', 0},
        {"article_next", 2, 0, "", 'N', 0},
        {"article_parent", 2, 0, "", 'U', 0},
        {"article_prev", 2, 0, "", 'B', 0},
        {"article_scan", 0, 0, "ASC ALL * topic", 'Z', 4},
        {"article_unread", CATALOG_MAX, 3, "", 'v', 0},
        {"board_news", 1, 0, "2024-02-29", 'Z', 11},
        {"boards", 0, 0, "", 'b', 0},
        {"chat_online", 0, 0, "", '&', 'O'},
        {"chat_prefs", 0, 0, "", '&', 'p'},
        {"chat_room", 0, 0, "", '&', 'W'},
        {"chat_status", 0, 0, "", '!', 'V'},
        {"conf_history", 1, 2, "", BOARD_CONFERENCE, CONFERENCE_HISTORY},
        {"conf_position", 2, 0, "", BOARD_CONFERENCE, CONFERENCE_POSITION},
        {"conf_rooms", 0, 3, "", BOARD_CONFERENCE, CONFERENCE_LIST},
        {"conf_unread", 0, 1, "", BOARD_CONFERENCE, CONFERENCE_UNREAD},
        {"connections", 0, 0, "", '!', 'L'},
        {"file_audit", 0, 2, "", 'Y', VAULT_CMD_AUDIT},
        {"file_boards", 0, 0, "", 'Y', VAULT_CMD_BOARDS},
        {"file_children", 0, 6, "docs", 'Y', VAULT_CMD_CHILDREN},
        {"file_detail", 2, 0, "", 'Y', VAULT_CMD_INFO},
        {"file_history", 0, 1, "", 'Y', VAULT_CMD_HISTORY},
        {"file_news", 0, 0, "docs|2024-02-29", 'Y', VAULT_CMD_NEWS},
        {"file_search", 0, 0, "book", 'Y', VAULT_CMD_SEARCH},
        {"file_stats", 0, 0, "", 'Y', VAULT_CMD_STATS},
        {"file_text", 2, 4, "", 'Y', VAULT_CMD_TEXT},
        {"files", 0, 0, "", 'Y', VAULT_CMD_LIST},
        {"find", 1, 0, "HERE * query", 'Z', 3},
        {"gather", 0, 3, "", '!', 'G'},
        {"mail", 0, 0, "", 'm', 'L'},
        {"mail_draft", 0, 0, "", 'm', 'O'},
        {"mail_files", 0, 0, "", 'm', 'I'},
        {"mail_inbox", 0, 0, "", 'm', 'L'},
        {"mail_news", 0, 1, "2024-02-29", 'm', 'L'},
        {"mail_next", 0, 0, "", 'm', 'N'},
        {"mail_previous", 2, 0, "", 'm', 'f'},
        {"mail_read", 3, 0, "", 'm', 'R'},
        {"mail_scan", 0, 0, "DESC", 'm', 'f'},
        {"mail_search", 0, 0, "語句", 'm', 'L'},
        {"mail_sent", 0, 0, "", 'm', 'L'},
        {"mail_unread", 0, 0, "", 'm', 'L'},
        {"mail_upload", 2, 0, "", BOARD_MAIL_TRANSFER, 'S'},
        {"member_list", 0, 1, "", 'l', 0},
        {"notes", 0, 0, "", 'O', 0},
        {"preferences", 0, 0, "", 'V', 0},
        {"profile", MEMBER_MAX, 0, "", 'Z', 7},
        {"profile_find", 0, 0, "HANDLE Name", 'Z', 10},
        {"profile_group", 100, 0, "", 'Z', 10},
        {"profile_login", 0, 0, "Name", 'Z', 7},
        {"profiles", 0, 1, "*", 'Z', 10},
        {"read", 1, 0, "", 'R', 0},
        {"readglobal", 1, 0, "", 'Z', 5},
        {"topic_history", 0, 5, "", BOARD_CONFERENCE, TOPIC_HISTORY},
        {"topic_unread", 0, 0, "", BOARD_CONFERENCE, TOPIC_UNREAD},
        {"tree", 1, 5, "", 'T', 0},
        {"upload_status", 5, 0, "", '^', 'S'},
        {"userlog", 0, 0, "ALL", '!', 'U'},
        {"userstats", 3, 0, "", '!', 'V'},
        {"usertable", 0, 4, "ALL", '!', 'u'},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        const ViewCase *v = &cases[i];
        memset(q, 0, sizeof(*q));
        assert(session_web_request(q, v->name, v->id, v->cursor, v->arg));
        assert(q->op == v->op);
        int action = q->op == BOARD_CONFERENCE ? (int)q->conference.action : q->action;
        assert(action == v->action);
        assert(!q->user && !q->user_epoch && !q->session && !q->structured);
    }
}

static void rejected_views(OperationRequest *q) {
    static const struct {
        const char *name;
        uint32_t id;
        uint32_t cursor;
        const char *arg;
    } cases[] = {
        {"unknown", 0, 0, ""},
        {"mail_", 0, 0, ""},
        {"chat_room", 0, 1, ""},
        {"article_next", 0, 0, ""},
        {"article_prev", 2, 1, ""},
        {"article_audit", 1, 0, "author"},
        {"article_audit", 0, 0, "a b"},
        {"article_scan", 0, 0, "ASC"},
        {"find", CATALOG_MAX + 1, 0, "HERE * ok"},
        {"article_scan", 0, 0, "DESCX HERE * ok"},
        {"find", 1, 1, "HERE * x\ty"},
        {"article_new", 0, 1, ""},
        {"board_news", 0, 0, "2025-02-29"},
        {"article_unread", CATALOG_MAX + 1, 0, ""},
        {"boards", 0, 0, "extra"},
        {"tree", 0, 3, ""},
        {"file_children", 0, 0, ""},
        {"file_text", 0, 1, ""},
        {"files", 0, 0, "a|b"},
        {"file_search", 0, 0, "a|b|c"},
        {"file_search", 0, 0, "|b"},
        {"file_news", 0, 0, "a|bad"},
        {"file_detail", 1, 1, ""},
        {"file_audit", 1, 0, ""},
        {"file_history", 0, 0, "extra"},
        {"file_boards", 1, 0, ""},
        {"conf_rooms", 1, 0, ""},
        {"conf_position", 1, 1, ""},
        {"conf_history", 0, 0, ""},
        {"topic_history", 1, 0, ""},
        {"conf_post", 1, 0, ""},
        {"topic_unread", 0, 0, "extra"},
        {"mail_previous", 1, 0, ""},
        {"mail_scan", 0, 1, "DESC "},
        {"mail_search", 1, 0, "test"},
        {"mail_sent", 0, 0, "extra"},
        {"mail_upload", 1, 1, ""},
        {"mail_news", 0, 0, "2023-02-29"},
        {"application", MEMBER_MAX + 1, 0, ""},
        {"applications", 0, MEMBER_MAX + 1, ""},
        {"userlog", 1, 0, "ALL"},
        {"userstats", 0, 1, ""},
        {"profiles", 0, MEMBER_MAX + 1, "*"},
        {"profile_group", 101, 0, ""},
        {"profile_group", 0, 0, ""},
        {"profile_group", 7, 0, "*"},
        {"profile_find", 0, 0, "GROUP 7"},
        {"profile_login", 0, 0, "two names"},
        {"profile_find", 0, 0, "UNKNOWN name"},
        {"profile_find", 0, 0, "location Tokyo"},
        {"profile_find", 0, 0, " LOCATION Tokyo"},
        {"profile_find", 0, 0, "LOCATION\tTokyo"},
        {"profile_find", 0, 0, "LOCATION"},
        {"profile_find", 0, 0, "HANDLE "},
        {"profile", 0, 0, ""},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        memset(q, 0, sizeof(*q));
        assert(!session_web_request(q, cases[i].name, cases[i].id, cases[i].cursor, cases[i].arg));
    }
}

/** A family prefix or a fixed view with extra operands is never sufficient. */
static void exact_names(OperationRequest *q) {
    static const char *const names[] = {
        "profile_other", "applicationx", "user",          "conf_",      "topic_",    "file_",
        "mail_inboxx",   "chat_roomx",   "article_prevx", "batch_list", "check_next"};
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++) {
        memset(q, 0, sizeof(*q));
        assert(!session_web_request(q, names[i], 0, 0, ""));
        memset(q, 0, sizeof(*q));
        assert(!session_web_request(q, names[i], 1, 0, ""));
    }
    memset(q, 0, sizeof(*q));
    assert(!session_web_request(q, "profile_unknown", 0, 0, "*"));
    memset(q, 0, sizeof(*q));
    assert(!session_web_request(q, "mail_draft", 1, 0, ""));
    memset(q, 0, sizeof(*q));
    assert(!session_web_request(q, "article_child", 1, 0, "extra"));
    memset(q, 0, sizeof(*q));
    assert(!session_web_request(q, "chat_room", 1, 0, ""));
}

static void fields(OperationRequest *q) {
    memset(q, 0, sizeof(*q));
    assert(session_web_request(q, "article_scan", 2, 0, "DESC SUBTREE Name Mixed Case"));
    assert(q->board == 2 && q->scope == 2 && q->descending && q->cursor == UINT32_MAX);
    assert(!strcmp(q->title, "Mixed Case") && !strcmp(q->username, "Name"));
    memset(q, 0, sizeof(*q));
    assert(session_web_request(q, "article_audit", 7, 4, ""));
    assert(q->audit_article == 7 && q->number == 4);
    memset(q, 0, sizeof(*q));
    assert(session_web_request(q, "mail_previous", 3, 0, ""));
    assert(q->cursor == 2 && q->descending);
    memset(q, 0, sizeof(*q));
    assert(session_web_request(q, "mail_scan", 0, 5, "ASC"));
    assert(q->cursor == 5 && !q->descending);
    memset(q, 0, sizeof(*q));
    assert(session_web_request(q, "mail_sent", 2, 8, ""));
    assert(q->number == MAIL_LIST_SENT && q->cursor == 8);
    memset(q, 0, sizeof(*q));
    assert(session_web_request(q, "profile_group", 100, 0, ""));
    assert(q->number == 100 && q->scope == 100 && q->cursor == 1 && !strcmp(q->title, "*"));
    memset(q, 0, sizeof(*q));
    assert(session_web_request(q, "profile_group", 1, 8, ""));
    assert(q->number == 1 && q->scope == 100 && q->cursor == 8 && !strcmp(q->title, "*"));
    memset(q, 0, sizeof(*q));
    assert(session_web_request(q, "profile_find", 0, 3, "HANDLE A B"));
    assert(q->scope == 1 && q->cursor == 3 && !strcmp(q->title, "A B"));
    memset(q, 0, sizeof(*q));
    assert(session_web_request(q, "profile_find", 0, 0, "LOCATION  Mixed "));
    assert(q->scope == 3 && q->cursor == 1 && !strcmp(q->title, " Mixed "));
    memset(q, 0, sizeof(*q));
    assert(session_web_request(q, "files", 4, 0, "docs"));
    assert(q->action == VAULT_CMD_IN && q->number == 1 && !strcmp(q->title, "docs"));
    memset(q, 0, sizeof(*q));
    assert(session_web_request(q, "file_search", 0, 0, "docs|Name"));
    assert(!strcmp(q->body, "docs|Name") && q->number == 1);
    memset(q, 0, sizeof(*q));
    assert(session_web_request(q, "file_text", 4, 72, ""));
    assert(q->number == 4 && !strcmp(q->body, "72"));
    memset(q, 0, sizeof(*q));
    assert(session_web_request(q, "file_history", 0, 17, ""));
    assert(!strcmp(q->title, "17"));
    memset(q, 0, sizeof(*q));
    assert(session_web_request(q, "conf_unread", 4, 7, ""));
    assert(q->conference.room == 4 && q->conference.cursor == 7 && !q->cursor);
    memset(q, 0, sizeof(*q));
    assert(session_web_request(q, "userlog", 0, 7, "ALL"));
    assert(q->notes_unread && q->cursor == 7);
}

static void lengths(OperationRequest *q) {
    char filter[52];
    memset(filter, 'p', 49);
    strcpy(filter + 49, "|x");
    memset(q, 0, sizeof(*q));
    assert(!session_web_request(q, "file_search", 0, 0, filter));
    memset(q, 0, sizeof(*q));
    assert(session_web_request(q, "file_search", 0, 0, filter + 1));
    assert(!strcmp(q->body, filter + 1));
    memset(q, 0, sizeof(*q));
    assert(!session_web_request(q, "file_children", 0, 0, "a|b"));
    memset(q, 0, sizeof(*q));
    assert(!session_web_request(q, "file_children", 1, 8, "docs"));
    memset(q, 0, sizeof(*q));
    assert(session_web_request(q, "file_children", 0, 8, "docs"));
    assert(q->number == 8 && !q->cursor && !*q->title && !strcmp(q->body, "docs"));
    memset(q, 0, sizeof(*q));
    assert(!session_web_request(q, "file_search", 0, 0, "bad\tname|query"));
    memset(q, 0, sizeof(*q));
    assert(!session_web_request(q, "find", 1, 0, "ALL bad\tname query"));

    static const struct {
        const char *name;
        size_t limit;
    } cases[] = {{"profile_login", 32}, {"file_children", 48}, {"files", 48},
                 {"article_audit", 32}, {"mail_search", 80},   {"file_search", 80},
                 {"profiles", 80}};
    char arg[BOARD_TITLE + 2];
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        memset(arg, 'x', sizeof(arg));
        arg[cases[i].limit + 1] = 0;
        memset(q, 0, sizeof(*q));
        assert(!session_web_request(q, cases[i].name, 0, 0, arg));
        arg[cases[i].limit] = 0;
        memset(q, 0, sizeof(*q));
        assert(session_web_request(q, cases[i].name, 0, 0, arg));
        arg[cases[i].limit - 1] = '\t';
        memset(q, 0, sizeof(*q));
        assert(!session_web_request(q, cases[i].name, 0, 0, arg));
        arg[cases[i].limit - 1] = 'x';
        arg[0] = 127;
        memset(q, 0, sizeof(*q));
        assert(!session_web_request(q, cases[i].name, 0, 0, arg));
    }
}

void web_request_test(void) {
    OperationRequest *q = calloc(1, sizeof(*q));
    if (!q) {
        abort();
    }
    accepted_views(q);
    rejected_views(q);
    exact_names(q);
    fields(q);
    lengths(q);
    free(q);
}
