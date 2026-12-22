#define _POSIX_C_SOURCE 200809L
#include "session_web_response.h"
#include "session_web_request.h"
#include "session_internal.h"
#include "app_limits.h"
#include "mail_query.h"
#include "vault_commands.h"
#include "traversal_protocol.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void reply(Session *s, const char *nonce, const char *text, SessionResultView view) {
    session_web_view_reply(s, nonce, text, view, NULL);
}

static SessionOperationStatus submit_view(Session *s, OperationRequest *q) {
    int structured = s->core.structured;
    if (!q->board)
        q->board = s->core.board;
    s->core.structured = 1;
    SessionOperationStatus status = session_submit(s, q);
    s->core.structured = structured;
    return status;
}

static SessionOperationStatus submit_check_page(Session *s, OperationRequest *q,
                                                CheckTraversal *check) {
    q->since = check->since;
    q->until = check->until;
    q->cursor = check->cursor;
    q->board = check->board;
    if (check->active == 1) {
        q->op = 'Z';
        q->action = EXTRA_NEWS;
        q->scope = check->scope;
        strcpy(q->title, "CHECK");
    } else if (check->active == 2) {
        q->op = 'm';
        q->action = 'L';
        q->number = MAIL_LIST_NEWS;
        strcpy(q->title, "CHECK");
    } else {
        q->op = 'Y';
        q->action = VAULT_CMD_NEWS;
        q->number = check->cursor;
        snprintf(q->body, sizeof(q->body), "%s%s@%llu:%llu", check->key, *check->key ? "|" : "",
                 (unsigned long long)check->since, (unsigned long long)check->until);
    }
    SessionOperationStatus status = submit_view(s, q);
    check->pending = status == SESSION_OPERATION_ACCEPTED;
    return status;
}

static void web_check(Session *s, const char *nonce, const char *kind, uint32_t board,
                      const char *arg, OperationRequest *q) {
    CheckTraversal *check = &s->connection.connector_check;
    const char *error = "ERR connector check syntax\r\n";
    SessionOperationStatus status = SESSION_OPERATION_UNAVAILABLE;
    if (s->connection.connector_check_user != s->core.user ||
        s->connection.connector_check_epoch != s->core.user_epoch)
        check_traversal_reset(check);
    if (!s->core.user)
        error = "ERR login required\r\n";
    else if (!strcmp(kind, "check_start") && board <= CATALOG_MAX && session_impl_safe_text(arg)) {
        CheckTraversal next = {0};
        q->op = '}';
        q->action = 'N';
        q->number = check_traversal_select(&next, arg, board ? board : s->core.board);
        if (q->number < 3) {
            strcpy(q->title, next.key);
            status = submit_view(s, q);
            if (status == SESSION_OPERATION_ACCEPTED) {
                *check = next;
                s->connection.connector_check_user = s->core.user;
                s->connection.connector_check_epoch = s->core.user_epoch;
            }
            error = NULL;
        }
    } else if (!board && !*arg) {
        if (!strcmp(kind, "check_cancel")) {
            check_traversal_reset(check);
            session_web_view_reply(s, nonce, "CHECK CANCELLED\r\n", (SessionResultView){0}, check);
            return;
        }
        if (!strcmp(kind, "check_next")) {
            if (!check->active || check->finished)
                error = "ERR no further CHECK page\r\n";
            else {
                status = submit_check_page(s, q, check);
                error = NULL;
            }
        } else if (!strcmp(kind, "check_done")) {
            CheckCommit commit;
            if (!check_traversal_commit(check, &commit))
                error = "ERR finish CHECK NEXT first\r\n";
            else {
                q->op = '}';
                q->action = 'n';
                q->number = commit.kind;
                q->until = commit.until;
                strcpy(q->title, commit.key);
                status = submit_view(s, q);
                check->committing = status == SESSION_OPERATION_ACCEPTED;
                error = NULL;
            }
        }
    }
    if (status == SESSION_OPERATION_ACCEPTED) {
        memcpy(s->connection.connector_view_nonce, nonce, 33);
        s->connection.connector_check_request = 1;
    } else {
        session_web_view_reply(s, nonce, error ? error : "ERR board busy\r\n",
                               (SessionResultView){.status = SESSION_RESULT_FAILED}, check);
    }
}

int session_impl_web_idle(Session *s, int editing, int chatting) {
    SessionRtbbsState *ui = rtbbs(s);
    return !ui->presentation.ui.enabled && !session_secret(s) && !!ui->editor.editing == editing &&
           !ui->auth.application.step && !ui->presentation.classic_input &&
           !ui->presentation.ui.input && !ui->mail_state.mail_input &&
           !ui->mail_state.mail.delete_id && !ui->conversation.memo_input &&
           !ui->conversation.talk_select && !!ui->conversation.chatting == chatting &&
           (chatting || !ui->conversation.outside_talk) && !ui->conversation.gather.mode &&
           !s->connection.binary && !s->connection.zmodem && !s->connection.door &&
           !s->connection.connector_literal && !s->connection.connector_block.data;
}

void session_impl_web_view(Session *s, const char *payload) {
    char nonce[33], kind[16], number[11], start[11];
    int used = 0;
    if (sscanf(payload, "%32[0-9a-f] %15[a-z_] %10[0-9] %10[0-9]%n", nonce, kind, number, start,
               &used) != 4 ||
        strlen(nonce) != 32 || !used || (payload[used] && payload[used] != ' '))
        return;
    SessionResultView empty = {.status = SESSION_RESULT_FAILED};
    int chat_view = !strncmp(kind, "chat_", 5);
    int draft_upload = !strcmp(kind, "mail_upload") && rtbbs_const(s)->editor.editing;
    if (!session_impl_web_idle(s, draft_upload,
                               chat_view && rtbbs_const(s)->conversation.chatting)) {
        reply(s, nonce, "ERR connector busy\r\n", empty);
        return;
    }
    const char *path = payload + used + (payload[used] != 0);
    unsigned long id = strtoul(number, NULL, 10), cursor = strtoul(start, NULL, 10);
    if (!strcmp(kind, "batch_list") && !id && !cursor && !*path) {
        if (!s->core.user)
            reply(s, nonce, "ERR login required\r\n", empty);
        else if (!board_feature_enabled("vault"))
            reply(s, nonce, "ERR feature disabled\r\n", empty);
        else
            session_web_batch_report(s, nonce);
        return;
    }
    OperationRequest *q = calloc(1, sizeof(*q));
    if (!q) {
        reply(s, nonce, "ERR board busy\r\n", empty);
        return;
    }
    if (id <= CONTENT_ID_MAX && !cursor && !strncmp(kind, "check_", 6)) {
        web_check(s, nonce, kind, (uint32_t)id, path, q);
        free(q);
        return;
    }
    if (id > CONTENT_ID_MAX || cursor > CONTENT_ID_MAX ||
        !session_web_request(q, kind, (uint32_t)id, (uint32_t)cursor, path)) {
        free(q);
        reply(s, nonce, "ERR connector view syntax\r\n", empty);
        return;
    }
    if (!s->core.board_enabled && q->op != 'm' && q->op != BOARD_MAIL_TRANSFER && q->op != '%' &&
        q->op != 'l' && q->op != '!' && q->op != '&' && q->op != BOARD_CONFERENCE) {
        free(q);
        reply(s, nonce, "ERR no board\r\n", empty);
        return;
    }
    SessionOperationStatus status = submit_view(s, q);
    if (status == SESSION_OPERATION_ACCEPTED) {
        memcpy(s->connection.connector_view_nonce, nonce, sizeof(nonce));
        s->connection.connector_chat_view = chat_view;
    } else
        reply(s, nonce,
              status == SESSION_OPERATION_LOGIN_REQUIRED ? "ERR login required\r\n"
                                                         : "ERR board busy\r\n",
              empty);
    free(q);
}

int session_impl_web_view_result(Session *s, const OperationResult *r, SessionResultView view) {
    char *nonce = s->connection.connector_view_nonce;
    if (!*nonce)
        return 0;
    if (s->connection.connector_chat_view) {
        s->connection.connector_chat_view = 0;
        if (view.status == SESSION_RESULT_OK &&
            (r->chat_action == 'O' || r->chat_action == 'W' || r->chat_action == 'p')) {
            session_web_chat_report(s, nonce, r, r->chat_action == 'p');
            nonce[0] = 0;
            return 1;
        }
    }
    if (s->connection.connector_check_request) {
        CheckTraversal *check = &s->connection.connector_check;
        const char *text = r->text;
        if (view.status == SESSION_RESULT_OK && r->service_action == 'n') {
            check_traversal_begin(check, r->service_number, r->since, r->until);
            OperationRequest *q = calloc(1, sizeof(*q));
            SessionOperationStatus status =
                q ? submit_check_page(s, q, check) : SESSION_OPERATION_UNAVAILABLE;
            free(q);
            if (status == SESSION_OPERATION_ACCEPTED)
                return 1;
            text = "ERR board busy\r\n";
        } else if (check->committing)
            check_traversal_committed(check, r->feedback.checkpoint_saved);
        else if (check->pending) {
            if (r->feedback.page_found)
                check_traversal_page(check, 1, r->feedback.page_next);
            else
                check->pending = 0;
        }
        session_web_view_reply(s, nonce, text, view, check);
        s->connection.connector_check_request = 0;
        nonce[0] = 0;
        return 1;
    }
    if (view.status == SESSION_RESULT_OK &&
        (r->draft_loaded || (r->mail_action == 'O' && r->mail_to))) {
        if (r->draft_loaded)
            session_impl_load_article_draft(s, r);
        else {
            rtbbs(s)->mail_state.mail_mode = 1;
            session_impl_load_mail_draft(s, r);
        }
        session_web_draft_report(s, nonce, r);
        nonce[0] = 0;
        return 1;
    }
    if (view.status == SESSION_RESULT_OK && (r->mail_action == 'L' || r->mail_action == 'R')) {
        rtbbs(s)->mail_state.mail_mode = 1;
        if (r->mail_action == 'L')
            mail_navigation_filter(&rtbbs(s)->mail_state.mail, MAIL_LIST_ALL, NULL, r->mail_next);
    }
    const char *text = r->page.kind == OPERATION_PAGE_CONFERENCE
                           ? session_impl_conference_error(r->page.data.conference.status)
                           : r->text;
    reply(s, nonce, text, view);
    nonce[0] = 0;
    return 1;
}
