#define _POSIX_C_SOURCE 200809L
#include "session_web_response.h"
#include "session_web_request.h"
#include "session_web_frame.h"
#include "session_internal.h"
#include "app_limits.h"
#include "mail_query.h"
#include "session_check_request.h"
#include <stdlib.h>
#include <string.h>

static void reply(Session *s, const char *nonce, const char *text, SessionResultView view) {
    session_web_view_reply(s, nonce, text, view, NULL);
}

static SessionOperationStatus submit_view(Session *s, OperationRequest *q) {
    int structured = s->core.structured;
    if (!q->board) {
        q->board = s->core.board;
    }
    s->core.structured = 1;
    SessionOperationStatus status = session_submit(s, q);
    s->core.structured = structured;
    return status;
}

static SessionOperationStatus submit_check_page(Session *s, OperationRequest *q,
                                                CheckTraversal *check) {
    session_check_page_request(q, check);
    q->board = check->board;
    SessionOperationStatus status = submit_view(s, q);
    check->pending = status == SESSION_OPERATION_ACCEPTED;
    return status;
}

/* Return NULL only when the worker accepted the request. A rejected start
 * must leave the caller's current traversal intact. */
static const char *submit_check(Session *s, OperationRequest *q, const WebViewFrame *frame,
                                uint32_t board) {
    const char *syntax = "ERR connector check syntax\r\n";
    CheckTraversal *check = &s->connection.connector_check;
    SessionOperationStatus status;
    if (!strcmp(frame->kind, "check_start")) {
        CheckTraversal next = {0};
        if (board > CATALOG_MAX || !session_impl_safe_text(frame->argument) ||
            !session_check_start_request(q, &next, frame->argument,
                                         board ? board : s->core.board)) {
            return syntax;
        }
        status = submit_view(s, q);
        if (status == SESSION_OPERATION_ACCEPTED) {
            *check = next;
            s->connection.connector_check_user = s->core.user;
            s->connection.connector_check_epoch = s->core.user_epoch;
        }
    } else if (board || *frame->argument) {
        return syntax;
    } else if (!strcmp(frame->kind, "check_next")) {
        if (!check->active || check->finished) {
            return "ERR no further CHECK page\r\n";
        }
        status = submit_check_page(s, q, check);
    } else if (!strcmp(frame->kind, "check_done")) {
        if (!session_check_commit_request(q, check)) {
            return "ERR finish CHECK NEXT first\r\n";
        }
        status = submit_view(s, q);
        check->committing = status == SESSION_OPERATION_ACCEPTED;
    } else {
        return syntax;
    }
    return status == SESSION_OPERATION_ACCEPTED ? NULL : "ERR board busy\r\n";
}

static void web_check(Session *s, OperationRequest *q, const WebViewFrame *frame, uint32_t board) {
    CheckTraversal *check = &s->connection.connector_check;
    if (s->connection.connector_check_user != s->core.user ||
        s->connection.connector_check_epoch != s->core.user_epoch) {
        check_traversal_reset(check);
    }
    const char *error;
    if (!s->core.user) {
        error = "ERR login required\r\n";
    } else if (!board && !*frame->argument && !strcmp(frame->kind, "check_cancel")) {
        check_traversal_reset(check);
        session_web_view_reply(s, frame->nonce, "CHECK CANCELLED\r\n", (SessionResultView){0},
                               check);
        return;
    } else {
        error = submit_check(s, q, frame, board);
    }
    if (error) {
        session_web_view_reply(s, frame->nonce, error,
                               (SessionResultView){.status = SESSION_RESULT_FAILED}, check);
        return;
    }
    memcpy(s->connection.connector_view_nonce, frame->nonce, sizeof(frame->nonce));
    s->connection.connector_check_request = 1;
}

int session_impl_web_idle(Session *s, int editing, int chatting) {
    SessionRtbbsState *ui = rtbbs(s);
    return !ui->presentation.ui.enabled && !session_secret(s) && !!ui->editor.editing == editing &&
           !ui->auth.application.step && !ui->presentation.classic_input &&
           !ui->presentation.ui.input && !ui->mail_state.mail_input &&
           !ui->mail_state.mail.delete_id && !ui->conversation.memo_input &&
           !ui->conversation.talk_select && !!ui->conversation.chatting == chatting &&
           (chatting || !ui->conversation.outside_talk) && !ui->conversation.gather.mode &&
           !session_binary_output(s) && !s->connection.connector_literal &&
           !s->connection.connector_block.data;
}

/** Return syntax and board errors for delivery after the request is freed.
 * CHECK and submission replies still run while the request is borrowed. */
static const char *dispatch_view(Session *s, OperationRequest *q, const WebViewFrame *frame,
                                 unsigned long id, unsigned long cursor, int chat_view) {
    if (id <= CONTENT_ID_MAX && !cursor && !strncmp(frame->kind, "check_", 6)) {
        web_check(s, q, frame, (uint32_t)id);
        return NULL;
    }
    if (id > CONTENT_ID_MAX || cursor > CONTENT_ID_MAX ||
        !session_web_request(q, frame->kind, (uint32_t)id, (uint32_t)cursor, frame->argument)) {
        return "ERR connector view syntax\r\n";
    }
    if (!s->core.board_enabled && q->op != 'm' && q->op != BOARD_MAIL_TRANSFER && q->op != '%' &&
        q->op != 'l' && q->op != '!' && q->op != '&' && q->op != BOARD_CONFERENCE) {
        return "ERR no board\r\n";
    }
    SessionOperationStatus status = submit_view(s, q);
    if (status == SESSION_OPERATION_ACCEPTED) {
        memcpy(s->connection.connector_view_nonce, frame->nonce, sizeof(frame->nonce));
        s->connection.connector_chat_view = chat_view;
    } else {
        reply(s, frame->nonce,
              status == SESSION_OPERATION_LOGIN_REQUIRED ? "ERR login required\r\n"
                                                         : "ERR board busy\r\n",
              (SessionResultView){.status = SESSION_RESULT_FAILED});
    }
    return NULL;
}

void session_impl_web_view(Session *s, const char *payload) {
    WebViewFrame frame;
    if (!session_web_view_frame(&frame, payload)) {
        return;
    }
    SessionResultView empty = {.status = SESSION_RESULT_FAILED};
    int chat_view = !strncmp(frame.kind, "chat_", 5);
    int draft_upload = !strcmp(frame.kind, "mail_upload") && rtbbs_const(s)->editor.editing;
    if (!session_impl_web_idle(s, draft_upload,
                               chat_view && rtbbs_const(s)->conversation.chatting)) {
        reply(s, frame.nonce, "ERR connector busy\r\n", empty);
        return;
    }
    unsigned long id = strtoul(frame.number, NULL, 10);
    unsigned long cursor = strtoul(frame.start, NULL, 10);
    if (!strcmp(frame.kind, "batch_list") && !id && !cursor && !*frame.argument) {
        if (!s->core.user) {
            reply(s, frame.nonce, "ERR login required\r\n", empty);
        } else if (!board_feature_enabled("vault")) {
            reply(s, frame.nonce, "ERR feature disabled\r\n", empty);
        } else {
            session_web_batch_report(s, frame.nonce);
        }
        return;
    }
    OperationRequest *q = calloc(1, sizeof(*q));
    if (!q) {
        reply(s, frame.nonce, "ERR board busy\r\n", empty);
        return;
    }
    const char *error = dispatch_view(s, q, &frame, id, cursor, chat_view);
    free(q);
    if (error) {
        reply(s, frame.nonce, error, empty);
    }
}

/** A successful CHECK start produces a second request, not a reply yet.
 * Keep the nonce until that page arrives. A missing page leaves the cursor
 * unchanged so the client can retry it. */
static int check_view_complete(Session *s, const char *nonce, const OperationResult *r,
                               SessionResultView view) {
    CheckTraversal *check = &s->connection.connector_check;
    const char *text = r->text;
    if (view.status == SESSION_RESULT_OK && r->service_action == 'n') {
        check_traversal_begin(check, r->service_number, r->since, r->until);
        OperationRequest *q = calloc(1, sizeof(*q));
        SessionOperationStatus status =
            q ? submit_check_page(s, q, check) : SESSION_OPERATION_UNAVAILABLE;
        free(q);
        if (status == SESSION_OPERATION_ACCEPTED) {
            return 0;
        }
        text = "ERR board busy\r\n";
    } else if (check->committing) {
        check_traversal_committed(check, r->feedback.checkpoint_saved);
    } else if (check->pending) {
        if (r->feedback.page_found) {
            check_traversal_page(check, 1, r->feedback.page_next);
        } else {
            check->pending = 0;
        }
    }
    session_web_view_reply(s, nonce, text, view, check);
    return 1;
}

static void content_view_result(Session *s, const char *nonce, const OperationResult *r,
                                SessionResultView view) {
    if (view.status == SESSION_RESULT_OK &&
        (r->draft_loaded || (r->mail_action == 'O' && r->mail_to))) {
        if (r->draft_loaded) {
            session_impl_load_article_draft(s, r);
        } else {
            rtbbs(s)->mail_state.mail_mode = 1;
            session_impl_load_mail_draft(s, r);
        }
        session_web_draft_report(s, nonce, r);
        return;
    }
    if (view.status == SESSION_RESULT_OK && (r->mail_action == 'L' || r->mail_action == 'R')) {
        rtbbs(s)->mail_state.mail_mode = 1;
        if (r->mail_action == 'L') {
            mail_navigation_filter(&rtbbs(s)->mail_state.mail, MAIL_LIST_ALL, NULL, r->mail_next);
        }
    }
    const char *text = r->page.kind == OPERATION_PAGE_CONFERENCE
                           ? session_impl_conference_error(r->page.data.conference.status)
                           : r->text;
    reply(s, nonce, text, view);
}

int session_impl_web_view_result(Session *s, const OperationResult *r, SessionResultView view) {
    char *nonce = s->connection.connector_view_nonce;
    if (!*nonce) {
        return 0;
    }
    int chat = s->connection.connector_chat_view;
    s->connection.connector_chat_view = 0;
    if (chat && view.status == SESSION_RESULT_OK &&
        (r->chat_action == 'O' || r->chat_action == 'W' || r->chat_action == 'p')) {
        session_web_chat_report(s, nonce, r, r->chat_action == 'p');
    } else if (s->connection.connector_check_request) {
        if (!check_view_complete(s, nonce, r, view)) {
            return 1;
        }
        s->connection.connector_check_request = 0;
    } else {
        content_view_result(s, nonce, r, view);
    }
    nonce[0] = 0;
    return 1;
}
