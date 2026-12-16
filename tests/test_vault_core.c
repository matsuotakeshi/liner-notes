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
    puts(
        "PASS: standalone vault uses namespaced principals and capabilities without BBS/account/UI linkage");
    return 0;
}
