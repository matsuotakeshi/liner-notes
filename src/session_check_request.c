#include "session_check_request.h"
#include "mail_query.h"
#include "traversal_protocol.h"
#include "vault_commands.h"
#include "session_vault_request.h"
#include <stdio.h>
#include <string.h>

int session_check_start_request(OperationRequest *request, CheckTraversal *check, const char *kind,
                                uint32_t board) {
    unsigned number = check_traversal_select(check, kind, board);
    if (number >= CHECK_TARGET_INVALID) {
        return 0;
    }
    request->op = '}';
    request->action = 'N';
    request->number = number;
    strcpy(request->title, check->key);
    return 1;
}

void session_check_page_request(OperationRequest *request, const CheckTraversal *check) {
    request->since = check->since;
    request->until = check->until;
    request->cursor = check->cursor;
    unsigned kind = check_traversal_kind(check);
    if (kind == CHECK_TARGET_ARTICLES) {
        request->op = 'Z';
        request->action = EXTRA_NEWS;
        request->scope = check->scope;
        strcpy(request->title, "CHECK");
    } else if (kind == CHECK_TARGET_MAIL) {
        request->op = 'm';
        request->action = 'L';
        request->number = MAIL_LIST_NEWS;
        strcpy(request->title, "CHECK");
    } else {
        request->op = 'Y';
        request->action = VAULT_CMD_NEWS;
        request->number = check->cursor;
        char window[SESSION_VAULT_WINDOW_BYTES];
        session_vault_news_window(window, check->since, check->until);
        snprintf(request->body, sizeof(request->body), "%s%s%s", check->key, *check->key ? "|" : "",
                 window);
    }
}

int session_check_commit_request(OperationRequest *request, const CheckTraversal *check) {
    CheckCommit commit;
    if (!check_traversal_commit(check, &commit)) {
        return 0;
    }
    request->op = '}';
    request->action = 'n';
    request->number = commit.kind;
    request->until = commit.until;
    strcpy(request->title, commit.key);
    return 1;
}
