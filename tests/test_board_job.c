/* Exercise the worker between dispatch and publication, including failed reads. */
#include "board_worker.h"
#include "board_dispatch.h"
#include "board_access.h"
#include "board_request.h"
#include "board_store.h"
#include "catalog.h"
#include "members.h"
#include "moderation.h"
#include "vault_worker.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* Avoid placing request and result buffers on small worker stacks. */
static BoardRequest request;
static BoardResult result;
static BoardResult dispatched;
static int phase;
static int read_failed;
static int log_ok;
static int refresh;
static int access_calls;
static char access_kind;
static uint32_t access_id;
static uint32_t role_board;
static uint32_t role_user;
static int preference_calls;
static int accounts;
static int healthy;

void board_store_begin_job(void) {
    assert(phase == 0);
    phase = 1;
}

void board_dispatch_request(const BoardRequest *q, BoardResult *r) {
    assert(phase == 1 && q == &request && r == &result);
    assert(q->password[0] && q->new_password[0]);
    phase = 2;
    *r = dispatched;
    r->session = q->session;
    r->slot = q->slot;
}

int board_store_read_failed(void) {
    assert(phase == 2);
    return read_failed;
}

void board_fail(BoardResult *r, const char *message) {
    r->feedback.failed = 1;
    snprintf(r->text, sizeof(r->text), "%s", message);
}

int board_access_record(char kind, uint32_t article, uint32_t user) {
    assert(phase == 2 && user == request.user);
    access_calls++;
    access_kind = kind;
    access_id = article;
    return log_ok;
}

int board_access_take_refresh(void) {
    int pending = refresh;
    refresh = 0;
    return pending;
}

int members_level(uint32_t user) {
    return (int)user + 10;
}

void members_ui_preferences(uint32_t user, int *editor, unsigned *columns, unsigned *rows,
                            unsigned *aux) {
    assert(user == 17);
    preference_calls++;
    *editor = 1;
    *columns = 80;
    *rows = 24;
    *aux = 3;
}

int catalog_sigop(uint32_t board, uint32_t user) {
    role_board = board;
    role_user = user;
    return board == 7;
}

void vault_worker_account(uint32_t user, uint32_t epoch) {
    assert(accounts == 0 || accounts == 1);
    assert(user == (accounts ? 11U : 12U));
    assert(epoch == (accounts ? 21U : 22U));
    accounts++;
}

int members_broken(void) {
    return 0;
}

int moderation_broken(void) {
    return read_failed;
}

void vault_worker_health(int value) {
    assert(phase == 2);
    phase = 3;
    healthy = value;
}

static void prepare(void) {
    memset(&request, 0, sizeof(request));
    memset(&dispatched, 0, sizeof(dispatched));
    request.session = 456;
    request.slot = 8;
    request.user = 11;
    request.board = 3;
    request.number = 29;
    request.ssh_auth_request = 1;
    request.zcontrol = 2;
    dispatched.board = 4;
    dispatched.content.kind = 1;
    dispatched.content.id = 31;
    dispatched.selected = 31;
    dispatched.page.kind = OPERATION_PAGE_ARTICLES;
    strcpy(dispatched.draft_body, "private text");
    strcpy(dispatched.text, "unrelated display");
    phase = 0;
    read_failed = 0;
    log_ok = 1;
    refresh = 0;
    access_calls = 0;
    preference_calls = 0;
    accounts = 0;
}

static void process(void) {
    memset(request.password, 1, sizeof(request.password));
    memset(request.new_password, 2, sizeof(request.new_password));
    board_process_job(&request, &result);
    assert(phase == 3 && result.slot == 8 && result.session == 456);
    assert(result.ssh_auth_request == 1 && result.zcontrol == 2);
    for (size_t i = 0; i < sizeof(request.password); i++) {
        assert(!request.password[i]);
    }
    for (size_t i = 0; i < sizeof(request.new_password); i++) {
        assert(!request.new_password[i]);
    }
}

static void failed_bodies(void) {
    for (int mail = 0; mail <= 1; mail++) {
        prepare();
        if (mail) {
            dispatched.mail_outcome = MAIL_CORE_BODY_STORAGE;
        } else {
            read_failed = 1;
        }
        dispatched.service_action = '6';
        dispatched.auth = 17;
        dispatched.account_user = 11;
        process();
        assert(!access_calls && !accounts && healthy == mail);
        assert(result.feedback.failed && !result.auth && result.board == 3);
        assert(!result.service_action && !result.selected && !result.content.id);
        assert(!result.draft_body[0] && result.page.kind == OPERATION_PAGE_NONE);
        assert(!strcmp(result.text, "ERR storage unavailable\r\n"));
        assert(role_user == 11 && role_board == 3);
    }
}

static void access_outcomes(void) {
    prepare();
    dispatched.service_action = '6';
    log_ok = 0;
    refresh = 1;
    process();
    assert(access_calls == 1 && access_kind == 'R' && access_id == 29);
    assert(result.access_refresh && result.feedback.failed && !result.service_action);
    assert(!result.selected && !result.content.id && !result.draft_body[0]);
    assert(result.page.kind == OPERATION_PAGE_NONE);
    assert(!strcmp(result.text, "ERR board access storage\r\n"));

    dispatched.service_action = 0;
    dispatched.feedback.article_access = 'P';
    dispatched.feedback.article_access_id = 31;
    phase = 0;
    process();
    assert(access_calls == 2 && access_kind == 'P' && access_id == 31);
    assert(!result.access_refresh && result.feedback.audit_failed && !result.feedback.failed);
    assert(result.selected == 31 && !strcmp(result.text, "POST SAVED LOG FAILED 31\r\n"));

    prepare();
    strcpy(dispatched.text, "SAVED 31\r\n");
    process();
    assert(!access_calls && !result.feedback.failed);
}

static void identity_and_preferences(void) {
    prepare();
    request.role_board = 7;
    dispatched.auth = 17;
    dispatched.preferences = 1;
    dispatched.account_user = 11;
    dispatched.account_epoch = 21;
    dispatched.account_user2 = 12;
    dispatched.account_epoch2 = 22;
    process();
    assert(role_board == 7 && role_user == 17 && result.sigop && result.member_level == 27);
    assert(accounts == 2 && healthy && preference_calls == 1);
    assert(result.editor_preference == 1 && result.columns == 80 && result.rows == 24);
    assert(result.ui_aux == 3);

    prepare();
    request.op = 'V';
    dispatched.preferences = 1;
    dispatched.columns = 60;
    process();
    assert(!preference_calls && result.columns == 60);
    assert(role_board == 4 && role_user == 11 && !result.sigop && result.member_level == 21);
}

int main(void) {
    failed_bodies();
    access_outcomes();
    identity_and_preferences();
    puts("PASS: board job body failures, audit outcomes, identity, vault order and secret cleanup");
    return 0;
}
