/* Execute the real startup owner with deterministic resource and thread doubles.
 * Each scenario models a fresh process. No real journal or worker is started. */
#include "board.c"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    SIDECARS,
    MEMBERS,
    ADMINS,
    CATALOG,
    CHANGES,
    POLICY,
    MOVES,
    ACCESS,
    STORE,
    HISTORY,
    MODERATION,
    EXTRAS,
    MAILBOX,
    PROFILE,
    SETTINGS,
    LINK,
    ACTIVITY,
    COMPACT,
    CHANNEL,
    BOARD_THREAD,
    VAULT_THREAD,
    COMPLETE
} Stage;

static Stage fail_at, next_stage;
static int held[COMPLETE], working_index, mail_configured;
static unsigned checkpoints, commits, discards;

static int reach(Stage stage) {
    assert(stage == next_stage);
    next_stage++;
    return stage != fail_at;
}

/* Some opens can own resources even when they report a late error. */
static int acquire(Stage stage, int partial) {
    int ok = reach(stage);
    held[stage] = ok || partial;
    return ok;
}

int board_journal_sidecars_ready(const char *path) {
    assert(path);
    return reach(SIDECARS);
}

int members_open(const char *path) {
    assert(path);
    return acquire(MEMBERS, 0);
}
void members_close(void) {
    held[MEMBERS] = 0;
}
int moderation_admins(const char *admins) {
    assert(!admins);
    return reach(ADMINS);
}
int catalog_load(const char *path) {
    assert(path);
    return reach(CATALOG);
}
int catalog_open_changes(const char *path) {
    assert(path);
    return acquire(CHANGES, 1);
}
void catalog_close_changes(void) {
    held[CHANGES] = 0;
}
int catalog_exists(uint32_t board) {
    return board == 1;
}
uint32_t catalog_parent(uint32_t board) {
    assert(board == 1);
    return 0;
}
int policy_open(const char *path) {
    assert(path);
    return acquire(POLICY, 0);
}
void policy_close(void) {
    held[POLICY] = 0;
}
int board_moves_open(const char *path) {
    assert(path);
    working_index = 1;
    return acquire(MOVES, 0);
}
int board_moves_descriptor(void) {
    assert(held[MOVES]);
    return 42;
}
void board_moves_close(void) {
    held[MOVES] = 0;
}
int board_access_open(const char *path) {
    assert(path);
    return acquire(ACCESS, 0);
}
int board_access_validate_history(void) {
    return reach(HISTORY);
}
void board_access_close(void) {
    held[ACCESS] = 0;
}
int board_store_open(const char *path, int moves_fd) {
    assert(path && moves_fd == 42);
    return acquire(STORE, 0);
}
void board_store_close(void) {
    assert(!held[BOARD_THREAD] && !held[VAULT_THREAD]);
    held[STORE] = 0;
}
void board_store_checkpoint(int moves_fd) {
    assert(moves_fd == 42 && held[MOVES] && held[EXTRAS] && held[STORE]);
    assert(!held[BOARD_THREAD] && !held[VAULT_THREAD]);
    checkpoints++;
}
void board_index_close(void) {
    assert(working_index && checkpoints == 1 && held[STORE]);
    working_index = 0;
    commits++;
}
void board_index_discard(void) {
    assert(!held[BOARD_THREAD] && !held[VAULT_THREAD]);
    discards += working_index;
    working_index = 0;
}
uint32_t board_index_board_of(uint32_t id) {
    (void)id;
    abort();
}
int board_index_was_on(uint32_t id, uint32_t board) {
    (void)id;
    (void)board;
    abort();
}
uint32_t article_repository_count(void) {
    return 3;
}
int moderation_open(const char *path, uint32_t count, uint32_t (*board_of)(uint32_t),
                    int (*was_on)(uint32_t, uint32_t)) {
    assert(path && count == 3 && board_of == board_index_board_of && was_on == board_index_was_on);
    return acquire(MODERATION, 1);
}
void moderation_close(void) {
    held[MODERATION] = 0;
}
int extras_open(const char *path, uint32_t count) {
    assert(path && count == 3);
    return acquire(EXTRAS, 1);
}
void extras_close(void) {
    held[EXTRAS] = 0;
}
void board_store_restore_metadata(void) {
    assert(held[EXTRAS] && held[STORE]);
}
void mail_files_config(const char *path) {
    assert(path);
    mail_configured = 1;
}
void mail_files_close(void) {
    mail_configured = 0;
}
int mailbox_open(const char *path) {
    assert(path && mail_configured);
    return acquire(MAILBOX, 0);
}
void mailbox_close(void) {
    held[MAILBOX] = 0;
}
int profile_store_open(const char *path) {
    assert(path);
    return acquire(PROFILE, 1);
}
void profile_store_close(void) {
    held[PROFILE] = 0;
}
int board_feature_store_open(const char *base) {
    assert(base);
    return acquire(SETTINGS, 1);
}
void board_feature_store_close(void) {
    held[SETTINGS] = 0;
}
int link_repository_open(void) {
    assert(held[SETTINGS]);
    return reach(LINK);
}
unsigned board_guest_posting(uint32_t board) {
    return board == 1;
}
void catalog_guest(uint32_t board, int enabled) {
    assert(enabled == (board == 1));
}
int activity_open(const char *path) {
    assert(path);
    return acquire(ACTIVITY, 0);
}
void activity_close(void) {
    held[ACTIVITY] = 0;
}
int board_access_compact(void) {
    return reach(COMPACT);
}
void board_store_refresh_titles(void) {
    assert(held[ACTIVITY]);
}
int board_completion_open(void) {
    return acquire(CHANNEL, 0);
}
void board_completion_close(void) {
    assert(held[CHANNEL] && !held[BOARD_THREAD] && !held[VAULT_THREAD]);
    held[CHANNEL] = 0;
}
int board_worker_start(void) {
    assert(held[CHANNEL] && !board_worker_running());
    return acquire(BOARD_THREAD, 0);
}
void board_worker_join(void) {
    assert(held[BOARD_THREAD] && held[CHANNEL]);
    held[BOARD_THREAD] = 0;
}
int vault_worker_start(void) {
    assert(held[BOARD_THREAD] && !board_worker_running());
    return acquire(VAULT_THREAD, 0);
}
void vault_worker_stop(void) {
    assert(!held[BOARD_THREAD] && held[CHANNEL]);
    held[VAULT_THREAD] = 0;
}
int board_feature_enabled(const char *name) {
    (void)name;
    abort();
}
int profile_set(uint32_t owner, unsigned field, const char *text) {
    (void)owner;
    (void)field;
    (void)text;
    abort();
}

static void check_start(Stage failure) {
    fail_at = failure;
    next_stage = SIDECARS;
    checkpoints = commits = discards = 0;
    int ok = board_start("notes", "members", "catalog");
    assert(ok == (failure == COMPLETE) && board_worker_running() == ok);
    assert(next_stage == (ok ? COMPLETE : failure + 1));
    assert(!checkpoints && !commits);
    if (ok) {
        assert(held[BOARD_THREAD] && held[VAULT_THREAD] && working_index);
        board_stop();
    }
    assert(!board_worker_running() && !mail_configured && !working_index);
    for (Stage i = SIDECARS; i < COMPLETE; i++) {
        assert(!held[i]);
    }
    board_stop();
    assert(commits == (unsigned)ok && checkpoints == commits);
    assert(discards == (unsigned)(failure >= MOVES && !ok));
}

int main(void) {
    check_start(COMPLETE);
    for (Stage stage = SIDECARS; stage < COMPLETE; stage++) {
        check_start(stage);
    }
    puts("PASS: board startup releases resources and commits only after full startup");
    return 0;
}
