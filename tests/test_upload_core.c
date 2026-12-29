#include "vault.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <openssl/evp.h>
static void sha(const char *s, unsigned char out[32]) {
    unsigned n = 0;
    assert(EVP_Digest(s, strlen(s), out, &n, EVP_sha256(), NULL) == 1 && n == 32);
}

static int allow_first_block(void *context) {
    unsigned *calls = context;
    return ++*calls == 1;
}

/* Metadata errors must precede opening the source or reserving an ID. */
static void entry_metadata(Vault *v, const Principal *owner, const Principal *admin) {
    unsigned char hash[32];
    sha("", hash);
    VaultEntry entry = {.id = 77};
    uint32_t id = 77;
    assert(vault_upload_start(v, admin, UINT32_MAX, NULL, "", "", &id) == VAULT_LIMIT);
    assert(id == 77);
    assert(vault_upload_start(v, admin, 0, NULL, "", "", &id) == VAULT_DENIED && !id);
    assert(vault_import(v, owner, "", "", "", &entry) == VAULT_DENIED);
    assert(vault_upload_start(v, owner, 0, NULL, "file", "", &id) == VAULT_INVALID && !id);

    char name[102], description[242], category[50];
    memset(name, 'n', sizeof(name) - 1);
    memset(description, 'd', sizeof(description) - 1);
    memset(category, 'c', sizeof(category) - 1);
    name[101] = description[241] = category[49] = 0;
    const char *invalid[][3] = {
        {"", "", ""},           {".", "", ""},       {"..", "", ""},      {"a/b", "", ""},
        {"a:b", "", ""},        {"a", "\n", ""},     {"a", "", "a/../b"}, {name, "", ""},
        {"a", description, ""}, {"a", "", category},
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        const char **fields = invalid[i];
        id = 77;
        assert(vault_upload_start_in(v, owner, 0, hash, fields[0], fields[1], fields[2], &id) ==
               VAULT_INVALID);
        assert(vault_import_in(v, admin, "", fields[0], fields[1], fields[2], &entry) ==
               VAULT_INVALID);
        assert(!id && entry.id == 77 && !vault_last_id(v));
    }
    name[100] = description[240] = category[48] = 0;
    assert(vault_upload_start_in(v, owner, 0, hash, name, description, category, &id) == VAULT_OK);
    assert(vault_upload_finish(v, owner, id, &entry) == VAULT_OK);
    assert(!strcmp(entry.name, name) && !strcmp(entry.description, description));
    assert(!strcmp(entry.category, category) && !strcmp(entry.publisher, owner->subject));
    assert(vault_hide(v, admin, id) == VAULT_OK);
}

/* Capabilities and the block shape precede opening the index. The reservation
 * ID is checked only after locking it. A rejected lookup must release the lock. */
static void reservation_errors(Vault *v, const Principal *owner, const Principal *revoked) {
    const unsigned char byte = 'x';
    VaultEntry entry = {.id = 77};
    VaultUpload status = {.id = 88};
    uint32_t next = 99;
    assert(vault_upload_status(NULL, revoked, 0, &status) == VAULT_DENIED);
    assert(vault_upload_cancel(NULL, revoked, 0) == VAULT_DENIED);
    assert(vault_upload_finish(NULL, revoked, 0, &entry) == VAULT_DENIED);
    assert(vault_upload_write_block(NULL, revoked, 0, 0, NULL, 0, &next) == VAULT_DENIED);
    assert(!next);
    assert(vault_upload_write_block(NULL, owner, 0, 0, NULL, 0, &next) == VAULT_INVALID);

    const struct {
        Vault *store;
        uint32_t id;
        VaultResult error;
    } cases[] = {
        {NULL, 0, VAULT_STORAGE},
        {v, 0, VAULT_INVALID},
        {v, UINT32_MAX, VAULT_INVALID},
        {v, 1, VAULT_NOT_FOUND},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        Vault *store = cases[i].store;
        uint32_t id = cases[i].id;
        VaultResult error = cases[i].error;
        next = 99;
        assert(vault_upload_status(store, owner, id, &status) == error);
        assert(vault_upload_write_block(store, owner, id, 0, &byte, 1, &next) == error);
        assert(vault_upload_finish(store, owner, id, &entry) == error);
        assert(vault_upload_cancel(store, owner, id) == error);
        assert(!next && entry.id == 77 && status.id == 88);
    }
    assert(!vault_last_id(v));
}

/* Status and cancellation must agree on the caller before touching a reservation.
 * An upload grant alone never lets another subject inspect or cancel it. */
static void reservation_review(Vault *v, const Principal *owner, const Principal *admin,
                               const Principal *other) {
    Principal invalid = *admin;
    invalid.subject[0] = 0;
    VaultUpload status = {.id = 88};
    assert(vault_upload_status(NULL, &invalid, 0, &status) == VAULT_DENIED);
    assert(vault_upload_cancel(NULL, &invalid, 0) == VAULT_DENIED);
    assert(vault_upload_status(NULL, admin, 0, &status) == VAULT_STORAGE);
    assert(vault_upload_cancel(NULL, admin, 0) == VAULT_STORAGE);
    assert(vault_upload_status(v, admin, 0, &status) == VAULT_INVALID);
    assert(vault_upload_cancel(v, admin, 0) == VAULT_INVALID);
    uint32_t id = 0;
    unsigned char digest[32] = {0};
    assert(vault_upload_start(v, owner, 3, digest, "review", "", &id) == VAULT_OK);
    assert(vault_upload_status(v, other, id, &status) == VAULT_DENIED);
    assert(vault_upload_cancel(v, other, id) == VAULT_DENIED);
    assert(status.id == 88);
    assert(vault_upload_status(v, owner, id, &status) == VAULT_OK);
    assert(status.id == id && status.state == VAULT_UPLOAD_ACTIVE);
    assert(vault_upload_cancel(v, admin, id) == VAULT_OK);
    assert(vault_upload_status(v, admin, id, &status) == VAULT_OK);
    assert(status.id == id && status.state == VAULT_UPLOAD_CANCELLED);
}

/* A manager may inspect and cancel another subject's reservation, but cannot
 * use upload permission to write or publish that subject's bytes. */
static void reservation_access(Vault *v, const Principal *owner, const Principal *admin) {
    Principal manager = *admin;
    manager.capabilities |= CAP_VAULT_UPLOAD;
    VaultUpload state = {.id = 99};
    VaultEntry entry = {.id = 99};
    uint32_t id, next = 99;
    unsigned char hash[32];
    const unsigned char bytes[] = "abc";
    sha("abc", hash);
    assert(vault_upload_status(v, owner, 0, &state) == VAULT_INVALID);
    assert(vault_upload_status(v, admin, VAULT_ID_MAX + 1, &state) == VAULT_INVALID);
    assert(vault_upload_status(v, admin, vault_last_id(v) + 1, &state) == VAULT_NOT_FOUND);
    assert(state.id == 99);
    assert(vault_upload_start(v, owner, 3, hash, "access", "", &id) == VAULT_OK);
    assert(vault_upload_status(v, admin, id, &state) == VAULT_OK);
    assert(state.id == id && !state.received && state.size == 3 && !memcmp(state.sha256, hash, 32));
    assert(vault_upload_write(v, &manager, id, 0, bytes, 3, &next) == VAULT_DENIED && !next);
    assert(vault_upload_finish(v, &manager, id, &entry) == VAULT_DENIED && entry.id == 99);
    assert(vault_upload_write(v, owner, id, 0, bytes, 3, &next) == VAULT_OK && next == 3);
    assert(vault_upload_finish(v, owner, id, &entry) == VAULT_OK && entry.id == id);
    assert(vault_hide(v, admin, id) == VAULT_OK);
    state.id = 99;
    assert(vault_upload_status(v, owner, id, &state) == VAULT_NOT_FOUND && state.id == 99);
    assert(vault_upload_cancel(v, owner, id) == VAULT_NOT_FOUND);
    assert(vault_upload_finish(v, owner, id, &entry) == VAULT_NOT_FOUND);
    assert(vault_upload_status(v, admin, id, &state) == VAULT_OK);
    assert(state.state == VAULT_UPLOAD_COMMITTED && state.received == 3);
    assert(vault_upload_cancel(v, admin, id) == VAULT_INVALID);
    assert(vault_upload_start(v, owner, 3, hash, "cancel", "", &id) == VAULT_OK);
    assert(vault_upload_cancel(v, admin, id) == VAULT_OK);
    assert(vault_upload_status(v, owner, id, &state) == VAULT_OK);
    assert(state.state == VAULT_UPLOAD_CANCELLED && !state.received);
    assert(vault_upload_finish(v, owner, id, &entry) == VAULT_INVALID);
    assert(vault_upload_cancel(v, owner, id) == VAULT_OK);
}

/* Read windows after publication must return just the stored bytes, even
 * when the caller asks for more data at the end of the file. */
static void check_read_windows(Vault *v, const Principal *owner, uint32_t id,
                               const unsigned char *expected, uint32_t length) {
    unsigned char out[8];
    for (uint32_t offset = 0; offset <= length; offset++) {
        for (size_t limit = 1; limit <= sizeof(out); limit++) {
            memset(out, 0xa5, sizeof(out));
            size_t count = 99;
            assert(vault_read_block(v, owner, id, offset, out, limit, &count) == VAULT_OK);
            size_t remaining = length - offset;
            assert(count == (remaining < limit ? remaining : limit));
            assert(!memcmp(out, expected + offset, count));
            assert(count < sizeof(out) && out[count] == 0xa5);
        }
    }
}

/* Check the stored prefix before the final guard. A failed or partial
 * retransmission must not advance or rewind the acknowledged length. */
static void resume_offsets(Vault *v, const Principal *owner) {
    const unsigned char data[] = "abcdef";
    const unsigned char wrong[] = "xyz";
    unsigned char hash[32];
    sha("abcdef", hash);
    uint32_t id, next = 99;
    VaultUpload state;
    VaultEntry entry;
    assert(vault_upload_start(v, owner, 6, hash, "resume", "", &id) == VAULT_OK);
    assert(vault_upload_write_block(v, owner, id, UINT32_MAX, data, 1, &next) == VAULT_INVALID);
    assert(!next);
    assert(vault_upload_write_block(v, owner, id, 0, data, 4, &next) == VAULT_OK && next == 4);
    unsigned calls = 1;
    vault_set_guard(v, allow_first_block, &calls);
    assert(vault_upload_write_block(v, owner, id, 5, data, 1, &next) == VAULT_INVALID);
    assert(vault_upload_write_block(v, owner, id, 4, data, 3, &next) == VAULT_INVALID);
    assert(vault_upload_write_block(v, owner, id, 3, wrong, 3, &next) == VAULT_INVALID);
    assert(calls == 1 && !next);
    assert(vault_upload_write_block(v, owner, id, 3, data + 3, 3, &next) == VAULT_DENIED);
    assert(calls == 2 && !next);
    /* Matching bytes still require authorization, including a complete replay. */
    assert(vault_upload_write_block(v, owner, id, 0, data, 4, &next) == VAULT_DENIED);
    assert(calls == 3 && !next);
    assert(vault_upload_write_block(v, owner, id, 4, data + 4, 2, &next) == VAULT_DENIED);
    assert(calls == 4 && !next);
    vault_set_guard(v, NULL, NULL);
    assert(vault_upload_status(v, owner, id, &state) == VAULT_OK && state.received == 4);
    assert(vault_upload_write_block(v, owner, id, 1, data + 1, 2, &next) == VAULT_OK && next == 4);
    assert(vault_upload_write_block(v, owner, id, 3, data + 3, 3, &next) == VAULT_OK && next == 6);
    assert(vault_upload_finish(v, owner, id, &entry) == VAULT_OK && entry.size == 6);
    check_read_windows(v, owner, id, data, entry.size);
}

/* The directory contains a payload without a journal row. Leave a gap larger
 * than the cache, and keep active reservations on both sides of a cancellation. */
static void reservation_limits(const char *root, const Principal *owner, const Principal *other) {
    char dir[3600];
    char path[4096];
    snprintf(dir, sizeof(dir), "%s/quota", root);
    assert(vault_init(dir) == VAULT_OK);
    snprintf(path, sizeof(path), "%s/limits.conf", dir);
    FILE *file = fopen(path, "wb");
    assert(file && fputs("max_bytes=13\n", file) >= 0 && !fclose(file));
    snprintf(path, sizeof(path), "%s/00000200.part", dir);
    file = fopen(path, "wb");
    assert(file && fputc('z', file) == 'z' && !fclose(file));
    unsigned char hash[32];
    sha("abc", hash);
    Vault *v = NULL;
    uint32_t first, middle, last, id, next;
    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_upload_start(v, owner, 4, hash, "first", "", &first) == VAULT_OK && first == 201);
    assert(vault_upload_start(v, owner, 3, hash, "second", "", &middle) == VAULT_OK);
    assert(vault_upload_start(v, other, 5, hash, "last", "", &last) == VAULT_OK);
    const unsigned char bytes[] = "abc";
    assert(vault_upload_write(v, owner, first, 0, bytes, 2, &next) == VAULT_OK && next == 2);
    vault_close(v);
    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_upload_start(v, other, 1, hash, "extra", "", &id) == VAULT_LIMIT && !id);
    assert(vault_upload_start(v, owner, 0, hash, "third", "", &id) == VAULT_LIMIT && !id);
    assert(vault_upload_cancel(v, owner, middle) == VAULT_OK);
    assert(vault_upload_start(v, owner, 4, hash, "excess", "", &id) == VAULT_LIMIT && !id);
    assert(vault_upload_start(v, owner, 3, hash, "new", "", &id) == VAULT_OK && id == last + 1);
    assert(vault_upload_write(v, owner, id, 0, bytes, 3, &next) == VAULT_OK && next == 3);
    VaultEntry entry;
    assert(vault_upload_finish(v, owner, id, &entry) == VAULT_OK && entry.id == id);
    snprintf(path, sizeof(path), "%s/snapshot.dat", dir);
    assert(vault_compact_index(v, path) == VAULT_OK);
    vault_close(v);
    assert(vault_open(dir, &v) == VAULT_OK);
    VaultUpload state;
    assert(vault_upload_status(v, owner, first, &state) == VAULT_OK && state.received == 2);
    assert(vault_upload_status(v, other, last, &state) == VAULT_OK && state.size == 5);
    assert(vault_upload_start(v, owner, 1, hash, "full", "", &id) == VAULT_LIMIT && !id);
    assert(vault_upload_cancel(v, owner, first) == VAULT_OK);
    assert(vault_upload_start(v, owner, 4, hash, "freed", "", &id) == VAULT_OK);
    vault_close(v);
    puts("PASS: sparse IDs, byte reservations, restart, cancellation and index snapshot");
}

/* Simulate a restart with both names present and different bytes. The staged
 * file wins even when only the partial file matches the reservation. */
static void staged_retry(const char *root, const Principal *owner) {
    char dir[3600], part[4096], staged[4096];
    snprintf(dir, sizeof(dir), "%s/staged-retry", root);
    assert(vault_init(dir) == VAULT_OK);
    Vault *v = NULL;
    assert(vault_open(dir, &v) == VAULT_OK);
    unsigned char hash[32];
    sha("abc", hash);
    uint32_t id, next;
    VaultEntry entry = {.id = 99};
    VaultUpload state;
    assert(vault_upload_start(v, owner, 3, hash, "missing", "", &id) == VAULT_OK);
    snprintf(part, sizeof(part), "%s/%08u.part", dir, (unsigned)id);
    snprintf(staged, sizeof(staged), "%s/%08u.bin", dir, (unsigned)id);
    assert(vault_upload_finish(v, owner, id, &entry) == VAULT_STORAGE && entry.id == 99);
    assert(!fopen(part, "rb") && errno == ENOENT);
    assert(!fopen(staged, "rb") && errno == ENOENT);
    const unsigned char bytes[] = "abc";
    assert(vault_upload_write(v, owner, id, 0, bytes, 3, &next) == VAULT_OK && next == 3);
    vault_close(v);

    /* An empty staged file exists. Do not resume the complete partial file. */
    FILE *file = fopen(staged, "wb");
    assert(file && !fclose(file));
    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_upload_status(v, owner, id, &state) == VAULT_OK);
    assert(state.state == VAULT_UPLOAD_ACTIVE && !state.received);
    assert(vault_upload_write(v, owner, id, 0, bytes, 3, &next) == VAULT_INVALID && !next);
    assert(vault_upload_finish(v, owner, id, &entry) == VAULT_INVALID && entry.id == 99);
    vault_close(v);

    file = fopen(staged, "wb");
    assert(file && fputc('x', file) == 'x' && !fclose(file));
    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_upload_status(v, owner, id, &state) == VAULT_OK);
    assert(state.state == VAULT_UPLOAD_ACTIVE && state.received == 1);
    assert(vault_upload_write(v, owner, id, 1, bytes + 1, 2, &next) == VAULT_INVALID && !next);
    assert(vault_upload_finish(v, owner, id, &entry) == VAULT_INVALID && entry.id == 99);
    vault_close(v);

    file = fopen(staged, "rb");
    assert(file && fgetc(file) == 'x' && fgetc(file) == EOF && !ferror(file) && !fclose(file));
    assert(!remove(staged));
    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_upload_status(v, owner, id, &state) == VAULT_OK && state.received == 3);
    assert(vault_upload_finish(v, owner, id, &entry) == VAULT_OK && entry.id == id);
    assert(!fopen(part, "rb") && errno == ENOENT);
    vault_close(v);
    puts("PASS: missing upload, staged precedence and preservation of partial data on retry");
}

static void payload_checks(Vault *v, const Principal *owner) {
    unsigned char bytes[8193], sum[32], readback[sizeof(bytes)];
    memset(bytes, 0xa5, sizeof(bytes));
    bytes[0] = 0;
    bytes[8192] = 0x5a;
    unsigned length;
    assert(EVP_Digest(bytes, sizeof(bytes), sum, &length, EVP_sha256(), NULL) == 1 && length == 32);
    VaultEntry file, copy;
    uint32_t id, next;
    assert(vault_upload_start(v, owner, sizeof(bytes), sum, "large", "", &id) == VAULT_OK);
    assert(vault_upload_write_block(v, owner, id, 0, bytes, 8192, &next) == VAULT_OK &&
           next == 8192);
    assert(vault_upload_finish(v, owner, id, &file) == VAULT_INVALID);
    assert(vault_upload_write_block(v, owner, id, next, bytes + 8192, 1, &next) == VAULT_OK);
    assert(vault_upload_finish(v, owner, id, &file) == VAULT_OK);
    assert(file.size == sizeof(bytes) && !memcmp(file.sha256, sum, 32));

    Principal manager = *owner;
    manager.capabilities |= CAP_VAULT_MANAGE;
    unsigned calls = 0;
    vault_set_guard(v, allow_first_block, &calls);
    assert(vault_copy(v, &manager, id, "", &copy) == VAULT_STORAGE && calls == 2);
    assert(vault_last_id(v) == id);
    vault_set_guard(v, NULL, NULL);
    assert(vault_copy(v, &manager, id, "", &copy) == VAULT_OK && copy.id == id + 1);
    assert(vault_hide(v, &manager, copy.id) == VAULT_OK);
    calls = 0;
    vault_set_guard(v, allow_first_block, &calls);
    assert(vault_restore(v, &manager, copy.id) == VAULT_STORAGE && calls == 2);
    vault_set_guard(v, NULL, NULL);
    assert(vault_info(v, owner, copy.id, &file) == VAULT_NOT_FOUND);
    assert(vault_restore(v, &manager, copy.id) == VAULT_OK);
    size_t n;
    assert(vault_read_block(v, owner, copy.id, 0, readback, sizeof(readback), &n) == VAULT_OK);
    assert(n == sizeof(bytes) && !memcmp(readback, bytes, n));

    assert(vault_upload_start(v, owner, sizeof(bytes), sum, "bad", "", &id) == VAULT_OK);
    bytes[8192] ^= 1;
    assert(vault_upload_write_block(v, owner, id, 0, bytes, sizeof(bytes), &next) == VAULT_OK);
    assert(vault_upload_finish(v, owner, id, &file) == VAULT_INVALID);
    assert(vault_info(v, owner, id, &file) == VAULT_NOT_FOUND);
    assert(vault_upload_cancel(v, owner, id) == VAULT_OK);
    puts("PASS: two-block vault digest, short upload, corrupt tail and per-block guard checks");
}

/* Each scenario owns the open handle during restarts and returns the live one. */
static Vault *resume_and_publish(const char *root, Vault *v, const Principal *owner,
                                 const Principal *other, const Principal *admin,
                                 const unsigned char abc[32], const unsigned char empty[32]) {
    Principal revoked = *owner;
    revoked.capabilities = CAP_VAULT_READ;
    uint32_t first, second, id, next;
    VaultEntry e, rows[8];
    size_t count;
    VaultUpload state;
    reservation_errors(v, owner, &revoked);
    entry_metadata(v, owner, admin);
    assert(vault_upload_start(v, admin, 3, abc, "x", "", &id) == VAULT_DENIED);
    assert(vault_upload_start(v, owner, 3, abc, "x", "description", &first) == VAULT_OK);
    assert(vault_upload_start(v, owner, 0, empty, "zero", "", &second) == VAULT_OK);
    assert(vault_upload_start(v, owner, 0, empty, "third", "", &id) == VAULT_LIMIT);
    assert(vault_list(v, owner, 0, rows, &count, &next) == VAULT_OK && count == 0);
    assert(vault_upload_write(v, other, first, 0, (const unsigned char *)"abc", 3, &next) ==
           VAULT_DENIED);
    assert(vault_upload_status(v, other, first, &state) == VAULT_DENIED);
    assert(vault_upload_cancel(v, other, first) == VAULT_DENIED);
    assert(vault_upload_finish(v, other, first, &e) == VAULT_DENIED);
    assert(vault_upload_write(v, owner, first, 2, (const unsigned char *)"c", 1, &next) ==
           VAULT_INVALID);
    assert(vault_upload_write(v, owner, first, 0, (const unsigned char *)"ab", 2, &next) ==
               VAULT_OK &&
           next == 2);
    vault_close(v);
    assert(vault_open(root, &v) == VAULT_OK);
    assert(vault_upload_status(v, owner, first, &state) == VAULT_OK && state.received == 2 &&
           state.state == VAULT_UPLOAD_ACTIVE);
    assert(vault_upload_write(v, &revoked, first, 0, (const unsigned char *)"abc", 3, &next) ==
           VAULT_DENIED);
    assert(vault_upload_finish(v, &revoked, first, &e) == VAULT_DENIED);
    assert(vault_upload_write(v, owner, first, 0, (const unsigned char *)"abc", 3, &next) ==
               VAULT_OK &&
           next == 3);
    assert(vault_upload_write(v, owner, first, 0, (const unsigned char *)"abd", 3, &next) ==
           VAULT_INVALID);
    assert(vault_upload_write(v, owner, first, 0, (const unsigned char *)"abc", 3, &next) ==
               VAULT_OK &&
           next == 3);
    assert(vault_upload_finish(v, owner, second, &e) == VAULT_OK && e.id == second && e.size == 0);
    /* Denial at publication leaves a staged payload. A fresh authorized finish
     * must verify those same bytes before committing the reservation once. */
    unsigned calls = 1;
    vault_set_guard(v, allow_first_block, &calls);
    assert(vault_upload_finish(v, owner, first, &e) == VAULT_DENIED && calls == 2);
    vault_close(v);
    assert(vault_open(root, &v) == VAULT_OK);
    assert(vault_upload_status(v, owner, first, &state) == VAULT_OK &&
           state.state == VAULT_UPLOAD_ACTIVE && state.received == 3);
    assert(vault_info(v, owner, first, &e) == VAULT_NOT_FOUND);
    assert(vault_upload_write(v, owner, first, 0, (const unsigned char *)"abc", 3, &next) ==
           VAULT_INVALID);
    assert(!next);
    assert(vault_upload_finish(v, other, first, &e) == VAULT_DENIED);
    assert(vault_upload_finish(v, owner, first, &e) == VAULT_OK && e.id == first &&
           !strcmp(e.publisher, owner->subject));
    assert(vault_upload_finish(v, owner, first, &e) == VAULT_OK && e.id == first);
    assert(vault_upload_cancel(v, owner, first) == VAULT_INVALID);
    assert(vault_upload_write(v, owner, first, 0, (const unsigned char *)"abc", 3, &next) ==
           VAULT_INVALID);
    assert(vault_list(v, owner, 0, rows, &count, &next) == VAULT_OK && count == 2);
    return v;
}

static Vault *pending_limits(const char *root, Vault *v, const Principal *owner,
                             const Principal *admin, const unsigned char empty[32]) {
    VaultUpload state;
    uint32_t id;
    Principal principals[VAULT_UPLOADS / 2];
    uint32_t ids[VAULT_UPLOADS];
    for (int i = 0; i < VAULT_UPLOADS / 2; i++) {
        memset(&principals[i], 0, sizeof(principals[i]));
        snprintf(principals[i].subject, sizeof(principals[i].subject), "provider:%d", i);
        principals[i].capabilities = CAP_VAULT_UPLOAD;
        for (int j = 0; j < 2; j++) {
            assert(vault_upload_start(v, &principals[i], 0, empty, "pending", "",
                                      &ids[i * 2 + j]) == VAULT_OK);
        }
    }
    uint32_t last = vault_last_id(v);
    id = UINT32_MAX;
    assert(vault_upload_start(v, owner, 0, empty, "over-limit", "", &id) == VAULT_LIMIT);
    assert(!id && vault_last_id(v) == last);
    vault_close(v);
    assert(vault_open(root, &v) == VAULT_OK);
    assert(vault_upload_cancel(v, admin, ids[1]) == VAULT_OK);
    assert(vault_upload_start(v, &principals[1], 0, empty, "third", "", &id) == VAULT_LIMIT);
    assert(!id && vault_last_id(v) == last);
    assert(vault_upload_start(v, owner, 0, empty, "replacement", "", &id) == VAULT_OK);
    assert(id == last + 1 && vault_upload_cancel(v, owner, id) == VAULT_OK);
    for (int i = 0; i < VAULT_UPLOADS; i++) {
        assert(vault_upload_cancel(v, admin, ids[i]) == VAULT_OK);
    }
    assert(vault_upload_cancel(v, admin, ids[0]) == VAULT_OK);
    assert(vault_upload_status(v, admin, ids[0], &state) == VAULT_OK &&
           state.state == VAULT_UPLOAD_CANCELLED);
    return v;
}

int main(int argc, char **argv) {
    if (argc == 3 && !strcmp(argv[2], "--busy")) {
        Vault *locked = NULL;
        assert(vault_open(argv[1], &locked) == VAULT_BUSY);
        assert(!locked);
        return 0;
    }
    if (argc == 3 && !strcmp(argv[2], "--reopen")) {
        Vault *reopened = NULL;
        assert(vault_open(argv[1], &reopened) == VAULT_OK);
        vault_close(reopened);
        return 0;
    }
    assert(argc == 2);
    Vault *v = NULL;
    assert(vault_init(argv[1]) == VAULT_OK);
    assert(vault_open(argv[1], &v) == VAULT_OK);
    Principal owner = {"future-account:alice", CAP_VAULT_READ | CAP_VAULT_UPLOAD, 0, 0, {0}, {0}};
    Principal other = {"future-account:bob", CAP_VAULT_READ | CAP_VAULT_UPLOAD, 0, 0, {0}, {0}};
    Principal admin = {"local-admin:1", CAP_VAULT_MANAGE, 0, 0, {0}, {0}};
    unsigned char abc[32], empty[32];
    sha("abc", abc);
    sha("", empty);
    v = resume_and_publish(argv[1], v, &owner, &other, &admin, abc, empty);
    v = pending_limits(argv[1], v, &owner, &admin, empty);
    uint32_t id;
    reservation_access(v, &owner, &admin);
    reservation_review(v, &owner, &admin, &other);
    resume_offsets(v, &owner);
    payload_checks(v, &owner);
    assert(vault_upload_start(v, &owner, 0, empty, "again", "", &id) == VAULT_OK);
    vault_close(v);
    reservation_limits(argv[1], &owner, &other);
    staged_retry(argv[1], &owner);
    puts(
        "PASS: independent upload API, owner/capability checks, resume/retry, out-of-order commits, empty file, global/per-subject limits and administrative cancellation");
    return 0;
}
