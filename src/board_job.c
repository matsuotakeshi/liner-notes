#define _POSIX_C_SOURCE 200809L
#include "board_worker.h"
#include "board_dispatch.h"
#include "board_access.h"
#include "board_request.h"
#include "board_store.h"
#include "catalog.h"
#include "members.h"
#include "moderation.h"
#include "vault_worker.h"
#include <openssl/crypto.h>
#include <stdio.h>
#include <string.h>

static void discard_failed_body(BoardResult *r, uint32_t board) {
    unsigned long session = r->session;
    int slot = r->slot;
    memset(r, 0, sizeof(*r));
    r->session = session;
    r->slot = slot;
    r->board = board;
    board_fail(r, "ERR storage unavailable\r\n");
}

static void record_job_access(const BoardRequest *q, BoardResult *r) {
    if (r->service_action == '6') {
        r->feedback.article_access = 'R';
        r->feedback.article_access_id = q->number;
    }
    if (r->feedback.article_access_id &&
        !board_access_record(r->feedback.article_access, r->feedback.article_access_id, q->user)) {
        /* A post is already durable. A read must not disclose unaudited content. */
        if (r->feedback.article_access == 'P') {
            r->feedback.audit_failed = 1;
            snprintf(r->text, sizeof(r->text), "POST SAVED LOG FAILED %u\r\n", r->selected);
        } else {
            r->service_action = 0;
            r->selected = 0;
            memset(&r->content, 0, sizeof(r->content));
            memset(&r->page, 0, sizeof(r->page));
            OPENSSL_cleanse(r->draft_body, sizeof(r->draft_body));
            board_fail(r, "ERR board access storage\r\n");
        }
    }
    if (board_access_take_refresh()) {
        r->access_refresh = 1;
    }
}

static void complete_job_identity(const BoardRequest *q, BoardResult *r) {
    uint32_t who = r->auth > 0 ? (uint32_t)r->auth : q->user;
    r->member_level = members_level(who);
    if (r->preferences && q->op != BOARD_PREFERENCES) {
        members_ui_preferences(who, &r->editor_preference, &r->columns, &r->rows, &r->ui_aux);
    }
    uint32_t board = q->role_board;
    if (!board) {
        board = r->board ? r->board : q->board;
    }
    r->sigop = catalog_sigop(board, who);
    if (r->account_user2) {
        vault_worker_account(r->account_user2, r->account_epoch2);
    }
    if (r->account_user) {
        vault_worker_account(r->account_user, r->account_epoch);
    }
    vault_worker_health(!members_broken() && !moderation_broken());
}

/* The worker owns the running slot until it publishes the result under the lock. */
void board_process_job(BoardRequest *q, BoardResult *r) {
    board_store_begin_job();
    board_dispatch_request(q, r);
    /* Mail reports body failures on this job and never writes the article
     * store's private failure flag. Neither path may publish partial data. */
    if (board_store_read_failed() || r->mail_outcome == MAIL_CORE_BODY_STORAGE) {
        discard_failed_body(r, q->board);
    }
    r->ssh_auth_request = q->ssh_auth_request;
    r->zcontrol = q->zcontrol;
    record_job_access(q, r);
    complete_job_identity(q, r);
    OPENSSL_cleanse(q->password, sizeof(q->password));
    OPENSSL_cleanse(q->new_password, sizeof(q->new_password));
}
