#include "vault.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#define make_directory(name) _mkdir(name)
#define remove_directory(name) _rmdir(name)
#else
#include <sys/stat.h>
#include <unistd.h>
#define make_directory(name) mkdir(name, 0700)
#define remove_directory(name) rmdir(name)
#endif

static int budget(void *arg) {
    unsigned *remaining = arg;
    if (!*remaining)
        return 0;
    (*remaining)--;
    return 1;
}
static void partial_operations(const char *root, Vault *v, const Principal *manager,
                               const Principal *reader) {
    VaultEntry copy;
    /* One source block. Lose authorization before publishing the new ID. */
    unsigned remaining = 1;
    vault_set_guard(v, budget, &remaining);
    assert(vault_copy(v, manager, 1, "", &copy) == VAULT_DENIED);
    assert(vault_last_id(v) == 1);
    char payload[4096], saved[4096];
    int n = snprintf(payload, sizeof(payload), "%s/00000002.bin", root);
    assert(n > 0 && (size_t)n < sizeof(payload));
    n = snprintf(saved, sizeof(saved), "%s/saved-test-payload", root);
    assert(n > 0 && (size_t)n < sizeof(saved));
    assert(!fopen(payload, "rb"));
    /* Lose authorization at the subsequent COPY metadata event instead.
     * The committed entry must keep its bytes after a restart. */
    remaining = 2;
    assert(vault_copy(v, manager, 1, "", &copy) == VAULT_DENIED);
    vault_close(v);
    assert(vault_open(root, &v) == VAULT_OK);
    assert(vault_info(v, manager, 2, &copy) == VAULT_OK && copy.id == 2);
    /* A directory at the expected path must never be removed as payload. */
    assert(rename(payload, saved) == 0 && make_directory(payload) == 0);
    assert(vault_reclaim(v, manager, 2) == VAULT_STORAGE);
    vault_close(v);
    assert(vault_open(root, &v) == VAULT_OK);
    assert(vault_info(v, manager, 2, &copy) == VAULT_NOT_FOUND);
    assert(remove_directory(payload) == 0 && rename(saved, payload) == 0);
    assert(vault_reclaim(v, reader, 2) == VAULT_DENIED);
    assert(vault_reclaim(v, manager, 2) == VAULT_OK);
    assert(vault_reclaim(v, manager, 2) == VAULT_OK);
    assert(!fopen(payload, "rb"));
    uint32_t cursor = 0;
    unsigned deleted = 0;
    do {
        VaultEvent events[4];
        size_t count;
        assert(vault_audit(v, manager, cursor, events, &count, &cursor) == VAULT_OK);
        for (size_t i = 0; i < count; i++)
            if (events[i].file == 2 && events[i].action == 'F')
                deleted++;
    } while (cursor);
    assert(deleted == 1);
    assert(vault_info(v, manager, 1, &copy) == VAULT_OK);
    vault_close(v);
    puts("PASS: copy publication boundary, delete cleanup failure, restart and authorized retry");
}

static void board_metadata(const char *root, const Principal *manager, const Principal *reader) {
    Vault *v = NULL;
    assert(vault_open(root, &v) == VAULT_OK);
    assert(vault_board_set(v, manager, "", "all", "none") == VAULT_OK);
    assert(vault_board_set(v, manager, "Docs", "member", "none") == VAULT_OK);
    assert(vault_board_set(v, manager, "Docs/sub", "member", "none") == VAULT_OK);
    assert(vault_board_metadata(v, reader, "Docs", 'n', "No") == VAULT_DENIED);
    assert(vault_board_metadata(v, reader, "absent", 'n', "No") == VAULT_NOT_FOUND);
    assert(vault_board_metadata(v, reader, "absent", 'v', "MENU 07 1") == VAULT_INVALID);
    assert(vault_board_metadata(v, manager, "Docs", 'o', reader->subject) == VAULT_OK);
    assert(vault_board_metadata(v, reader, "Docs", 'o', "other") == VAULT_DENIED);
    assert(vault_board_metadata(v, reader, "Docs/sub", 'o', "other") == VAULT_OK);
    assert(vault_board_metadata(v, reader, "Docs", 'n', "Manuals") == VAULT_OK);
    /* File 1 survived the interrupted operations. Only the empty child may become a menu. */
    assert(vault_board_metadata(v, reader, "Docs", 'v', "MENU 7 1") == VAULT_INVALID);
    assert(vault_board_metadata(v, reader, "Docs/sub", 'v', "MENU 7 1") == VAULT_OK);

    char guide[8194];
    memset(guide, 'x', sizeof(guide));
    memcpy(guide + 239, "\xe3\x81\x82", 3);
    guide[8193] = 0;
    assert(vault_board_metadata(v, reader, "Docs", 'i', guide) == VAULT_INVALID);
    guide[8192] = 0;
    assert(vault_board_metadata(v, reader, "Docs", 'i', guide) == VAULT_OK);
    vault_close(v);

    VaultBoard board;
    assert(vault_open(root, &v) == VAULT_OK);
    assert(vault_board_get(v, manager, "Docs", &board) == VAULT_OK);
    assert(!strcmp(board.display, "Manuals") && !strcmp(board.info, guide));
    assert(!strcmp(board.sigop, reader->subject) && !board.menu);
    assert(vault_board_get(v, manager, "Docs/sub", &board) == VAULT_OK);
    assert(!strcmp(board.sigop, "other") && board.menu && board.order == 7 && board.keep == 1);
    assert(vault_board_metadata(v, reader, "Docs", 'i', "") == VAULT_OK);
    assert(vault_board_get(v, reader, "Docs", &board) == VAULT_OK && !board.info[0]);
    assert(vault_board_metadata(v, manager, "Docs", 'o', "") == VAULT_OK);
    assert(vault_board_metadata(v, reader, "Docs/sub", 'o', "") == VAULT_DENIED);
    vault_close(v);
    puts("PASS: vault delegation, metadata validation, UTF-8 guide limit, restart and clearing");
}

static void category_pages(const char *root, const char *source, const Principal *manager,
                           const Principal *reader) {
    Vault *v = NULL;
    VaultEntry file;
    assert(vault_open(root, &v) == VAULT_OK);
    assert(vault_import_in(v, manager, source, "more", "", "Docs", &file) == VAULT_OK);
    for (unsigned i = 0; i < 10; i++) {
        char name[16];
        snprintf(name, sizeof(name), "folder%u", i);
        assert(vault_board_set(v, manager, name, i == 1 ? "none" : "all", "none") == VAULT_OK);
        assert(vault_import_in(v, manager, source, name, "", name, &file) == VAULT_OK);
        if (i == 2) {
            assert(vault_hide(v, manager, file.id) == VAULT_OK);
        }
    }
    VaultCategory page[8];
    size_t count;
    uint32_t next;
    assert(vault_categories(v, reader, 0, page, &count, &next) == VAULT_OK);
    assert(count == 8 && next == file.id && !strcmp(page[0].name, "Docs") && page[0].count == 2);
    assert(!strcmp(page[1].name, "folder0") && !strcmp(page[2].name, "folder3"));
    assert(!strcmp(page[7].name, "folder8"));
    assert(vault_categories(v, reader, next, page, &count, &next) == VAULT_OK);
    assert(count == 1 && !next && !strcmp(page[0].name, "folder9") && page[0].count == 1);
    VaultEntry found[8];
    unsigned char bytes[VAULT_CHUNK];
    /* File 2 was deleted; 5 is in a denied board and 6 was hidden by its manager. */
    for (uint32_t id = 5; id <= 6; id++) {
        assert(vault_info(v, reader, id, &file) == VAULT_NOT_FOUND);
        assert(vault_read(v, reader, id, 0, bytes, &count) == VAULT_NOT_FOUND && !count);
    }
    assert(vault_read(v, reader, 4, 0, bytes, &count) == VAULT_OK && count > 0);
    assert(vault_info(v, manager, 5, &file) == VAULT_OK);
    assert(vault_info(v, manager, 6, &file) == VAULT_NOT_FOUND);
    assert(vault_news(v, reader, 4, 0, found, &count, &next) == VAULT_OK);
    assert(count == 8 && !next && found[0].id == 4 && found[1].id == 7);
    assert(vault_search(v, reader, 0, "folder", NULL, found, &count, &next) == VAULT_OK);
    assert(count == 8 && !next && found[0].id == 4 && found[1].id == 7);
    assert(vault_search(v, manager, 0, "folder", NULL, found, &count, &next) == VAULT_OK);
    assert(count == 8 && next == 13 && found[1].id == 5 && found[2].id == 7);
    assert(vault_hide(v, manager, 1) == VAULT_OK);
    assert(vault_categories(v, manager, 0, page, &count, &next) == VAULT_OK);
    assert(count == 8 && next && !strcmp(page[0].name, "Docs") && page[0].count == 1);
    assert(!strcmp(page[2].name, "folder1"));
    vault_close(v);
    puts("PASS: vault category counts, first visible file, board permissions and page cursor");
}

static void interrupted_guide(const char *root, const Principal *manager) {
    Vault *v = NULL;
    assert(vault_open(root, &v) == VAULT_OK);
    /* Authorize the length and the fragment, but not the commit record. */
    unsigned remaining = 2;
    vault_set_guard(v, budget, &remaining);
    assert(vault_board_metadata(v, manager, "Docs", 'i', "pending") == VAULT_DENIED);
    assert(remaining == 0);
    VaultBoard board;
    assert(vault_board_get(v, manager, "Docs", &board) == VAULT_STORAGE);
    vault_close(v);
    assert(vault_open(root, &v) == VAULT_STORAGE && !v);
    puts("PASS: interrupted vault guide stays unavailable on reopen");
}

int main(int argc, char **argv) {
    assert(argc == 3);
    Principal foreign = {
        "future-identity:uuid-123", CAP_VAULT_READ | CAP_VAULT_MANAGE, 0, 0, {0}, {0}};
    Principal reader = {"another-provider:9", CAP_VAULT_READ, 0, 0, {0}, {0}}, guest = {0};
    assert(vault_init(argv[1]) == VAULT_OK);
    Vault *v = NULL;
    assert(vault_open(argv[1], &v) == VAULT_OK);
    VaultEntry e, rows[8];
    size_t count;
    uint32_t next;
    assert(vault_import(v, &reader, argv[2], "x", "", &e) == VAULT_DENIED);
    assert(vault_import(v, &foreign, argv[2], "x", "standalone", &e) == VAULT_OK);
    assert(!strcmp(e.publisher, foreign.subject));
    assert(vault_list(v, &guest, 0, rows, &count, &next) == VAULT_DENIED);
    assert(vault_list(v, &reader, 0, rows, &count, &next) == VAULT_OK && count == 1);
    VaultEvent events[4];
    assert(vault_category(v, &reader, e.id, "Docs") == VAULT_DENIED);
    assert(vault_category(v, &foreign, e.id, "Docs") == VAULT_OK);
    assert(vault_search(v, &reader, 0, "STAND", "Docs", rows, &count, &next) == VAULT_OK &&
           count == 1);
    assert(vault_audit(v, &reader, 0, events, &count, &next) == VAULT_DENIED);
    assert(vault_audit(v, &foreign, 0, events, &count, &next) == VAULT_OK && count == 2);
    assert(events[1].action == 'C' && !strcmp(events[1].actor, foreign.subject) &&
           !strcmp(events[1].after, "Docs"));
    assert(vault_hide(v, &reader, e.id) == VAULT_DENIED);
    assert(vault_hide(v, &foreign, e.id) == VAULT_OK);
    assert(vault_info(v, &reader, e.id, &e) == VAULT_NOT_FOUND);
    assert(vault_restore(v, &foreign, 1) == VAULT_OK);
    partial_operations(argv[1], v, &foreign, &reader);
    board_metadata(argv[1], &foreign, &reader);
    category_pages(argv[1], argv[2], &foreign, &reader);
    interrupted_guide(argv[1], &foreign);
    puts(
        "PASS: standalone vault uses namespaced principals and capabilities without BBS/account/UI linkage");
    return 0;
}
