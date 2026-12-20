#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "runtime_limits.h"
#include "app_limits.h"
#include "activity.h"
/* Single-owner board store. The queue hands off one job at a time. */
#include "board.h"
#include "board_worker.h"
#include "board_dispatch.h"
#include "board_record.h"
#include "board_journal.h"
#include "board_store.h"
#include "board_index.h"
#include "board_request.h"
#include "board_mail.h"
#include "board_conference.h"
#include "article_core.h"
#include "catalog_policy_core.h"
#include "catalog_group_core.h"
#include "board_topology_core.h"
#include "board_topology_repository.h"
#include "link_core.h"
#include "link_repository.h"
#include "authentication_repository.h"
#include "mail_core.h"
#include "mail_repository.h"
#include "article_repository.h"
#include "vault_worker.h"
#include "members.h"
#include "catalog.h"
#include "board_policy.h"
#include "durable.h"
#include "moderation.h"
#include "extras.h"
#include "profile_store.h"
#include "mailbox.h"
#include "mail_files.h"
#include <openssl/crypto.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <fcntl.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#else
#include <unistd.h>
#include <errno.h>
#endif
#include "store_limits.h"
uint32_t limit_articles, limit_mail, limit_user_posts;
_Static_assert(BOARD_TITLE == BOARD_RECORD_TITLE, "article title width must match storage");
_Static_assert(BOARD_BODY == CONTENT_BODY, "article body capacity must match storage");
#include "db_index.h"
static int running;

int board_worker_running(void) {
    return running;
}

static int on_board(uint32_t id, uint32_t board) {
    return id && id <= article_repository_count() && board_index_article(id)->board == board;
}
#include "board_features.inc"

int mail_repository_enabled(void) {
    return board_feature_enabled("mail");
}
int mail_repository_buffer_save(uint32_t user, const char *body) {
    return profile_set(user, PROFILE_BUFFER, body) == 1;
}

#include "link_schema.h"
#include "features64.inc"

unsigned board_guest_posting(uint32_t board) {
    return feature_setting("guest_boards", board);
}

int board_settings_healthy(void) {
    return !features_broken;
}

#include "board_link.inc"
#include "link_adapter.inc"

int board_policy_storage_healthy(void) {
    return !features_broken && !policy_broken() && !move_journal.broken && !access_journal.broken;
}

int authentication_repository_healthy(void) {
    return board_policy_storage_healthy();
}

int board_store_service(const BoardRequest *q, BoardResult *r) {
    switch (q->op) {
    case '}':
        advanced_execute(q, r);
        break;
    case BOARD_VS:
        vs_operation(q, r);
        break;
    case BOARD_NET_COCK:
        net_cock_operation(q, r);
        break;
    case BOARD_WANI:
        wani_configure(q, r);
        break;
    case BOARD_CONFERENCE:
        board_conference_execute(features_db, q, r);
        break;
    case BOARD_LINK:
        link_execute(q, r);
        break;
    case '(':
        board_features(q, r);
        break;
    default:
        return 0;
    }
    return 1;
}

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
        !access_record(r->feedback.article_access, r->feedback.article_access_id, q->user)) {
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
    if (access_changed) {
        r->access_refresh = 1;
        access_changed = 0;
    }
}

static void complete_job_identity(const BoardRequest *q, BoardResult *r) {
    uint32_t who = r->auth > 0 ? (uint32_t)r->auth : q->user;
    r->member_level = members_level(who);
    if (r->preferences && q->op != 'V') {
        members_ui_preferences(who, &r->editor_preference, &r->columns, &r->rows, &r->ui_aux);
    }
    uint32_t board = q->role_board ? q->role_board : r->board ? r->board : q->board;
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

int board_start(const char *path, const char *members, const char *catalog) {
    return board_start_config(path, members, catalog, NULL);
}

static int open_member_catalog(const char *path, const char *members, const char *catalog,
                               const char *admins) {
    if (members && !members_open(members)) {
        fprintf(stderr, "members: cannot open/lock/validate journal\n");
        return 0;
    }
    if (!moderation_admins(admins)) {
        fprintf(stderr, "admins: invalid member IDs or configuration\n");
        members_close();
        return 0;
    }
    if (!catalog_load(catalog)) {
        fprintf(stderr, "catalog: invalid hierarchy or ACL\n");
        members_close();
        return 0;
    }
    if (!catalog_open_changes(path)) {
        fprintf(stderr, "catalog: cannot open/lock/validate online settings\n");
        members_close();
        return 0;
    }
    return 1;
}

static int open_board_journals(const char *path, char *side, size_t capacity) {
    int side_size = snprintf(side, capacity, "%s.boardmoves", path);
    if (!policy_open(path) || side_size <= 0 || (size_t)side_size >= capacity ||
        !dj_open(&move_journal, side, "LNBMOV01", move_load, NULL)) {
        fprintf(stderr, "board policy: cannot open/lock/validate\n");
        return 0;
    }
    side_size = snprintf(side, capacity, "%s.boardaccess", path);
    if (side_size <= 0 || (size_t)side_size >= capacity ||
        !dj_open(&access_journal, side, "LNBACC01", access_load, NULL)) {
        fprintf(stderr, "board access: cannot open/lock/validate\n");
        return 0;
    }
    return 1;
}

static int check_board_history(void) {
    for (uint32_t b = 1; b <= CATALOG_MAX; b++) {
        if (catalog_exists(b) && catalog_parent(b) && !catalog_exists(catalog_parent(b))) {
            fprintf(stderr, "catalog: deleted parent\n");
            return 0;
        }
    }
    for (size_t i = 0; i < access_count; i++) {
        if (!board_index_was_on(access_at((uint32_t)i)->article, access_at((uint32_t)i)->board)) {
            fprintf(stderr, "board access: unknown article/location\n");
            return 0;
        }
    }
    return 1;
}

static int open_article_store(const char *path) {
    char side[sizeof(access_path)];
    if (!open_board_journals(path, side, sizeof(side))) {
        members_close();
        return 0;
    }
    if (!board_store_open(path, move_journal.fd)) {
        fprintf(stderr, "board: cannot open/lock/validate store; original bytes retained\n");
        members_close();
        return 0;
    }
    if (!check_board_history()) {
        board_store_close();
        members_close();
        return 0;
    }
    strcpy(access_path, side);
    uint32_t count = article_repository_count();
    if (!moderation_open(path, count, board_index_board_of, board_index_was_on)) {
        fprintf(stderr, "moderation: cannot open/lock/validate journal; original bytes retained\n");
        board_store_close();
        members_close();
        return 0;
    }
    if (!extras_open(path, count)) {
        fprintf(stderr, "extras: cannot open/lock/validate journal; original bytes retained\n");
        moderation_close();
        board_store_close();
        members_close();
        return 0;
    }
    return 1;
}

static void close_article_stores(void) {
    extras_close();
    moderation_close();
    members_close();
    board_store_close();
}

static int open_board_services(const char *path, const char *members) {
    mail_files_config(members);
    if (!mailbox_open(members)) {
        fprintf(stderr, "mailbox: cannot open/lock/validate journal\n");
        close_article_stores();
        return 0;
    }
    if (!profile_store_open(members)) {
        fprintf(stderr, "profile: cannot open/validate journal\n");
        return 0;
    }
    if (!features_open(path)) {
        fprintf(stderr, "settings database: cannot open/recover\n");
        return 0;
    }
    if (!link_open()) {
        fprintf(stderr, "link: configuration or recovery failed\n");
        return 0;
    }
    for (uint32_t b = 1; b <= CATALOG_MAX; b++) {
        catalog_guest(b, (int)board_guest_posting(b));
    }
    if (!activity_open(path)) {
        fprintf(stderr, "activity: cannot open/lock/validate journal\n");
        mailbox_close();
        close_article_stores();
        return 0;
    }
    if (!access_prune(1)) {
        fprintf(stderr, "board access: retention failed\n");
        return 0;
    }
    board_store_refresh_titles();
    return 1;
}

int board_start_config(const char *path, const char *members, const char *catalog,
                       const char *admins) {
    /* Check before the journal open routines can create missing sidecars. */
    if (!board_journal_sidecars_ready(path)) {
        fprintf(stderr, "board policy: missing required stage60 sidecar\n");
        return 0;
    }
    if (!open_member_catalog(path, members, catalog, admins) || !open_article_store(path)) {
        return 0;
    }
    board_store_restore_metadata();
    if (!open_board_services(path, members) || !board_completion_open()) {
        return 0;
    }
    if (!board_worker_start()) {
        board_completion_close();
        mail_files_close();
        mailbox_close();
        close_article_stores();
        return 0;
    }
    if (!vault_worker_start()) {
        running = 1;
        board_stop();
        return 0;
    }
    running = 1;
    return 1;
}

void board_stop(void) {
    if (!running) {
        return;
    }
    board_worker_join();
    vault_worker_stop();
    board_completion_close();
    if (!move_journal.broken) {
        board_store_checkpoint(move_journal.fd);
    }
    policy_close();
    dj_close(&move_journal);
    dj_close(&access_journal);
    db_close(&accesses_db);
    access_count = 0;
    sqlite3_close(features_db);
    features_db = NULL;
    profile_store_close();
    catalog_close_changes();
    activity_close();
    mail_files_close();
    mailbox_close();
    extras_close();
    moderation_close();
    members_close();
    /* Closing the working index commits it. Never do that on partial startup. */
    board_index_close();
    board_store_close();
    running = 0;
}
