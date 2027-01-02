#include "vault.h"
#include "vault_policy.h"
#include "vault_record.h"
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
    if (!*remaining) {
        return 0;
    }
    (*remaining)--;
    return 1;
}
/* A missing file distinguishes rejection before lookup from the later board
 * and publisher checks. No capability, including management, fixes a bad subject. */
static void entry_permissions(Vault *v, const Principal *p, int read, int upload, int manage) {
    VaultResult view = read || manage ? VAULT_NOT_FOUND : VAULT_DENIED;
    VaultResult reservation = upload || manage ? VAULT_NOT_FOUND : VAULT_DENIED;
    VaultResult description = (read && upload) || manage ? VAULT_NOT_FOUND : VAULT_DENIED;
    VaultUpload status = {.id = 77};
    VaultEntry entry = {.id = 88};
    assert(vault_board_check(v, p, "") == (read && upload ? VAULT_OK : VAULT_DENIED));
    assert(vault_board_check(v, p, "-") == (read && upload ? VAULT_INVALID : VAULT_DENIED));
    assert(vault_hide(v, p, 1) == view);
    assert(vault_restore(v, p, 1) == view);
    assert(vault_category(v, p, 1, "Docs") == view);
    assert(vault_description(v, p, 1, "desc") == description);
    assert(vault_ascii(v, p, 1, 1) == (read ? VAULT_NOT_FOUND : VAULT_DENIED));
    assert(vault_reclaim(v, p, 1) == reservation);
    assert(vault_upload_status(v, p, 1, &status) == reservation && status.id == 77);
    assert(vault_upload_cancel(v, p, 1) == reservation);
    assert(vault_upload_finish(v, p, 1, &entry) == (upload ? VAULT_NOT_FOUND : VAULT_DENIED));
    assert(entry.id == 88 && !vault_last_id(v));
}

static void check_protocol(Vault *v, const Principal *p, uint32_t id, VaultResult expected,
                           const char *label) {
    char protocol[12] = "unchanged";
    assert(vault_protocol(v, p, id, protocol) == expected);
    assert(!strcmp(protocol, expected == VAULT_OK ? label : "unchanged"));
}

/* Check authority before disclosing an invalid file number. A manager still
 * needs read access to open a payload. A valid missing ID reaches lookup. */
static void file_number_permissions(Vault *v, const Principal *p) {
    unsigned caps = p ? p->capabilities : 0;
    const uint32_t ids[] = {0, VAULT_ID_MAX, VAULT_ID_MAX + 1, UINT32_MAX};
    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
        uint32_t id = ids[i];
        VaultResult result = id == VAULT_ID_MAX ? VAULT_NOT_FOUND : VAULT_INVALID;
        int curate = caps & (CAP_VAULT_READ | CAP_VAULT_MANAGE);
        int reclaim = caps & (CAP_VAULT_UPLOAD | CAP_VAULT_MANAGE);
        VaultResult view = curate ? result : VAULT_DENIED;
        assert(vault_restore(v, p, id) == view);
        assert(vault_hide(v, p, id) == view);
        assert(vault_category(v, p, id, "Docs") == view);
        assert(vault_reclaim(v, p, id) == (reclaim ? result : VAULT_DENIED));
        check_protocol(v, p, id, caps & CAP_VAULT_READ ? result : VAULT_DENIED, NULL);
    }
    assert(!vault_last_id(v));
}

static void check_entry_permissions(Vault *v) {
    Principal p = {.subject = "local:7"};
    for (unsigned caps = 0; caps < 8; ++caps) {
        p.capabilities = caps;
        file_number_permissions(v, &p);
        entry_permissions(v, &p, caps & CAP_VAULT_READ, caps & CAP_VAULT_UPLOAD,
                          caps & CAP_VAULT_MANAGE);
    }
    file_number_permissions(v, NULL);
    entry_permissions(v, NULL, 0, 0, 0);
    strcpy(p.subject, "bad\nsubject");
    entry_permissions(v, &p, 0, 0, 0);
    p.subject[0] = 0;
    entry_permissions(v, &p, 0, 0, 0);
}

static void check_payload_reads(Vault *v, const Principal *reader, const char *payload,
                                const char *saved) {
    unsigned char block[4];
    size_t count;
    VaultEntry entry = {0};
    assert(vault_info(v, reader, 2, &entry) == VAULT_OK && entry.size > sizeof(block));
    uint32_t end = entry.size;
    assert(vault_read_block(v, reader, 2, end - 1, block, sizeof(block), &count) == VAULT_OK);
    assert(count == 1);
    assert(vault_read_block(v, reader, 2, end, block, sizeof(block), &count) == VAULT_OK);
    assert(count == 0);
    assert(rename(payload, saved) == 0);
    check_protocol(v, reader, 2, VAULT_STORAGE, NULL);
    FILE *short_file = fopen(payload, "wb");
    assert(short_file && fclose(short_file) == 0);
    check_protocol(v, reader, 2, VAULT_STORAGE, NULL);
    entry.id = 0;
    assert(vault_info(v, reader, 2, &entry) == VAULT_STORAGE && entry.id == 0);
    count = 1;
    assert(vault_read_block(v, reader, 2, end + 1, block, sizeof(block), &count) == VAULT_INVALID);
    assert(count == 0);
    count = 1;
    assert(vault_read_block(v, reader, 2, end, block, sizeof(block), &count) == VAULT_STORAGE);
    assert(count == 0);
    assert(remove(payload) == 0 && rename(saved, payload) == 0);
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
    check_protocol(v, reader, 2, VAULT_OK, "UNKNOWN");
    check_payload_reads(v, reader, payload, saved);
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
        for (size_t i = 0; i < count; i++) {
            if (events[i].file == 2 && events[i].action == 'F') {
                deleted++;
            }
        }
    } while (cursor);
    assert(deleted == 1);
    assert(vault_info(v, manager, 1, &copy) == VAULT_OK);
    vault_close(v);
    puts("PASS: copy publication boundary, delete cleanup failure, restart and authorized retry");
}

static void board_group_access(Vault *v, const Principal *manager, const Principal *reader) {
    Principal member = *reader;
    VaultBoard board;
    member.groups = 0x80000000u;
    member.group_high[0] = 0x80000001u;
    member.group_high[1] = 0x80000001u;
    member.group_high[2] = 9;
    const char *groups = "g32+g33+g64+g65+g96+g97+g100";
    assert(vault_board_set(v, manager, "Docs", groups, "none") == VAULT_OK);
    assert(vault_board_get(v, &member, "Docs/sub", &board) == VAULT_OK);
    assert(vault_board_get(v, reader, "Docs/sub", &board) == VAULT_DENIED);
    /* One missing group in any word denies access even with unrelated extra groups. */
    member.groups |= 1;
    assert(vault_board_get(v, &member, "Docs/sub", &board) == VAULT_OK);
    member.groups &= 1;
    assert(vault_board_get(v, &member, "Docs/sub", &board) == VAULT_DENIED);
    member.groups |= UINT32_C(0x80000000);
    for (unsigned i = 0; i < 3; i++) {
        member.group_high[i] &= ~UINT32_C(1);
        assert(vault_board_get(v, &member, "Docs/sub", &board) == VAULT_DENIED);
        member.group_high[i] |= 1;
    }
    member.group_high[2] = 1;
    const char *invalid[] = {"g0", "g101", "g0033", "g33+g033", "g100+g100"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        assert(vault_board_set(v, manager, "Docs", invalid[i], "none") == VAULT_INVALID);
        assert(vault_board_get(v, &member, "Docs/sub", &board) == VAULT_DENIED);
    }
    assert(vault_board_set(v, manager, "Docs", "member", "none") == VAULT_OK);
}

/* Both rules belong to one value. A bad second rule cannot replace the first. */
static void policy_value(void) {
    assert(vault_text_valid("", 0, 1));
    assert(!vault_text_valid("", 0, 0));
    assert(!vault_text_valid("x", 0, 1));
    assert(vault_text_valid("x", SIZE_MAX, 0));
    assert(!vault_text_valid("a\nb", 3, 1));
    const char scalar[] = "\xf0\x9f\x98\x80";
    assert(vault_text_valid(scalar, 4, 0));
    assert(!vault_text_valid(scalar, 3, 1));
    assert(!vault_text_valid("\xf0\x9f\x98", 3, 1));
    assert(!vault_text_valid("\xc2\x9f", 2, 1));

    VaultPolicy policy;
    char text[241];
    Principal member = {0};
    member.level = 2;
    member.group_high[0] = 1;
    assert(vault_policy_parse("-|g033+l02|l3", &policy));
    assert(!policy.name[0]);
    assert(!vault_policy_parse("new|none|g33+g033", &policy));
    vault_policy_format(text, policy.name, policy.read, policy.upload);
    assert(!strcmp(text, "-|g033+l02|l3"));
    assert(vault_acl_allows(&policy.read_acl, &member));
    assert(!vault_acl_allows(&policy.upload_acl, &member));
    member.level = 3;
    member.group_high[0] = 0;
    assert(!vault_acl_allows(&policy.read_acl, &member));
    assert(vault_acl_allows(&policy.upload_acl, &member));
    member.level = 6;
    assert(!vault_acl_allows(&policy.upload_acl, &member));
    assert(vault_policy_parse("|all|none", &policy));
    vault_policy_format(text, policy.name, policy.read, policy.upload);
    assert(!strcmp(text, "-|all|none"));
}

/* Check syntax before opening the catalog, but only interpret ACLs for a manager. */
static void board_policy_inputs(Vault *v, const Principal *manager, const Principal *reader) {
    const char *invalid[] = {
        "-",         "/Docs",        "Docs/",        "Docs//sub",    "Docs/.",
        "Docs/..",   "Docs\\sub",    "Docs|sub",     "Docs:sub",     "a\x7f",
        "a\xc2\x9f", "\xe0\x80\x80", "\xed\xa0\x80", "\xf0\x90\x80", "\xf4\x90\x80\x80"};
    VaultBoard board;
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        assert(vault_board_get(v, reader, invalid[i], &board) == VAULT_INVALID);
    }
    assert(vault_board_get(v, manager, "\xf4\x8f\xbf\xbf", &board) == VAULT_NOT_FOUND);
    assert(vault_board_set(v, manager, "absent/sub", "all", "all") == VAULT_INVALID);
    assert(vault_board_set(v, reader, "Docs", "l6", "g0") == VAULT_DENIED);
    assert(vault_board_set(v, manager, "Docs", "l6", "all") == VAULT_INVALID);
    assert(vault_board_set(v, manager, "Docs", "none", "l1+l1") == VAULT_INVALID);
    assert(vault_board_set(v, manager, "Docs", "none", "all|all") == VAULT_INVALID);
    assert(vault_board_get(v, reader, "Docs", &board) == VAULT_OK);
    assert(!strcmp(board.read, "member") && !strcmp(board.upload, "none"));
}

/** @brief A rejected layout must not partially replace the last accepted event. */
static void board_layout(void) {
    const char *max = "MENU 4294967295 1000000";
    VaultBoardLayout layout = {0};
    assert(vault_layout_parse(max, &layout));
    assert(layout.menu && layout.order == UINT32_MAX && layout.keep == 1000000);
    assert(!vault_layout_parse("BOARD 1 1000001", &layout));
    assert(!vault_layout_parse("BOARD 0 00", &layout));
    char text[VAULT_LAYOUT_SIZE];
    assert(vault_layout_format(text, &layout) && !strcmp(text, max));
    assert(vault_layout_parse("BOARD 0 0", &layout));
    assert(!layout.menu && !layout.order && !layout.keep);
}

/** @brief Only a changed board rule reaches the write guard or the audit log. */
static void check_policy_events(Vault *v, const Principal *manager) {
    unsigned remaining = 1;
    vault_set_guard(v, budget, &remaining);
    assert(vault_board_set(v, manager, "Docs", "member", "none") == VAULT_OK);
    assert(remaining == 1);
    assert(vault_board_set(v, manager, "Docs/sub", "member", "none") == VAULT_OK);
    assert(!remaining);
    assert(vault_board_set(v, manager, "Docs/sub", "all", "none") == VAULT_DENIED);
    assert(vault_board_set(v, manager, "Docs/sub", "member", "none") == VAULT_OK);
    vault_set_guard(v, NULL, NULL);

    uint32_t cursor = 0;
    unsigned matches = 0;
    do {
        VaultEvent events[4];
        size_t count;
        assert(vault_audit(v, manager, cursor, events, &count, &cursor) == VAULT_OK);
        for (size_t i = 0; i < count; i++) {
            if (events[i].action == 'B' && !strncmp(events[i].after, "Docs/sub|", 9)) {
                assert(!events[i].file && events[i].at);
                assert(!strcmp(events[i].actor, manager->subject));
                assert(!strcmp(events[i].after, "Docs/sub|member|none"));
                matches++;
            }
        }
    } while (cursor);
    assert(matches == 1);
}

/* Syntax checks run before index lookup. A valid value still needs an existing board. */
static void board_field_limits(Vault *v, const Principal *reader) {
    char text[82];
    memset(text, 'a', sizeof(text));
    text[81] = 0;
    assert(vault_board_metadata(v, reader, "absent", 'n', text) == VAULT_INVALID);
    text[80] = 0;
    assert(vault_board_metadata(v, reader, "absent", 'n', text) == VAULT_NOT_FOUND);
    assert(vault_board_metadata(v, reader, "absent", 'o', text) == VAULT_INVALID);
    text[79] = 0;
    assert(vault_board_metadata(v, reader, "absent", 'o', text) == VAULT_NOT_FOUND);
    assert(vault_board_metadata(v, reader, "absent", 'n', "\xe3\x81") == VAULT_INVALID);
    assert(vault_board_metadata(v, reader, "absent", 'o', "x\t") == VAULT_INVALID);
    assert(vault_board_metadata(v, reader, "absent", 'i', "x\t") == VAULT_NOT_FOUND);
    assert(vault_board_metadata(v, reader, "absent", 'j', "x") == VAULT_INVALID);
    assert(vault_board_metadata(v, reader, "absent", 'k', "") == VAULT_INVALID);
}

static void board_metadata(const char *root, const Principal *manager, const Principal *reader) {
    Vault *v = NULL;
    assert(vault_open(root, &v) == VAULT_OK);
    assert(vault_board_set(v, manager, "", "all", "none") == VAULT_OK);
    assert(vault_board_set(v, manager, "Docs", "member", "none") == VAULT_OK);
    check_policy_events(v, manager);
    board_policy_inputs(v, manager, reader);
    board_field_limits(v, reader);
    board_group_access(v, manager, reader);
    assert(vault_board_metadata(v, reader, "Docs", 'n', "No") == VAULT_DENIED);
    assert(vault_board_metadata(v, reader, "absent", 'n', "No") == VAULT_NOT_FOUND);
    /* Check syntax before lookup, even when the caller does not manage the board. */
    assert(vault_board_metadata(v, reader, "absent", 'v', "BOARD 4294967295 1000000") ==
           VAULT_NOT_FOUND);
    assert(vault_board_metadata(v, reader, "absent", 'v', "BOARD 4294967296 0") == VAULT_INVALID);
    assert(vault_board_metadata(v, reader, "absent", 'v', "BOARD 1 1000001") == VAULT_INVALID);
    assert(vault_board_metadata(v, reader, "Docs", 'v', "MENU 0 0") == VAULT_DENIED);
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
    /* Updating an ACL must not replace the guide, delegated owner or menu layout. */
    assert(vault_board_set(v, manager, "Docs", "l000", "g033+l2") == VAULT_OK);
    assert(vault_board_set(v, manager, "Docs/sub", "all", "none") == VAULT_OK);
    vault_close(v);

    VaultBoard board;
    assert(vault_open(root, &v) == VAULT_OK);
    assert(vault_board_get(v, manager, "Docs", &board) == VAULT_OK);
    assert(!strcmp(board.read, "l000") && !strcmp(board.upload, "g033+l2"));
    assert(!strcmp(board.display, "Manuals") && !strcmp(board.info, guide));
    assert(!strcmp(board.sigop, reader->subject) && !board.menu);
    assert(vault_board_get(v, manager, "Docs/sub", &board) == VAULT_OK);
    assert(!strcmp(board.read, "all") && !strcmp(board.upload, "none"));
    assert(!strcmp(board.sigop, "other") && board.menu && board.order == 7 && board.keep == 1);
    assert(vault_board_set(v, manager, "Docs", "member", "none") == VAULT_OK);
    assert(vault_board_set(v, manager, "Docs/sub", "member", "none") == VAULT_OK);
    assert(vault_board_metadata(v, reader, "Docs", 'i', "") == VAULT_OK);
    assert(vault_board_get(v, reader, "Docs", &board) == VAULT_OK && !board.info[0]);
    assert(vault_board_metadata(v, manager, "Docs", 'o', "") == VAULT_OK);
    assert(vault_board_metadata(v, reader, "Docs/sub", 'o', "") == VAULT_DENIED);
    vault_close(v);
    puts("PASS: vault delegation, metadata validation, UTF-8 guide limit, restart and clearing");
}

/* Before the first board is defined, search treats "" as an exact category;
 * news treats the same empty path as the entire tree. NULL is unrestricted.
 */
static void flat_filters(Vault *v, const Principal *reader, const Principal *guest) {
    VaultEntry page[8];
    size_t count = 1;
    uint32_t next = 1;
    assert(vault_search(v, guest, UINT32_MAX, "", "-", page, &count, &next) == VAULT_DENIED);
    assert(!count && !next);
    count = 1;
    next = 1;
    assert(vault_news(v, guest, UINT32_MAX, 0, page, &count, &next) == VAULT_DENIED);
    assert(!count && !next);
    assert(vault_news(v, reader, UINT32_MAX, 0, page, &count, &next) == VAULT_INVALID);
    assert(vault_search(v, reader, 0, NULL, NULL, page, &count, &next) == VAULT_INVALID);
    assert(!count && !next);
    assert(vault_search(v, reader, 0, "", "-", page, &count, &next) == VAULT_INVALID);
    assert(vault_search(v, reader, 0, "\n", NULL, page, &count, &next) == VAULT_INVALID);
    assert(vault_search(v, reader, 0, "", "", page, &count, &next) == VAULT_OK);
    assert(!count && !next);
    assert(vault_news_in(v, reader, 0, 0, "", page, &count, &next) == VAULT_OK);
    assert(count == 1 && page[0].id == 1 && !next);
    uint64_t created = page[0].created;
    assert(vault_news_in(v, reader, 1, created, "Docs", page, &count, &next) == VAULT_OK);
    assert(count == 1 && !next);
    assert(vault_news_in(v, reader, 1, created + 1, "Docs", page, &count, &next) == VAULT_OK);
    assert(!count && !next);
    assert(vault_search_field(v, reader, 0, "STAND", NULL, VAULT_SEARCH_NAME, page, &count,
                              &next) == VAULT_OK);
    assert(!count);
    assert(vault_search_field(v, reader, 0, "STAND", NULL, VAULT_SEARCH_DESCRIPTION, page, &count,
                              &next) == VAULT_OK);
    assert(count == 1);
    assert(vault_search(v, reader, 0, "docS", NULL, page, &count, &next) == VAULT_OK);
    assert(count == 1);
}

static void nested_filters(Vault *v, const Principal *manager, const Principal *reader,
                           const char *source) {
    VaultEntry file;
    assert(vault_board_set(v, manager, "Docs/text", "all", "none") == VAULT_OK);
    assert(vault_import_in(v, manager, source, "a.b.Txt", "Case*?", "Docs/text", &file) ==
           VAULT_OK);
    VaultEntry page[8];
    size_t count;
    uint32_t next;
    assert(vault_search(v, reader, 0, "A*.t?T", "Docs", page, &count, &next) == VAULT_OK);
    assert(count == 1 && page[0].id == file.id && !next);
    assert(vault_search(v, reader, 0, "A.B?.TXT", "", page, &count, &next) == VAULT_OK);
    assert(count == 1 && page[0].id == file.id && !next);
    assert(vault_search_field(v, reader, 0, "CASE*?", NULL, VAULT_SEARCH_DESCRIPTION, page, &count,
                              &next) == VAULT_OK);
    assert(count == 1 && page[0].id == file.id);
    assert(vault_search(v, reader, 0, "CASE*?", NULL, page, &count, &next) == VAULT_OK);
    assert(!count && !next);
    assert(vault_news_in(v, reader, file.id, 0, "Doc", page, &count, &next) == VAULT_OK);
    assert(!count && !next);
    assert(vault_news_in(v, reader, file.id, 0, "Docs", page, &count, &next) == VAULT_OK);
    assert(count == 1 && page[0].id == file.id && !next);
    assert(vault_news(v, manager, 0, 0, page, &count, &next) == VAULT_OK);
    assert(count == 8 && next == 12);
    assert(vault_news(v, manager, next, 0, page, &count, &next) == VAULT_OK);
    assert(count == 3 && !next && page[0].id == 12 && page[2].id == file.id);
    puts("PASS: vault search fields, category modes, wildcard names and inclusive news pages");
}

/* A missing index distinguishes checks done before begin() from storage errors. */
static void page_without_index(const Principal *manager, const Principal *reader) {
    VaultBoard boards[8];
    VaultCategory categories[8];
    VaultEvent events[4];
    VaultEntry files[8];
    size_t count = 7;
    uint32_t next = 5;
    assert(vault_boards(NULL, reader, 0, boards, &count, &next) == VAULT_STORAGE);
    assert(!count && !next);
    count = 7;
    next = 5;
    assert(vault_categories(NULL, reader, 1, categories, &count, &next) == VAULT_STORAGE);
    assert(!count && !next);
    count = 7;
    next = 5;
    assert(vault_audit(NULL, manager, 0, events, &count, &next) == VAULT_STORAGE);
    assert(!count && !next);
    count = 7;
    next = 5;
    assert(vault_search(NULL, reader, 0, NULL, NULL, files, &count, &next) == VAULT_INVALID);
    assert(!count && !next);
    assert(vault_search(NULL, reader, 0, "ok", "bad\n", files, &count, &next) == VAULT_INVALID);
    assert(vault_search(NULL, reader, 0, "ok", NULL, files, &count, &next) == VAULT_STORAGE);
    assert(vault_search(NULL, NULL, 0, NULL, NULL, files, &count, &next) == VAULT_DENIED);
    assert(vault_news(NULL, reader, 0, 0, files, &count, &next) == VAULT_STORAGE);
    assert(!count && !next);
}

/** Clear pagination on every rejection, even when permission and cursor both fail. */
static void page_admission(Vault *v, const Principal *manager, const Principal *reader,
                           const Principal *guest) {
    VaultBoard boards[8];
    VaultCategory categories[8];
    VaultEvent events[4];
    VaultEntry files[8];
    size_t count = 1;
    uint32_t next = 1;
    assert(vault_boards(v, guest, UINT32_MAX, boards, &count, &next) == VAULT_DENIED);
    assert(!count && !next);
    count = 1;
    next = 1;
    assert(vault_boards(v, reader, 1025, boards, &count, &next) == VAULT_INVALID);
    assert(!count && !next);
    assert(vault_boards(v, reader, 1024, boards, &count, &next) == VAULT_OK);
    assert(!count && !next);
    count = 1;
    next = 1;
    assert(vault_categories(v, guest, UINT32_MAX, categories, &count, &next) == VAULT_DENIED);
    assert(!count && !next);
    assert(vault_categories(v, reader, VAULT_ID_MAX, categories, &count, &next) == VAULT_OK);
    assert(!count && !next);
    count = 1;
    next = 1;
    assert(vault_audit(v, reader, UINT32_MAX, events, &count, &next) == VAULT_DENIED);
    assert(!count && !next);
    count = 1;
    next = 1;
    assert(vault_audit(v, manager, VAULT_ID_MAX + 1, events, &count, &next) == VAULT_INVALID);
    assert(!count && !next);
    assert(vault_audit(v, manager, VAULT_ID_MAX, events, &count, &next) == VAULT_OK);
    assert(!count && !next);
    count = 1;
    next = 1;
    assert(vault_list(v, reader, VAULT_ID_MAX + 1, files, &count, &next) == VAULT_INVALID);
    assert(!count && !next);
    assert(vault_list(v, reader, VAULT_ID_MAX, files, &count, &next) == VAULT_OK);
    assert(!count && !next);
}

static void default_board(Vault *v, const Principal *reader) {
    VaultBoard page[8], detail;
    Principal member = *reader;
    member.capabilities |= CAP_VAULT_UPLOAD;
    size_t count;
    uint32_t next;
    assert(vault_boards(v, &member, 0, page, &count, &next) == VAULT_OK);
    assert(count == 1 && !next && !page[0].name[0] && page[0].can_upload);
    assert(!strcmp(page[0].read, "member") && !strcmp(page[0].upload, "member"));
    assert(vault_boards(v, &member, 1, page, &count, &next) == VAULT_OK && !count && !next);
    assert(vault_board_get(v, &member, "", &detail) == VAULT_OK);
    assert(!strcmp(detail.read, "member") && !strcmp(detail.upload, "member"));
    assert(vault_board_get(v, &member, "missing", &detail) == VAULT_NOT_FOUND);
}

/* A board cursor counts positions in the sorted catalog, including denied rows.
 * Pages expose a summary only. The detail request carries SIGOP and layout data. */
static void board_pages(Vault *v, const Principal *manager, const Principal *reader) {
    VaultBoard page[8], detail;
    size_t count;
    uint32_t next;
    memset(page, 0xff, sizeof(page));
    assert(vault_boards(v, reader, 0, page, &count, &next) == VAULT_OK);
    assert(count == 8 && next == 10 && !*page[0].name);
    assert(!strcmp(page[1].name, "Docs") && !strcmp(page[1].display, "Manuals"));
    assert(!strcmp(page[2].name, "folder0") && !strcmp(page[3].name, "folder2"));
    assert(!strcmp(page[7].name, "folder6") && !page[7].can_upload);
    assert(vault_boards(v, reader, next, page, &count, &next) == VAULT_OK);
    assert(count == 4 && !next && !strcmp(page[0].name, "folder7"));
    assert(!strcmp(page[3].name, "Docs/sub") && !strcmp(page[3].read, "member"));
    assert(!strcmp(page[3].upload, "none") && !page[3].can_upload);
    assert(!page[3].menu && !page[3].order && !page[3].sigop[0] && !page[3].info[0]);
    assert(vault_board_get(v, reader, page[3].name, &detail) == VAULT_OK);
    assert(detail.menu && detail.order == 7 && !strcmp(detail.sigop, "other"));
    /* A rejected detail must not retain fields from the previous board.
     * A malformed path is rejected before consulting the catalog. */
    VaultBoard empty;
    memset(&empty, 0, sizeof(empty));
    assert(vault_board_get(v, reader, "folder1", &detail) == VAULT_DENIED);
    assert(!memcmp(&detail, &empty, sizeof(detail)));
    memset(&detail, 0xff, sizeof(detail));
    assert(vault_board_get(v, reader, "missing", &detail) == VAULT_DENIED);
    assert(!memcmp(&detail, &empty, sizeof(detail)));
    memset(&detail, 0xff, sizeof(detail));
    assert(vault_board_get(v, manager, "missing", &detail) == VAULT_NOT_FOUND);
    assert(!memcmp(&detail, &empty, sizeof(detail)));
    detail.order = 77;
    assert(vault_board_get(v, reader, "../Docs", &detail) == VAULT_INVALID);
    assert(detail.order == 77);
    Principal admin = *manager;
    admin.capabilities |= CAP_VAULT_UPLOAD;
    assert(vault_board_check(v, &admin, "folder1") == VAULT_OK);
    assert(vault_board_check(v, &admin, "Docs/sub") == VAULT_DENIED);
    assert(vault_board_check(v, &admin, "missing") == VAULT_DENIED);
    assert(vault_boards(v, &admin, 0, page, &count, &next) == VAULT_OK);
    assert(count == 8 && next == 9 && !strcmp(page[3].name, "folder1") && page[3].can_upload);
    assert(vault_boards(v, &admin, next, page, &count, &next) == VAULT_OK);
    assert(count == 5 && !next && !strcmp(page[4].name, "Docs/sub") && !page[4].can_upload);
    for (size_t i = 0; i < count; i++) {
        assert(!page[i].can_manage && !page[i].locked && !page[i].keep);
        assert(!page[i].sigop[0] && !page[i].info[0]);
    }
    assert(vault_board_get(v, &admin, "Docs/sub", &detail) == VAULT_OK);
    assert(detail.can_manage && !detail.can_upload && detail.menu && detail.order == 7);
}

/* Lists share catalog order but never grants. A second handle appends records
 * between reads so replay must also observe additions and priority changes. */
static void board_order_changes(const char *root, const Principal *manager,
                                const Principal *reader) {
    char dir[4096];
    int n = snprintf(dir, sizeof(dir), "%s/order", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *v = NULL;
    Vault *other = NULL;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    assert(vault_board_set(v, manager, "", "all", "all") == VAULT_OK);
    assert(vault_board_set(v, manager, "first", "all", "none") == VAULT_OK);
    assert(vault_board_set(v, manager, "second", "all", "none") == VAULT_OK);
    VaultBoard page[8];
    size_t count;
    uint32_t next;
    assert(vault_boards(v, reader, 0, page, &count, &next) == VAULT_OK);
    assert(count == 3 && !next && !strcmp(page[1].name, "first"));
    assert(vault_open(dir, &other) == VAULT_OK);
    const char *last = "BOARD 4294967295 0";
    assert(vault_board_metadata(other, manager, "first", 'v', last) == VAULT_OK);
    assert(vault_boards(v, reader, 0, page, &count, &next) == VAULT_OK);
    assert(count == 3 && !strcmp(page[2].name, "first"));
    assert(vault_board_set(other, manager, "third", "all", "none") == VAULT_OK);
    assert(vault_boards(v, reader, 0, page, &count, &next) == VAULT_OK);
    assert(count == 4 && !strcmp(page[2].name, "third") && !strcmp(page[3].name, "first"));
    assert(vault_board_metadata(v, manager, "second", 'v', last) == VAULT_OK);
    assert(vault_boards(v, reader, 0, page, &count, &next) == VAULT_OK);
    assert(count == 4 && !strcmp(page[2].name, "first") && !strcmp(page[3].name, "second"));
    assert(vault_board_set(other, manager, "third", "none", "none") == VAULT_OK);
    assert(vault_boards(v, reader, 0, page, &count, &next) == VAULT_OK);
    assert(count == 3 && !strcmp(page[1].name, "first"));
    assert(vault_boards(v, manager, 0, page, &count, &next) == VAULT_OK);
    assert(count == 4 && !strcmp(page[1].name, "third"));
    /* Insert out of display and catalog order through a second handle. */
    assert(vault_board_set(other, manager, "First", "none", "none") == VAULT_OK);
    assert(vault_board_set(other, manager, "first/sub", "all", "none") == VAULT_OK);
    VaultBoard board;
    assert(vault_board_get(v, reader, "First", &board) == VAULT_DENIED);
    assert(vault_board_get(v, reader, "first/sub", &board) == VAULT_OK);
    assert(vault_board_set(other, manager, "first", "none", "none") == VAULT_OK);
    assert(vault_board_get(v, reader, "first/sub", &board) == VAULT_DENIED);
    assert(vault_board_set(other, manager, "First", "all", "none") == VAULT_OK);
    vault_close(v);
    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_board_get(v, reader, "First", &board) == VAULT_OK);
    assert(vault_board_get(v, reader, "first/sub", &board) == VAULT_DENIED);
    vault_close(other);
    vault_close(v);
}

/* Parent permissions are live, even after interleaved registration and replay. */
static void board_ancestry(const char *root, const Principal *manager, const Principal *reader) {
    char dir[4096];
    int n = snprintf(dir, sizeof(dir), "%s/ancestry", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *v = NULL;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    Principal uploader = *reader;
    uploader.capabilities |= CAP_VAULT_UPLOAD;
    const char *leaf = "A/B/C";
    VaultBoard board;
    assert(vault_board_set(v, manager, "", "all", "none") == VAULT_OK);
    assert(vault_board_set(v, manager, "A", "all", "none") == VAULT_OK);
    assert(vault_board_set(v, manager, "AB", "none", "none") == VAULT_OK);
    assert(vault_board_set(v, manager, "A/B", "all", "none") == VAULT_OK);
    assert(vault_board_set(v, manager, "A/BB", "none", "none") == VAULT_OK);
    assert(vault_board_set(v, manager, leaf, "all", "all") == VAULT_OK);
    assert(vault_board_check(v, &uploader, leaf) == VAULT_OK);
    assert(vault_board_set(v, manager, "A", "none", "none") == VAULT_OK);
    assert(vault_board_get(v, reader, leaf, &board) == VAULT_DENIED);
    vault_close(v);

    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_board_check(v, &uploader, leaf) == VAULT_DENIED);
    assert(vault_board_get(v, manager, leaf, &board) == VAULT_OK);
    assert(vault_board_set(v, manager, "A", "all", "none") == VAULT_OK);
    assert(vault_password(v, manager, "A/B", "fixture key") == VAULT_OK);
    assert(vault_board_check(v, &uploader, leaf) == VAULT_DENIED);
    uint32_t id, revision;
    assert(vault_unlock(v, &uploader, "A/B", "fixture key", &id, &revision) == VAULT_OK);
    assert(id == 4 && revision);
    uploader.vault_grants[id] = revision;
    assert(vault_board_check(v, &uploader, leaf) == VAULT_OK);
    assert(vault_board_set(v, manager, "", "none", "none") == VAULT_OK);
    assert(vault_board_check(v, &uploader, leaf) == VAULT_DENIED);
    vault_close(v);
}

/* An inherited SIGOP grant is not a global upload capability. The same
 * handle must reflect a change of capabilities on the next request. */
static void delegated_listing(Vault *v, const Principal *reader) {
    VaultBoard page[8], detail;
    size_t count;
    uint32_t next;
    Principal uploader = *reader;
    uploader.capabilities |= CAP_VAULT_UPLOAD;
    assert(vault_boards(v, &uploader, 0, page, &count, &next) == VAULT_OK);
    assert(count == 3 && !next);
    for (size_t i = 0; i < count; i++) {
        assert(page[i].can_upload && !page[i].can_manage && !page[i].sigop[0]);
        assert(vault_board_get(v, &uploader, page[i].name, &detail) == VAULT_OK);
        assert(detail.can_manage && !detail.can_upload);
        assert(vault_board_check(v, &uploader, page[i].name) == VAULT_OK);
    }
    uploader.capabilities &= ~CAP_VAULT_UPLOAD;
    assert(vault_boards(v, &uploader, 0, page, &count, &next) == VAULT_OK);
    assert(count == 3 && !next && !page[0].can_upload && !page[1].can_upload &&
           !page[2].can_upload);
    assert(vault_board_get(v, &uploader, "A/BB", &detail) == VAULT_DENIED);
    assert(!detail.name[0] && !detail.can_manage && !detail.sigop[0]);
}

/* A delegate can distinguish a missing descendant from a hidden board.
 * Neither that knowledge nor the closest registered parent is an upload target. */
static void missing_descendants(Vault *v, const Principal *reader, VaultResult expected) {
    Principal member = *reader;
    member.capabilities |= CAP_VAULT_UPLOAD;
    VaultBoard detail;
    const char *paths[] = {"A/B/gap/child", "A/B/C/gap/child", "A/BB/gap/child", "AB/gap"};
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        memset(&detail, 0xff, sizeof(detail));
        VaultResult result = i < 2 ? expected : VAULT_DENIED;
        assert(vault_board_get(v, &member, paths[i], &detail) == result);
        assert(!*detail.name && !*detail.info && !*detail.sigop && !*detail.display);
        assert(!detail.can_manage && !detail.can_upload && !detail.locked);
        assert(vault_board_check(v, &member, paths[i]) == VAULT_DENIED);
    }
}

/* Only a grant above the target permits changing that board's own SIGOP. */
static void board_delegation(const char *root, const Principal *manager, const Principal *reader) {
    char dir[4096];
    int n = snprintf(dir, sizeof(dir), "%s/delegation", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *v = NULL;
    VaultBoard board;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    const char *names[] = {"", "A", "A/B", "A/BB", "A/B/C", "AB", "A/B/C/D"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        assert(vault_board_set(v, manager, names[i], "none", "none") == VAULT_OK);
    }
    const char *leaf = "A/B/C/D";
    assert(vault_board_metadata(v, manager, "A/B", 'o', reader->subject) == VAULT_OK);
    assert(vault_board_get(v, reader, leaf, &board) == VAULT_OK && board.can_manage);
    delegated_listing(v, reader);
    missing_descendants(v, reader, VAULT_NOT_FOUND);
    assert(vault_board_get(v, reader, "A/BB", &board) == VAULT_DENIED);
    assert(vault_board_get(v, reader, "A", &board) == VAULT_DENIED);
    assert(vault_board_metadata(v, reader, "A/B", 'o', "other") == VAULT_DENIED);
    assert(vault_board_metadata(v, reader, leaf, 'o', reader->subject) == VAULT_OK);
    assert(vault_board_set(v, reader, "A/B/new", "none", "none") == VAULT_OK);
    assert(vault_board_set(v, reader, "A/BB/new", "none", "none") == VAULT_DENIED);
    vault_close(v);

    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_board_metadata(v, reader, leaf, 'o', "other") == VAULT_OK);
    missing_descendants(v, reader, VAULT_NOT_FOUND);
    assert(vault_board_get(v, reader, leaf, &board) == VAULT_OK && board.can_manage);
    assert(vault_board_metadata(v, manager, "A/B", 'o', "") == VAULT_OK);
    missing_descendants(v, reader, VAULT_DENIED);
    assert(vault_board_get(v, reader, leaf, &board) == VAULT_DENIED);
    assert(vault_board_metadata(v, reader, leaf, 'o', "other") == VAULT_DENIED);
    assert(vault_board_metadata(v, manager, "", 'o', reader->subject) == VAULT_OK);
    assert(vault_board_metadata(v, reader, "", 'o', "other") == VAULT_DENIED);
    assert(vault_board_metadata(v, reader, "AB", 'o', "other") == VAULT_OK);
    assert(vault_board_get(v, reader, leaf, &board) == VAULT_OK && board.can_manage);
    vault_close(v);
}

/* The publication retains the original publisher. The following COPY and
 * category changes must identify the delegated operator, even after replay. */
static void check_copy_actors(Vault *v, const Principal *manager, const Principal *delegate,
                              const VaultEntry *original, uint32_t copy_id) {
    const char *values[] = {NULL, "COPY", "To/menu", "To/sub"};
    VaultEvent events[4];
    uint32_t cursor = 0;
    unsigned seen = 0;
    do {
        size_t count;
        assert(vault_audit(v, manager, cursor, events, &count, &cursor) == VAULT_OK);
        for (size_t i = 0; i < count; i++) {
            const VaultEvent *event = &events[i];
            if (event->action != 'Q' && event->action != 'C' &&
                !(event->action == 'A' && event->file == copy_id)) {
                continue;
            }
            assert(seen < 4 && event->action == "AQCC"[seen]);
            assert(event->file == (seen < 2 ? copy_id : original->id));
            if (seen == 0) {
                assert(!strcmp(event->actor, original->publisher) &&
                       event->at == original->created);
            } else {
                assert(!strcmp(event->actor, delegate->subject) && event->at > 0);
                assert(!strcmp(event->after, values[seen]));
            }
            seen++;
        }
    } while (cursor);
    assert(seen == 4);
}

/* Administrative import needs an existing destination, not upload permission.
 * A menu is still ineligible for live uploads and copies, even for a manager. */
static void destination_modes(Vault *v, const char *source, const Principal *manager, uint32_t id) {
    Principal admin = *manager;
    admin.capabilities |= CAP_VAULT_READ | CAP_VAULT_UPLOAD;
    uint32_t last = vault_last_id(v);
    unsigned char digest[32] = {0};
    VaultEntry entry = {0};
    const char *blocked[] = {"missing", "To/menu"};
    for (size_t i = 0; i < sizeof(blocked) / sizeof(blocked[0]); i++) {
        uint32_t upload = 99;
        assert(vault_board_check(v, &admin, blocked[i]) == VAULT_DENIED);
        assert(vault_upload_start_in(v, &admin, 1, digest, "test", "", blocked[i], &upload) ==
               VAULT_DENIED);
        assert(!upload);
        assert(vault_copy(v, &admin, id, blocked[i], &entry) == VAULT_DENIED);
        assert(!entry.id && vault_last_id(v) == last);
    }
    assert(vault_import_in(v, &admin, source, "test", "", "missing", &entry) == VAULT_INVALID);
    assert(!entry.id && vault_last_id(v) == last);
    assert(vault_import_in(v, &admin, source, "test", "", "To/menu", &entry) == VAULT_OK);
    assert(entry.id == last + 1 && !strcmp(entry.category, "To/menu"));
    assert(vault_board_check(v, &admin, "To/sub") == VAULT_OK);
    assert(vault_copy(v, &admin, id, "To/sub", &entry) == VAULT_OK);
    assert(entry.id == last + 2 && !strcmp(entry.category, "To/sub"));
}

/* A successful preflight is not a reservation. Changes from another handle
 * must apply at upload start, and denial must leave both the ID and lock free. */
static void destination_recheck(Vault *v, const char *dir, const Principal *manager) {
    Vault *other = NULL;
    assert(vault_open(dir, &other) == VAULT_OK);
    Principal admin = *manager;
    admin.capabilities |= CAP_VAULT_READ | CAP_VAULT_UPLOAD;
    const char *target = "Too";
    uint32_t last = vault_last_id(v);
    uint32_t upload = 99;
    unsigned char digest[32] = {0};
    assert(vault_board_check(v, &admin, target) == VAULT_OK);
    assert(vault_board_metadata(other, manager, target, 'v', "MENU 7 1") == VAULT_OK);
    assert(vault_upload_start_in(v, &admin, 1, digest, "test", "", target, &upload) ==
           VAULT_DENIED);
    assert(!upload && vault_last_id(v) == last);
    assert(vault_board_check(v, &admin, target) == VAULT_DENIED);
    assert(vault_board_metadata(other, manager, target, 'v', "BOARD 0 0") == VAULT_OK);
    assert(vault_board_check(v, &admin, target) == VAULT_OK);
    assert(vault_upload_start_in(v, &admin, 1, digest, "test", "", target, &upload) == VAULT_OK);
    assert(upload == last + 1);
    assert(vault_upload_cancel(other, &admin, upload) == VAULT_OK);
    vault_close(other);
}

/* The original now resides in To/sub. Reuse authority only within
 * one operation, never after changing the parent SIGOP or file category. */
static void same_board_copy(Vault *v, const Principal *manager, const Principal *reader,
                            uint32_t id) {
    const char *target = "To/sub";
    VaultEntry copy = {0};
    uint32_t last = vault_last_id(v);
    assert(vault_copy(v, reader, id, target, &copy) == VAULT_DENIED);
    assert(vault_category(v, reader, id, target) == VAULT_DENIED);
    assert(vault_board_metadata(v, manager, "To", 'o', reader->subject) == VAULT_OK);
    assert(vault_category(v, reader, id, target) == VAULT_OK);
    assert(vault_copy(v, reader, id, target, &copy) == VAULT_OK);
    assert(copy.id == last + 1 && !strcmp(copy.category, target));

    /* Recategorization can put a file in a menu. It still cannot be copied there. */
    assert(vault_category(v, reader, copy.id, "To/menu") == VAULT_OK);
    assert(vault_copy(v, reader, copy.id, "To/menu", &copy) == VAULT_DENIED);
    assert(vault_board_metadata(v, manager, "To", 'o', "") == VAULT_OK);
    assert(vault_copy(v, reader, id, target, &copy) == VAULT_DENIED);
    assert(copy.id == last + 1 && vault_last_id(v) == copy.id);
}

/* A flat vault can acquire a catalog after a file and a reservation exist.
 * An inherited grant can recover both but cannot create the missing board. */
static void legacy_destination(const char *root, const char *source, const Principal *manager,
                               const Principal *reader) {
    char dir[4096];
    int n = snprintf(dir, sizeof(dir), "%s/legacy-target", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *v = NULL;
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    Principal owner = *reader;
    owner.capabilities |= CAP_VAULT_UPLOAD;
    const char *path = "Old/sub";
    VaultEntry file, out;
    unsigned char digest[32] = {0}, byte = 7;
    uint32_t id, end;
    assert(vault_import_in(v, manager, source, "old", "", path, &file) == VAULT_OK);
    assert(vault_upload_start_in(v, &owner, 2, digest, "part", "", path, &id) == VAULT_OK);
    assert(vault_info(v, &owner, file.id, &out) == VAULT_OK);
    assert(vault_upload_write(v, &owner, id, 0, &byte, 1, &end) == VAULT_OK && end == 1);
    assert(vault_board_set(v, manager, "", "none", "none") == VAULT_OK);
    assert(vault_board_set(v, manager, "Old", "none", "none") == VAULT_OK);
    assert(vault_info(v, &owner, file.id, &out) == VAULT_NOT_FOUND);
    assert(vault_upload_write(v, &owner, id, 1, &byte, 1, &end) == VAULT_DENIED && !end);
    assert(vault_board_metadata(v, manager, "Old", 'o', owner.subject) == VAULT_OK);
    assert(vault_info(v, &owner, file.id, &out) == VAULT_OK);
    assert(vault_board_check(v, &owner, path) == VAULT_DENIED);
    assert(vault_upload_write(v, &owner, id, 1, &byte, 1, &end) == VAULT_OK && end == 2);
    assert(vault_upload_cancel(v, &owner, id) == VAULT_OK);
    vault_close(v);
}

/* Copy and recategorization require authority at both ends. A missing
 * destination has different precedence in the two public operations. */
static void board_destinations(const char *root, const char *source, const Principal *manager,
                               const Principal *reader) {
    char dir[4096];
    int n = snprintf(dir, sizeof(dir), "%s/destinations", root);
    assert(n > 0 && (size_t)n < sizeof(dir));
    Vault *v = NULL;
    VaultEntry file, copy = {0};
    assert(vault_init(dir) == VAULT_OK && vault_open(dir, &v) == VAULT_OK);
    const char *names[] = {"", "From", "From/sub", "To", "To/sub", "Too", "To/menu"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        assert(vault_board_set(v, manager, names[i], "none", "none") == VAULT_OK);
    }
    assert(vault_board_metadata(v, manager, "To/menu", 'v', "MENU 7 1") == VAULT_OK);
    assert(vault_import_in(v, manager, source, "original", "", "From/sub", &file) == VAULT_OK);
    assert(vault_copy(v, manager, 99, "missing", &copy) == VAULT_NOT_FOUND);
    assert(vault_category(v, manager, 99, "missing") == VAULT_INVALID);
    assert(vault_copy(v, manager, file.id, "missing", &copy) == VAULT_DENIED);
    assert(vault_copy(v, manager, file.id, "To/menu", &copy) == VAULT_DENIED);
    assert(vault_board_metadata(v, manager, "To", 'o', reader->subject) == VAULT_OK);
    assert(vault_copy(v, reader, file.id, "To/sub", &copy) == VAULT_DENIED);
    assert(vault_category(v, reader, file.id, "To/sub") == VAULT_DENIED);
    assert(vault_board_metadata(v, manager, "From", 'o', reader->subject) == VAULT_OK);
    assert(vault_copy(v, reader, file.id, "Too", &copy) == VAULT_DENIED);
    assert(vault_category(v, reader, file.id, "Too") == VAULT_DENIED);
    assert(vault_copy(v, reader, file.id, "To/menu", &copy) == VAULT_DENIED);
    assert(!copy.id);
    assert(vault_copy(v, reader, file.id, "To/sub", &copy) == VAULT_OK);
    assert(copy.id == file.id + 1 && !strcmp(copy.category, "To/sub"));
    /* Moving an existing entry does not start an upload. */
    assert(vault_category(v, reader, file.id, "To/menu") == VAULT_OK);
    assert(vault_category(v, reader, file.id, "To/sub") == VAULT_OK);
    assert(vault_board_metadata(v, manager, "To", 'o', "") == VAULT_OK);
    assert(vault_copy(v, reader, copy.id, "From/sub", &copy) == VAULT_DENIED);
    assert(vault_category(v, reader, file.id, "From/sub") == VAULT_DENIED);
    vault_close(v);
    assert(vault_open(dir, &v) == VAULT_OK);
    check_copy_actors(v, manager, reader, &file, file.id + 1);
    destination_modes(v, source, manager, file.id);
    destination_recheck(v, dir, manager);
    same_board_copy(v, manager, reader, file.id);
    vault_close(v);
}

/* Docs/sub was registered third but its menu order puts it last, at position 13. */
static void board_page_grants(Vault *v, const Principal *manager, const Principal *reader) {
    Principal member = *reader;
    uint32_t id, revision, next;
    VaultBoard page[8], detail;
    size_t count;
    assert(vault_password(v, manager, "Docs/sub", "sample entry") == VAULT_OK);
    char too_long[130];
    memset(too_long, 'x', sizeof(too_long) - 1);
    too_long[sizeof(too_long) - 1] = 0;
    assert(vault_password(v, manager, "Docs/sub", "short") == VAULT_INVALID);
    assert(vault_password(v, manager, "Docs/sub", too_long) == VAULT_INVALID);
    id = revision = 0;
    assert(vault_unlock(v, &member, "Docs/sub", too_long, &id, &revision) == VAULT_DENIED);
    assert(vault_unlock(v, &member, "Docs/sub", "Sample entry", &id, &revision) == VAULT_DENIED);
    assert(!id && !revision);
    assert(vault_unlock(v, &member, "Docs/sub", "sample entry", &id, &revision) == VAULT_OK);
    assert(id == 3 && revision);
    /* Replacing the rules neither invalidates nor bypasses an existing password. */
    assert(vault_board_set(v, manager, "Docs/sub", "all", "none") == VAULT_OK);
    member.vault_grants[13] = revision;
    assert(vault_boards(v, &member, 10, page, &count, &next) == VAULT_OK);
    assert(count == 3 && !next && !strcmp(page[2].name, "folder9"));
    assert(vault_board_get(v, &member, "Docs/sub", &detail) == VAULT_DENIED);
    member.vault_grants[13] = 0;
    member.vault_grants[id] = revision;
    assert(vault_boards(v, &member, 10, page, &count, &next) == VAULT_OK);
    assert(count == 4 && !next && !strcmp(page[3].name, "Docs/sub"));
    assert(vault_board_get(v, &member, "Docs/sub", &detail) == VAULT_OK && detail.locked);
    assert(vault_board_set(v, manager, "Docs/sub", "member", "none") == VAULT_OK);
    /* A revoked grant and a failed check cannot silently become a current grant. */
    const uint32_t previous = revision;
    assert(vault_password(v, manager, "Docs/sub", "second fixture") == VAULT_OK);
    assert(vault_board_get(v, &member, "Docs/sub", &detail) == VAULT_DENIED);
    assert(vault_unlock(v, &member, "Docs/sub", "sample entry", &id, &revision) == VAULT_DENIED);
    assert(id == 3 && revision == previous);
    assert(vault_unlock(v, &member, "Docs/sub", "second fixture", &id, &revision) == VAULT_OK);
    assert(id == 3 && revision > previous);
    member.vault_grants[id] = revision;
    assert(vault_board_get(v, &member, "Docs/sub", &detail) == VAULT_OK && detail.locked);
    assert(vault_password(v, manager, "Docs/sub", "") == VAULT_OK);
    const uint32_t removed = revision;
    assert(vault_unlock(v, &member, "Docs/sub", "sample entry", &id, &revision) == VAULT_NOT_FOUND);
    assert(id == 3 && revision == removed);
}

/** Audit cursors are one-based event numbers. A page of four is independent
 * of the eight-row board listing, even when all the events are board edits. */
static void audit_pages(const char *root, const Principal *manager, const Principal *reader) {
    char dir[3600];
    snprintf(dir, sizeof(dir), "%s/audit-pages", root);
    assert(vault_init(dir) == VAULT_OK);
    Vault *v = NULL;
    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_board_set(v, manager, "", "all", "none") == VAULT_OK);
    for (unsigned i = 1; i <= 8; i++) {
        char name[16];
        snprintf(name, sizeof(name), "board%u", i);
        assert(vault_board_set(v, manager, name, "all", "none") == VAULT_OK);
    }
    vault_close(v);
    assert(vault_open(dir, &v) == VAULT_OK);

    _Static_assert(VAULT_AUDIT_PAGE_ENTRIES == 4, "four events per audit page");
    _Static_assert(VAULT_PAGE_ENTRIES == 8, "eight entries per catalog page");
    VaultEvent events[VAULT_AUDIT_PAGE_ENTRIES + 1] = {0};
    events[4].sequence = UINT32_MAX;
    uint32_t cursor = 0;
    size_t count;
    for (uint32_t first = 1; first <= 9; first += 4) {
        assert(vault_audit(v, manager, cursor, events, &count, &cursor) == VAULT_OK);
        assert(count == (first == 9 ? 1u : 4u));
        assert(cursor == (first == 9 ? 0 : first + 4));
        assert(events[4].sequence == UINT32_MAX);
        for (size_t i = 0; i < count; i++) {
            assert(events[i].sequence == first + i && events[i].action == 'B');
        }
    }
    cursor = 5;
    assert(vault_audit(v, reader, cursor, events, &count, &cursor) == VAULT_DENIED);
    assert(!count && !cursor);
    assert(vault_audit(v, manager, 6, events, &count, &cursor) == VAULT_OK);
    assert(count == 4 && !cursor && events[0].sequence == 6 && events[3].sequence == 9);
    assert(vault_audit(v, manager, 10, events, &count, &cursor) == VAULT_OK);
    assert(!count && !cursor);
    vault_close(v);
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
    board_pages(v, manager, reader);
    board_page_grants(v, manager, reader);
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
        check_protocol(v, reader, id, VAULT_NOT_FOUND, NULL);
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
    nested_filters(v, manager, reader, source);
    vault_close(v);
    puts("PASS: vault category counts, first visible file, board permissions and page cursor");
}

/* Rejection before the index write must release the unpublished number
 * for both import and copy. The source must remain available for retry. */
static void payload_publication(const char *root, const char *source, const Principal *manager) {
    char dir[3600], path[4096];
    snprintf(dir, sizeof(dir), "%s/publication", root);
    assert(vault_init(dir) == VAULT_OK);
    Vault *v = NULL;
    assert(vault_open(dir, &v) == VAULT_OK);
    VaultEntry entry = {.id = 99};
    unsigned remaining = 0;
    vault_set_guard(v, budget, &remaining);
    assert(vault_import(v, manager, source, "a", "", &entry) == VAULT_DENIED);
    assert(!vault_last_id(v) && entry.id == 99);
    snprintf(path, sizeof(path), "%s/00000001.bin", dir);
    assert(!fopen(path, "rb"));
    vault_close(v);

    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_info(v, manager, 1, &entry) == VAULT_NOT_FOUND);
    assert(vault_import(v, manager, source, "b", "", &entry) == VAULT_OK);
    assert(entry.id == 1 && entry.size);
    VaultEntry copy = {.id = 99};
    vault_set_guard(v, budget, &remaining);
    assert(vault_copy(v, manager, 1, "", &copy) == VAULT_STORAGE);
    assert(vault_last_id(v) == 1 && copy.id == 99);
    vault_set_guard(v, NULL, NULL);
    assert(vault_copy(v, manager, 1, "", &copy) == VAULT_OK);
    assert(copy.id == 2 && !memcmp(entry.sha256, copy.sha256, sizeof(copy.sha256)));

    FILE *file = fopen(path, "r+b");
    assert(file);
    int first = fgetc(file);
    assert(first != EOF && !fseek(file, 0, SEEK_SET));
    assert(fputc(first ^ 1, file) != EOF && !fclose(file));
    assert(vault_copy(v, manager, 1, "", &copy) == VAULT_STORAGE);
    assert(vault_last_id(v) == 2 && copy.id == 2);
    assert(vault_copy(v, manager, 2, "", &copy) == VAULT_OK && copy.id == 3);
    vault_close(v);
    puts("PASS: import and copy discard rejected payloads without consuming a file ID");
}

/* Account for every pending outcome even when testing a different upload. */
static void record_budget(void) {
    unsigned char row[VAULT_RECORD_BYTES] = {0};
    for (const char *tag = "Rr"; *tag; tag++) {
        row[0] = (unsigned char)*tag;
        size_t cost = vault_record_slots(row, 1);
        assert(cost == 2);
        assert(vault_quota_events(10, 7, 1, cost));
        assert(!vault_quota_events(10, 8, 1, cost));
    }
    for (const char *tag = "PX"; *tag; tag++) {
        row[0] = (unsigned char)*tag;
        assert(vault_record_slots(row, 0) == 1);
        assert(vault_record_slots(row, 1) == 0);
    }
    row[0] = 'a';
    assert(vault_record_slots(row, 1) == 1);
    char guide[VAULT_GUIDE_COPY_BYTES + 2];
    memset(guide, 'g', sizeof(guide));
    guide[sizeof(guide) - 1] = 0;
    assert(vault_metadata_slots('i', guide) == 4);
    assert(vault_metadata_slots('i', guide + 1) == 3);
    assert(vault_metadata_slots('i', "") == 2);
    assert(vault_metadata_slots('v', "MENU 0 0") == 1);
}

/* The caller supplies the sequence and decoded tag. Validate the rest before replay. */
static void file_event_replay(void) {
    VaultEvent input = {.file = 2, .action = 'N', .actor = "writer", .after = "new.txt"};
    unsigned char row[VAULT_RECORD_BYTES];
    vault_record_event(row, &input);
    assert(vault_record_seal(row));
    VaultEvent decoded = {.action = 'N'};
    assert(vault_record_read_file_event(row, &decoded, 2));
    assert(decoded.file == 2 && !strcmp(decoded.actor, "writer"));
    assert(!strcmp(decoded.after, "new.txt"));
    decoded = (VaultEvent){.action = 'N'};
    assert(!vault_record_read_file_event(row, &decoded, 1));
    decoded = (VaultEvent){.action = 'E'};
    assert(!vault_record_read_file_event(row, &decoded, 2));
    row[VAULT_PAYLOAD_BYTES] ^= 1;
    decoded = (VaultEvent){.action = 'N'};
    assert(!vault_record_read_file_event(row, &decoded, 2));
}

static void quota_policy(void) {
    assert(vault_quota_events(0, 0, 0, 0));
    assert(!vault_quota_events(0, 0, 1, 0));
    assert(vault_quota_events(VAULT_ID_MAX, VAULT_ID_MAX - 3, 1, 2));
    assert(!vault_quota_events(VAULT_ID_MAX, VAULT_ID_MAX - 3, 2, 2));
    assert(!vault_quota_events(UINT32_MAX, UINT32_MAX, 1, 0));
    assert(!vault_quota_events(UINT32_MAX, 1, 0, SIZE_MAX));

    VaultQuota quota = {11, 12, 13};
    unsigned seen = 0;
    assert(!vault_quota_apply("max_events=2147483647", &quota, &seen));
    assert(!vault_quota_apply("max_bytes=18446744073709551616", &quota, &seen));
    assert(!vault_quota_apply("max_files=2x", &quota, &seen));
    assert(!vault_quota_apply("max_bytes=+1", &quota, &seen));
    assert(!vault_quota_apply("max_bytes=1 ", &quota, &seen));
    assert(!vault_quota_apply("max_bytes=00018446744073709551616", &quota, &seen));
    assert(!seen && quota.files == 11 && quota.events == 12 && quota.bytes == 13);

    assert(vault_quota_apply("max_events=0009", &quota, &seen));
    unsigned previous = seen;
    assert(!vault_quota_apply("max_events=0", &quota, &seen));
    assert(previous && previous == seen && quota.events == 9);
    assert(vault_quota_apply("max_files=2147483646", &quota, &seen));
    assert(vault_quota_apply("max_bytes=4294967297", &quota, &seen));
    assert(quota.files == VAULT_ID_MAX && quota.events == 9 && quota.bytes == UINT64_C(4294967297));

    seen = 0;
    assert(vault_quota_apply("max_bytes=00018446744073709551615", &quota, &seen));
    assert(quota.bytes == UINT64_MAX && seen);
    seen = 0;
    assert(vault_quota_apply("max_bytes=0", &quota, &seen));
    assert(vault_quota_apply("max_files=0", &quota, &seen));
    assert(vault_quota_apply("max_events=0", &quota, &seen));
    assert(quota.files == VAULT_ID_MAX && quota.events == VAULT_ID_MAX &&
           quota.bytes == UINT64_MAX);
}

/* Replay keeps the original tag even when the stored category is empty. */
static void entry_tags(void) {
    VaultEntry entry = {.id = 1, .name = "file.txt", .publisher = "alice"};
    unsigned char row[VAULT_RECORD_BYTES];
    VaultEntry restored;
    for (const char *kind = "AR"; *kind; kind++) {
        for (int named = 0; named <= 1; named++) {
            strcpy(entry.category, named ? "tools/edit" : "");
            char tag = named ? (*kind == 'A' ? 'a' : 'r') : *kind;
            VaultEntryKind type = *kind == 'A' ? VAULT_PUBLICATION : VAULT_RESERVATION;
            vault_record_entry(row, &entry, type);
            assert(vault_record_action(row) == (unsigned char)*kind);
            assert(row[0] == tag && vault_record_seal(row));
            assert(vault_record_read_entry(row, &restored));
            assert(!strcmp(restored.category, entry.category));
            if (named) {
                /* An uppercase record cannot carry a category, even if resealed. */
                row[0] = (unsigned char)*kind;
                assert(vault_record_seal(row));
                assert(!vault_record_read_entry(row, &restored));
            }
        }
    }
    entry.category[0] = 0;
    vault_record_entry(row, &entry, VAULT_PUBLICATION);
    for (const char *legacy = "Dar"; *legacy; legacy++) {
        row[0] = (unsigned char)*legacy;
        assert(vault_record_seal(row));
        assert(vault_record_read_entry(row, &restored));
        assert(!*restored.category && restored.id == entry.id);
    }
}

static void digest_text(void) {
    unsigned char bytes[32];
    char text[66], expected[65];
    for (unsigned base = 0; base < 256; base += sizeof(bytes)) {
        for (unsigned i = 0; i < sizeof(bytes); i++) {
            bytes[i] = (unsigned char)(base + i);
            assert(snprintf(expected + 2 * i, 3, "%02x", base + i) == 2);
        }
        memset(text, '?', sizeof(text));
        vault_hex(bytes, text);
        assert(!memcmp(text, expected, sizeof(expected)) && text[65] == '?');
    }
}

static void index_lengths(void) {
    const int64_t maximum = 8 + (int64_t)VAULT_ID_MAX * 640;
    assert(!vault_index_size_valid(INT64_MIN));
    assert(!vault_index_size_valid(7));
    assert(vault_index_size_valid(8));
    assert(!vault_index_size_valid(9));
    assert(vault_index_size_valid(648));
    assert(vault_index_size_valid(8 + INT64_C(7000000) * 640));
    assert(!vault_index_size_valid(maximum - 1));
    assert(vault_index_size_valid(maximum));
    assert(!vault_index_size_valid(maximum + 640));
    assert(!vault_index_size_valid(INT64_MAX));
}

static void quota_usage(void) {
    VaultQuota quota = {10, 12, 20};
    VaultUsage usage = {.highest = 7};
    uint32_t id = 42;
    assert(vault_usage_payload(&usage, 3, 2));
    assert(usage.highest == 7);
    assert(vault_usage_payload(&usage, 9, 3));
    assert(vault_usage_payload(&usage, 9, 5));
    assert(usage.highest == 9 && usage.bytes == 10);
    assert(vault_usage_reservation(&usage, 12, 3, 5));
    assert(vault_usage_reservation(&usage, 7, 3, 5));
    assert(vault_usage_reservation(&usage, 8, 3, 5));
    assert(usage.bytes == 14);
    assert(!vault_quota_next(&quota, &usage, 7, &id) && id == 42);
    assert(vault_quota_next(&quota, &usage, 6, &id) && id == 10);
    assert(vault_usage_payload(&usage, 10, 0));
    id = 42;
    assert(!vault_quota_next(&quota, &usage, 0, &id) && id == 42);
    quota.files = VAULT_ID_MAX;
    quota.bytes = 13;
    assert(!vault_quota_next(&quota, &usage, 0, &id) && id == 42);

    quota.bytes = UINT64_MAX;
    assert(vault_usage_payload(&usage, 10, UINT64_MAX - 15));
    assert(!vault_usage_payload(&usage, 11, 2));
    assert(!vault_usage_reservation(&usage, 5, 0, 3));
    assert(usage.highest == 10 && usage.bytes == UINT64_MAX - 1);
    assert(vault_usage_reservation(&usage, 5, 1, 3));
    assert(usage.bytes == UINT64_MAX);
    assert(!vault_quota_next(&quota, &usage, 1, &id) && id == 42);
    assert(vault_quota_next(&quota, &usage, 0, &id) && id == 11);
}

static void quota_settings(const char *root, const char *source, const Principal *manager) {
    char dir[3600], path[4096];
    snprintf(dir, sizeof(dir), "%s/quota-settings", root);
    assert(vault_init(dir) == VAULT_OK);
    snprintf(path, sizeof(path), "%s/limits.conf", dir);
    const char *invalid[] = {
        "max_files=1\nmax_files=0",
        "max_events=1\nmax_events=1",
        "max_bytes=0\nmax_bytes=0",
        "max_bytes=18446744073709551616",
        "max_files=2147483647",
        "max_events=2147483647",
        "max_files=",
        "max_files=-1",
        "max_files=+1",
        "max_bytes= 5",
        "max_bytes=3 ",
        "max_events=1=2",
        "max_events=10x",
        "max_file=1",
        "=2",
        "unknown",
        " #comment",
    };
    Vault *v = NULL;
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        FILE *file = fopen(path, "wb");
        assert(file && fputs(invalid[i], file) >= 0 && !fclose(file));
        assert(vault_open(dir, &v) == VAULT_INVALID && !v);
    }

    FILE *file = fopen(path, "wb");
    assert(file &&
           fputs("# defaults overridden\r\n\nmax_events=2147483646\r\nmax_files=0001\n"
                 "max_bytes=18446744073709551615",
                 file) >= 0 &&
           !fclose(file));
    assert(vault_open(dir, &v) == VAULT_OK);
    VaultEntry entry;
    assert(vault_import(v, manager, source, "a", "", &entry) == VAULT_OK);
    assert(vault_import(v, manager, source, "b", "", &entry) == VAULT_LIMIT);
    vault_close(v);
    file = fopen(path, "wb");
    assert(file && fputs("max_files=0\nmax_bytes=0\nmax_events=0\n", file) >= 0 && !fclose(file));
    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_import(v, manager, source, "b", "", &entry) == VAULT_OK && entry.id == 2);
    vault_close(v);
    puts("PASS: vault limit keys, duplicate detection, ranges, zero and reload");
}

static void limit_events(const char *dir, unsigned limit) {
    char path[4096];
    int n = snprintf(path, sizeof(path), "%s/limits.conf", dir);
    assert(n > 0 && (size_t)n < sizeof(path));
    FILE *file = fopen(path, "wb");
    assert(file && fprintf(file, "max_events=%u\n", limit) > 0 && !fclose(file));
}

/* Insufficient journal space wins over a bad payload in the directory. */
static void allocation_order(const char *root, const char *source, const Principal *manager) {
    char dir[3600], path[4096];
    snprintf(dir, sizeof(dir), "%s/allocation-order", root);
    assert(vault_init(dir) == VAULT_OK);
    Vault *v = NULL;
    VaultEntry entry;
    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_import(v, manager, source, "a", "", &entry) == VAULT_OK && entry.id == 1);
    vault_close(v);

    snprintf(path, sizeof(path), "%s/00000000.bin", dir);
    FILE *bad = fopen(path, "wb");
    assert(bad && !fclose(bad));
    Principal uploader = *manager;
    uploader.capabilities |= CAP_VAULT_UPLOAD;
    unsigned char hash[32] = {0};
    for (unsigned spare = 0; spare <= 3; spare++) {
        limit_events(dir, 1 + spare);
        assert(vault_open(dir, &v) == VAULT_OK);
        uint32_t id = 99;
        entry.id = 99;
        assert(vault_import(v, manager, source, "b", "", &entry) ==
               (spare < 1 ? VAULT_LIMIT : VAULT_STORAGE));
        assert(entry.id == 99);
        assert(vault_upload_start(v, &uploader, 1, hash, "c", "", &id) ==
               (spare < 2 ? VAULT_LIMIT : VAULT_STORAGE));
        assert(!id);
        assert(vault_copy(v, manager, 1, "", &entry) == (spare < 3 ? VAULT_LIMIT : VAULT_STORAGE));
        assert(entry.id == 99);
        vault_close(v);
    }
    assert(!remove(path));
    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_import(v, manager, source, "b", "", &entry) == VAULT_OK && entry.id == 2);
    vault_close(v);
}

/* A repeated protocol must not consume the last slot reserved for the outcome. */
static void protocol_retries(const char *root, const char *source, const Principal *manager) {
    char dir[3600];
    snprintf(dir, sizeof(dir), "%s/protocol-retries", root);
    assert(vault_init(dir) == VAULT_OK);
    limit_events(dir, 4);
    Vault *v = NULL;
    assert(vault_open(dir, &v) == VAULT_OK);
    Principal owner = {"sender", CAP_VAULT_UPLOAD, 0, 0, {0}, {0}};
    unsigned char hash[32] = {0};
    uint32_t id;
    VaultEntry entry;
    assert(vault_import(v, manager, source, "direct", "", &entry) == VAULT_OK);
    assert(vault_upload_start(v, &owner, 1, hash, "part", "", &id) == VAULT_OK);
    assert(vault_upload_protocol(v, manager, entry.id, "COPY") == VAULT_DENIED);
    assert(vault_upload_protocol(v, &owner, 0, "LINE") == VAULT_NOT_FOUND);
    assert(vault_upload_protocol(v, &owner, id + 1, "LINE") == VAULT_NOT_FOUND);
    assert(vault_upload_protocol(v, &owner, id, "") == VAULT_INVALID);
    assert(vault_upload_protocol(v, &owner, id, "-") == VAULT_INVALID);
    assert(vault_upload_protocol(v, &owner, id, "ABCDEFGHIJKL") == VAULT_INVALID);
    assert(vault_upload_protocol(v, &owner, id, "ABCDEFGHIJK") == VAULT_OK);
    vault_close(v);

    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_upload_protocol(v, manager, id, "ABCDEFGHIJK") == VAULT_DENIED);
    assert(vault_upload_protocol(v, &owner, id, "ABCDEFGHIJK") == VAULT_OK);
    assert(vault_upload_protocol(v, &owner, id, "LINE") == VAULT_LIMIT);
    assert(vault_upload_cancel(v, &owner, id) == VAULT_OK);
    VaultEvent events[4];
    size_t count;
    uint32_t next;
    assert(vault_audit(v, manager, 0, events, &count, &next) == VAULT_OK);
    assert(count == 4 && !next && events[2].action == 'Q' && events[3].action == 'X');
    assert(events[2].file == id && !strcmp(events[2].actor, owner.subject));
    assert(!*events[2].before && !strcmp(events[2].after, "ABCDEFGHIJK"));
    vault_close(v);
}

static void reserved_events(const char *root, const char *source, const Principal *manager) {
    char dir[3600];
    snprintf(dir, sizeof(dir), "%s/reserved", root);
    assert(vault_init(dir) == VAULT_OK);
    limit_events(dir, 3);
    Vault *v = NULL;
    assert(vault_open(dir, &v) == VAULT_OK);
    Principal owner = *manager;
    owner.capabilities |= CAP_VAULT_UPLOAD;
    VaultEntry entry;
    unsigned char hash[32] = {0};
    uint32_t id, next;
    assert(vault_upload_start(v, &owner, 1, hash, "a", "", &id) == VAULT_OK);
    assert(vault_upload_start(v, &owner, 1, hash, "b", "", &next) == VAULT_LIMIT && !next);
    assert(vault_import(v, manager, source, "b", "", &entry) == VAULT_OK && entry.id == 2);
    vault_close(v);

    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_upload_protocol(v, &owner, id, "ZMODEM") == VAULT_LIMIT);
    assert(vault_import(v, manager, source, "c", "", &entry) == VAULT_LIMIT);
    assert(vault_hide(v, manager, 2) == VAULT_LIMIT);
    assert(vault_upload_cancel(v, &owner, id) == VAULT_OK);
    assert(vault_upload_cancel(v, &owner, id) == VAULT_OK);
    assert(vault_hide(v, manager, 2) == VAULT_LIMIT);
    vault_close(v);

    /* Two spare events do not cover a possible ASCII flag on a copy. */
    limit_events(dir, 5);
    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_copy(v, manager, 2, "", &entry) == VAULT_LIMIT);
    vault_close(v);
    limit_events(dir, 6);
    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_copy(v, manager, 2, "", &entry) == VAULT_OK && entry.id == 3);
    assert(vault_hide(v, manager, 2) == VAULT_OK);
    assert(vault_hide(v, manager, 3) == VAULT_LIMIT);
    vault_close(v);
    assert(vault_open(dir, &v) == VAULT_OK);
    check_protocol(v, manager, 2, VAULT_NOT_FOUND, NULL);
    check_protocol(v, manager, 3, VAULT_OK, "COPY");
    vault_close(v);
}

static void guide_replay(void) {
    char output[VAULT_GUIDE_BYTES + 1] = "previous";
    char limit[VAULT_GUIDE_BYTES + 2];
    memset(limit, 'x', sizeof(limit) - 1);
    limit[sizeof(limit) - 1] = 0;
    assert(!vault_guide_valid(limit));
    limit[VAULT_GUIDE_BYTES] = 0;
    assert(vault_guide_valid(limit) && vault_guide_valid(""));
    assert(!vault_guide_valid("a\177b") && !vault_guide_valid("a\302\200b"));

    /* A snapshot may split a scalar. Validate the joined body only at commit. */
    const char body[] = "\t\xe6\x97\xa5\r\n\xf0\x9f\x98\x80";
    for (size_t split = 1; split < sizeof(body) - 1; split++) {
        VaultGuideReader reader = {0};
        VaultEvent event = {.file = 7, .action = 'i', .actor = "alice", .after = "10"};
        strcpy(output, "previous");
        assert(vault_guide_read(&reader, &event, output));
        event.action = 'j';
        memcpy(event.after, body, split);
        event.after[split] = 0;
        assert(vault_guide_read(&reader, &event, output));
        assert(reader.used == split && !strcmp(output, "previous"));
        strcpy(event.after, body + split);
        assert(vault_guide_read(&reader, &event, output));
        assert(!strcmp(output, "previous"));
        event.action = 'k';
        event.after[0] = 0;
        assert(vault_guide_read(&reader, &event, output));
        assert(!reader.board && !strcmp(output, body));
    }

    VaultGuideReader reader = {0};
    VaultEvent event = {.file = 7, .action = 'i', .actor = "alice", .after = "2"};
    assert(vault_guide_read(&reader, &event, output));
    event.action = 'j';
    strcpy(event.after, "x\033");
    assert(!vault_guide_read(&reader, &event, output) && !reader.used);
    strcpy(event.after, "abc");
    assert(!vault_guide_read(&reader, &event, output) && !reader.used);
    strcpy(event.after, "\xe6\x97");
    assert(vault_guide_read(&reader, &event, output));
    event.action = 'k';
    event.after[0] = 0;
    assert(!vault_guide_read(&reader, &event, output));
    assert(reader.board == 7 && !strcmp(output, body));
}

/* A live guide ends each record at a character boundary. A snapshot may
 * split a character, which is validated after the records are rejoined. */
static void guide_fragments(void) {
    char text[256];
    memset(text, 'a', sizeof(text));
    memcpy(text + 235, "あé𠮷", 9);
    assert(vault_guide_fragment(text, 244, VAULT_GUIDE_SNAPSHOT) == 236);
    assert(vault_guide_fragment(text, 244, VAULT_GUIDE_LIVE) == 240);
    for (size_t start = 237; start < 240; start++) {
        memset(text, 'a', sizeof(text));
        memcpy(text + start, "𠮷", 4);
        assert(vault_guide_fragment(text, start + 4, VAULT_GUIDE_LIVE) == start);
        assert(vault_guide_fragment(text + start, 4, VAULT_GUIDE_LIVE) == 4);
    }
}

/* Preflight counts legacy 236-byte chunks even when live rows hold more.
 * A refusal must leave a writable journal and the previous value intact. */
static void guide_limits(const char *root, const Principal *manager) {
    static const struct {
        unsigned bytes, reserve, written;
    } cases[] = {{0, 2, 2},   {236, 3, 3}, {237, 4, 3}, {240, 4, 3},
                 {241, 4, 4}, {472, 4, 4}, {473, 5, 4}, {8192, 37, 37}};
    char dir[3600], guide[VAULT_GUIDE_BYTES + 1];
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        snprintf(dir, sizeof(dir), "%s/guide-%u", root, cases[i].bytes);
        assert(vault_init(dir) == VAULT_OK);
        memset(guide, 'g', cases[i].bytes);
        guide[cases[i].bytes] = 0;
        Vault *v = NULL;
        VaultBoard board;
        assert(vault_open(dir, &v) == VAULT_OK);
        assert(vault_board_set(v, manager, "", "all", "none") == VAULT_OK);
        assert(vault_board_set(v, manager, "Docs", "all", "none") == VAULT_OK);
        assert(vault_board_metadata(v, manager, "Docs", 'i', "old") == VAULT_OK);
        vault_close(v);

        limit_events(dir, 5 + cases[i].reserve - 1);
        assert(vault_open(dir, &v) == VAULT_OK);
        assert(vault_board_metadata(v, manager, "Docs", 'i', guide) == VAULT_LIMIT);
        assert(vault_board_get(v, manager, "Docs", &board) == VAULT_OK &&
               !strcmp(board.info, "old"));
        vault_close(v);

        limit_events(dir, 5 + cases[i].reserve);
        assert(vault_open(dir, &v) == VAULT_OK);
        assert(vault_board_metadata(v, manager, "Docs", 'i', guide) == VAULT_OK);
        if (cases[i].reserve > cases[i].written) {
            assert(vault_board_metadata(v, manager, "Docs", 'n', "Label") == VAULT_OK);
        }
        assert(vault_board_metadata(v, manager, "Docs", 'n', "Full") == VAULT_LIMIT);
        vault_close(v);
        assert(vault_open(dir, &v) == VAULT_OK);
        assert(vault_board_get(v, manager, "Docs", &board) == VAULT_OK &&
               !strcmp(board.info, guide));
        vault_close(v);
    }
}

static void guide_budget(const char *root, const Principal *manager) {
    char dir[3600], guide[238];
    snprintf(dir, sizeof(dir), "%s/guide-budget", root);
    assert(vault_init(dir) == VAULT_OK);
    limit_events(dir, 5);
    Vault *v = NULL;
    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_board_set(v, manager, "", "all", "none") == VAULT_OK);
    assert(vault_board_set(v, manager, "Docs", "all", "none") == VAULT_OK);
    memset(guide, 'g', 237);
    guide[237] = 0;
    assert(vault_board_metadata(v, manager, "Docs", 'i', guide) == VAULT_LIMIT);
    guide[236] = 0;
    assert(vault_board_metadata(v, manager, "Docs", 'i', guide) == VAULT_OK);
    vault_close(v);
    VaultBoard board;
    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_board_get(v, manager, "Docs", &board) == VAULT_OK && !strcmp(board.info, guide));
    vault_close(v);
}

/* An interrupted finish may leave both names. Never resume into either
 * one while a numbered payload exists, even if it fails verification. */
static void staged_upload_retry(const char *root, const Principal *manager) {
    char dir[3600], path[4096], part[4096];
    snprintf(dir, sizeof(dir), "%s/stage-retry", root);
    assert(vault_init(dir) == VAULT_OK);
    Vault *v = NULL;
    assert(vault_open(dir, &v) == VAULT_OK);
    snprintf(path, sizeof(path), "%s/source", dir);
    FILE *file = fopen(path, "wb");
    assert(file && fputs("x", file) >= 0 && !fclose(file));
    VaultEntry entry;
    assert(vault_import(v, manager, path, "source", "", &entry) == VAULT_OK);
    Principal owner = {"sender", CAP_VAULT_UPLOAD, 0, 0, {0}, {0}};
    uint32_t id;
    assert(vault_upload_start(v, &owner, 1, entry.sha256, "resumed", "", &id) == VAULT_OK);
    assert(id == 2);
    snprintf(part, sizeof(part), "%s/00000002.part", dir);
    assert(vault_upload_finish(v, &owner, id, &entry) == VAULT_STORAGE && entry.id == 1);
    assert(!fopen(part, "rb"));

    uint32_t end = 0;
    unsigned char byte = 'x';
    assert(vault_upload_write(v, &owner, id, 0, &byte, 1, &end) == VAULT_OK && end == 1);
    snprintf(path, sizeof(path), "%s/00000002.bin", dir);
    file = fopen(path, "wb");
    assert(file && fputs("z", file) >= 0 && !fclose(file));
    vault_close(v);
    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_upload_write(v, &owner, id, 0, &byte, 1, &end) == VAULT_INVALID && !end);
    assert(vault_upload_finish(v, &owner, id, &entry) == VAULT_INVALID && entry.id == 1);
    assert(vault_info(v, manager, id, &entry) == VAULT_NOT_FOUND);
    assert(!remove(path) && !rename(part, path));
    assert(vault_upload_finish(v, &owner, id, &entry) == VAULT_OK && entry.id == id);
    assert(vault_upload_finish(v, &owner, id, &entry) == VAULT_OK && entry.id == id);
    assert(!fopen(part, "rb"));
    vault_close(v);
}

/* A partial file larger than its reservation cannot be extended or published.
 * A complete payload that later changes length cannot be read or copied. */
static void payload_size_changes(const char *root, const Principal *manager) {
    char dir[3600];
    char path[4096];
    snprintf(dir, sizeof(dir), "%s/lengths", root);
    assert(vault_init(dir) == VAULT_OK);
    snprintf(path, sizeof(path), "%s/input", dir);
    FILE *file = fopen(path, "wb");
    assert(file && fputs("x", file) >= 0 && !fclose(file));
    Vault *v = NULL;
    assert(vault_open(dir, &v) == VAULT_OK);
    VaultEntry entry;
    assert(vault_import(v, manager, path, "source", "", &entry) == VAULT_OK);
    Principal owner = {"sender", CAP_VAULT_UPLOAD, 0, 0, {0}, {0}};
    uint32_t id;
    assert(vault_upload_start(v, &owner, 1, entry.sha256, "part", "", &id) == VAULT_OK && id == 2);
    snprintf(path, sizeof(path), "%s/00000002.part", dir);
    file = fopen(path, "wb");
    assert(file && fputs("xx", file) >= 0 && !fclose(file));
    VaultUpload status;
    assert(vault_upload_status(v, &owner, id, &status) == VAULT_STORAGE);
    assert(status.state == VAULT_UPLOAD_ACTIVE && status.size == 1 && !status.received);
    unsigned char byte = 'x';
    uint32_t end = 91;
    assert(vault_upload_write(v, &owner, id, 0, &byte, 1, &end) == VAULT_STORAGE && !end);
    assert(vault_upload_finish(v, &owner, id, &entry) == VAULT_INVALID && entry.id == 1);
    assert(vault_info(v, manager, id, &entry) == VAULT_NOT_FOUND);
    vault_close(v);

    assert(!remove(path));
    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_upload_write(v, &owner, id, 0, &byte, 1, &end) == VAULT_OK && end == 1);
    assert(vault_upload_finish(v, &owner, id, &entry) == VAULT_OK && entry.id == id);
    snprintf(path, sizeof(path), "%s/00000002.bin", dir);
    file = fopen(path, "ab");
    assert(file && fputs("y", file) >= 0 && !fclose(file));
    size_t count = 91;
    assert(vault_read_block(v, manager, id, 0, &byte, 1, &count) == VAULT_STORAGE && !count);
    assert(vault_copy(v, manager, id, "", &entry) == VAULT_STORAGE && entry.id == id);
    assert(vault_last_id(v) == id);
    vault_close(v);
}

/* A staged file and a partial file with the same ID occupy separate bytes.
 * Both count before copying, even if neither appears in the index. */
static void copy_with_unindexed_pair(const char *root, const Principal *manager) {
    char dir[3600];
    char path[4096];
    snprintf(dir, sizeof(dir), "%s/pair", root);
    assert(vault_init(dir) == VAULT_OK);
    snprintf(path, sizeof(path), "%s/limits.conf", dir);
    FILE *file = fopen(path, "wb");
    assert(file && fputs("max_bytes=7\n", file) >= 0 && !fclose(file));
    snprintf(path, sizeof(path), "%s/input", dir);
    file = fopen(path, "wb");
    assert(file && fputs("a", file) >= 0 && !fclose(file));
    Vault *v = NULL;
    assert(vault_open(dir, &v) == VAULT_OK);
    VaultEntry entry;
    assert(vault_import(v, manager, path, "a", "", &entry) == VAULT_OK && entry.id == 1);
    snprintf(path, sizeof(path), "%s/00000009.bin", dir);
    file = fopen(path, "wb");
    assert(file && fputs("bb", file) >= 0 && !fclose(file));
    snprintf(path, sizeof(path), "%s/00000009.part", dir);
    file = fopen(path, "wb");
    assert(file && fputs("cccc", file) >= 0 && !fclose(file));
    VaultEntry copy = {.id = 73};
    assert(vault_copy(v, manager, 1, "", &copy) == VAULT_LIMIT);
    assert(copy.id == 73 && vault_last_id(v) == 1);
    file = fopen(path, "wb");
    assert(file && fputs("ccc", file) >= 0 && !fclose(file));
    assert(vault_copy(v, manager, 1, "", &copy) == VAULT_OK && copy.id == 10);
    assert(copy.size == 1 && !memcmp(copy.sha256, entry.sha256, sizeof(entry.sha256)));
    vault_close(v);
    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_last_id(v) == 10);
    assert(vault_copy(v, manager, 10, "", &copy) == VAULT_LIMIT && copy.id == 10);
    vault_close(v);
}

/* Unindexed payloads count toward capacity. Lookalike names do not reserve IDs. */
static void payload_names(const char *root, const char *source, const Principal *manager) {
    char dir[3600], path[4096];
    snprintf(dir, sizeof(dir), "%s/names", root);
    assert(vault_init(dir) == VAULT_OK);
    Vault *v = NULL;
    assert(vault_open(dir, &v) == VAULT_OK);
    VaultEntry entry;
    const struct {
        const char *name;
        VaultResult expected;
    } boundaries[] = {
        {"00000000.bin", VAULT_STORAGE},
        {"2147483647.part", VAULT_STORAGE},
        {"4294967295.bin", VAULT_STORAGE},
        {"2147483646.part", VAULT_LIMIT},
    };
    for (size_t i = 0; i < sizeof(boundaries) / sizeof(boundaries[0]); i++) {
        snprintf(path, sizeof(path), "%s/%s", dir, boundaries[i].name);
        FILE *file = fopen(path, "wb");
        assert(file && !fclose(file));
        assert(vault_import(v, manager, source, "test", "", &entry) == boundaries[i].expected);
        assert(!vault_last_id(v) && !remove(path));
    }
    const char *ignored[] = {"9999999.bin",   "000000090.part", "00000091.BIN",  "00000092.bin.old",
                             "+0000093.part", "00000094. bin",  "00000095.part2"};
    for (size_t i = 0; i < sizeof(ignored) / sizeof(ignored[0]); i++) {
        snprintf(path, sizeof(path), "%s/%s", dir, ignored[i]);
        FILE *file = fopen(path, "wb");
        assert(file && !fclose(file));
    }
    snprintf(path, sizeof(path), "%s/00000015.bin", dir);
    FILE *file = fopen(path, "wb");
    assert(file && !fclose(file));
    assert(vault_import(v, manager, source, "test", "", &entry) == VAULT_OK && entry.id == 16);
    /* The default file quota stops allocation before the ninth digit. */
    vault_close(v);
    snprintf(path, sizeof(path), "%s/limits.conf", dir);
    file = fopen(path, "wb");
    assert(file && fputs("max_files=100000001\n", file) >= 0 && !fclose(file));
    assert(vault_open(dir, &v) == VAULT_OK);
    /* Orphaned parts reserve IDs too, including IDs wider than the padding. */
    snprintf(path, sizeof(path), "%s/100000000.part", dir);
    file = fopen(path, "wb");
    assert(file && !fclose(file));
    assert(vault_import(v, manager, source, "wide", "", &entry) == VAULT_OK);
    assert(entry.id == 100000001);
    snprintf(path, sizeof(path), "%s/100000001.bin", dir);
    file = fopen(path, "rb");
    assert(file && !fclose(file));
    vault_close(v);
    assert(vault_init(dir) == VAULT_OK);
    assert(vault_open(dir, &v) == VAULT_OK);
    assert(vault_last_id(v) == 100000001);
    vault_close(v);
}

static void unpublished_entry(Vault *v, const Principal *manager) {
    Principal uploader = *manager;
    uploader.capabilities |= CAP_VAULT_UPLOAD;
    unsigned char digest[32] = {0};
    uint32_t id = 0;
    VaultEntry out;
    assert(vault_upload_start_in(v, &uploader, 1, digest, "pending", "", "Props", &id) == VAULT_OK);
    assert(id && id == vault_last_id(v));
    unsigned board = 1, keep = 1;
    assert(vault_log_policy(v, id, &board, &keep) && !board && !keep);
    assert(vault_info(v, manager, id, &out) == VAULT_NOT_FOUND);
    assert(vault_hide(v, manager, id) == VAULT_NOT_FOUND);
    assert(vault_restore(v, manager, id) == VAULT_NOT_FOUND);
    assert(vault_reclaim(v, manager, id) == VAULT_NOT_FOUND);
    assert(vault_copy(v, manager, id, "Props", &out) == VAULT_NOT_FOUND);
    assert(vault_rename(v, manager, id, "pending2") == VAULT_NOT_FOUND);
    assert(vault_category(v, manager, id, "Props") == VAULT_NOT_FOUND);
    assert(vault_category(v, manager, id, "Missing") == VAULT_INVALID);
    assert(vault_upload_cancel(v, &uploader, id) == VAULT_OK);
    assert(vault_info(v, manager, id, &out) == VAULT_NOT_FOUND);
}

/* Ownership does not replace the current board grant. Even a no-op edit
 * must recheck it, and a denied cleanup must leave the file in place. */
static void publisher_grants(Vault *v, const Principal *manager, const Principal *owner,
                             uint32_t id) {
    Principal current = *owner;
    uint32_t board, revision;
    assert(vault_password(v, manager, "Props", "fixture key") == VAULT_OK);
    assert(vault_description(v, &current, id, "changed") == VAULT_DENIED);
    assert(vault_unlock(v, &current, "Props", "fixture key", &board, &revision) == VAULT_OK);
    current.vault_grants[board] = revision;
    assert(vault_description(v, &current, id, "changed") == VAULT_OK);
    assert(vault_password(v, manager, "Props", "new fixture key") == VAULT_OK);
    assert(vault_description(v, &current, id, "changed") == VAULT_DENIED);
    assert(vault_ascii(v, &current, id, 0) == VAULT_DENIED);
    assert(vault_reclaim(v, &current, id) == VAULT_DENIED);
    assert(vault_password(v, manager, "Props", "") == VAULT_OK);
    assert(vault_description(v, &current, id, "changed") == VAULT_OK);
}

static void file_attributes(const char *root, const char *source, const Principal *manager,
                            const Principal *reader) {
    Vault *v = NULL;
    assert(vault_open(root, &v) == VAULT_OK);
    Principal owner = *reader;
    owner.capabilities |= CAP_VAULT_UPLOAD;
    Principal admin = *manager;
    admin.capabilities = CAP_VAULT_MANAGE;
    assert(vault_board_set(v, manager, "Props", "all", "all") == VAULT_OK);
    VaultEntry file;
    assert(vault_import_in(v, manager, source, "old", "start", "Props", &file) == VAULT_OK);
    uint32_t id = file.id;
    assert(vault_description(v, &owner, id, "other") == VAULT_DENIED);
    assert(vault_ascii(v, &owner, id, 1) == VAULT_DENIED);
    assert(vault_owner(v, &admin, id, owner.subject) == VAULT_DENIED);
    assert(vault_owner(v, manager, id, owner.subject) == VAULT_OK);
    assert(vault_rename(v, &owner, id, "other") == VAULT_DENIED);
    assert(vault_owner(v, &owner, id, manager->subject) == VAULT_DENIED);
    assert(vault_description(v, reader, id, "start") == VAULT_DENIED);
    assert(vault_description(v, &owner, id, "changed") == VAULT_OK);
    assert(vault_ascii(v, reader, id, 1) == VAULT_OK);
    publisher_grants(v, manager, &owner, id);
    assert(vault_board_set(v, manager, "Props", "all", "none") == VAULT_OK);
    assert(vault_description(v, &owner, id, "changed") == VAULT_DENIED);
    assert(vault_ascii(v, reader, id, 0) == VAULT_DENIED);
    assert(vault_hide(v, manager, id) == VAULT_OK);
    /* Hiding twice has no effect. Hidden entries retain their board, but cannot move. */
    unsigned board = 0, keep = 0;
    assert(vault_log_policy(v, id, &board, &keep) && board);
    assert(vault_hide(v, manager, id) == VAULT_OK);
    assert(vault_category(v, manager, id, "Props") == VAULT_NOT_FOUND);
    assert(vault_copy(v, manager, id, "Props", &file) == VAULT_NOT_FOUND);
    /* Resolve the source before checking the copy destination. A failed
     * copy must leave the caller's previous result intact. */
    VaultEntry prior = {.id = id, .name = "previous"};
    assert(vault_copy(v, manager, id, "Missing", &prior) == VAULT_NOT_FOUND);
    assert(prior.id == id && !strcmp(prior.name, "previous"));
    assert(vault_restore(v, reader, id) == VAULT_DENIED);
    unsigned revoked = 0;
    vault_set_guard(v, budget, &revoked);
    assert(vault_restore(v, manager, id) == VAULT_STORAGE);
    vault_set_guard(v, NULL, NULL);
    assert(vault_info(v, manager, id, &file) == VAULT_NOT_FOUND);
    assert(vault_description(v, &admin, id, "") == VAULT_OK);
    assert(vault_rename(v, manager, id, "new") == VAULT_OK);
    assert(vault_restore(v, manager, id) == VAULT_OK);
    unsigned remaining = 0;
    vault_set_guard(v, budget, &remaining);
    /* Repeating a description needs no write. Repeating ASCII still records an event. */
    assert(vault_description(v, manager, id, "") == VAULT_OK);
    assert(vault_description(v, manager, id, "later") == VAULT_DENIED);
    assert(vault_ascii(v, manager, id, 1) == VAULT_DENIED);
    vault_close(v);
    assert(vault_open(root, &v) == VAULT_OK);
    assert(vault_info(v, reader, id, &file) == VAULT_OK);
    assert(!strcmp(file.name, "new") && file.ascii && !*file.description);
    assert(!strcmp(file.publisher, owner.subject));
    assert(vault_description(v, manager, 2, "deleted") == VAULT_NOT_FOUND);
    assert(vault_rename(v, manager, 2, "deleted") == VAULT_NOT_FOUND);
    assert(vault_restore(v, manager, 2) == VAULT_NOT_FOUND);
    assert(vault_restore(v, manager, id + 1) == VAULT_NOT_FOUND);
    /* A deleted entry still exists for cleanup, but is not a copy source.
     * The restored entry proceeds to the destination check. */
    assert(vault_copy(v, manager, 2, "Missing", &prior) == VAULT_NOT_FOUND);
    assert(vault_copy(v, manager, id, "Missing", &prior) == VAULT_DENIED);
    assert(prior.id == id && !strcmp(prior.name, "previous"));
    assert(vault_hide(v, manager, 2) == VAULT_OK);
    assert(vault_category(v, manager, 2, "Props") == VAULT_NOT_FOUND);
    assert(vault_category(v, manager, id + 1, "Missing") == VAULT_INVALID);
    assert(vault_rename(v, manager, id + 1, "unknown") == VAULT_NOT_FOUND);
    assert(vault_rename(v, manager, id, "a/b") == VAULT_INVALID);
    assert(vault_description(v, manager, id, NULL) == VAULT_INVALID);
    assert(vault_description(v, reader, 0, NULL) == VAULT_DENIED);
    assert(vault_ascii(v, NULL, 0, 2) == VAULT_INVALID);
    unpublished_entry(v, manager);
    vault_close(v);
    puts("PASS: vault file attributes, owner and manager rights, no-op and failed write on reopen");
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

static void category_scan_limit(Vault *v, const Principal *reader) {
    VaultCategory page[8];
    size_t count;
    uint32_t next;
    assert(vault_categories(v, reader, 0, page, &count, &next) == VAULT_OK);
    assert(count == 1 && !*page[0].name && page[0].count == 256 && next == 257);
    assert(vault_categories(v, reader, 2, page, &count, &next) == VAULT_OK);
    assert(count == 1 && !strcmp(page[0].name, "Docs") && page[0].count == 1 && !next);
    assert(vault_categories(v, reader, 258, page, &count, &next) == VAULT_OK);
    assert(count == 0 && next == 0);
    assert(vault_categories(v, reader, UINT32_MAX, page, &count, &next) == VAULT_INVALID);
    assert(count == 0 && next == 0);
}

/* The second window has only duplicates. The third includes a repeat of the
 * eighth category beyond the page break and a case-distinct ninth category. */
static void category_windows(const char *root, const Principal *reader) {
    Vault *v = NULL;
    assert(vault_open(root, &v) == VAULT_OK);
    VaultCategory page[8];
    size_t count;
    uint32_t next;
    assert(vault_categories(v, reader, 0, page, &count, &next) == VAULT_OK);
    assert(count == 1 && next == 257 && !*page[0].name && page[0].count == 513);
    assert(vault_categories(v, reader, next, page, &count, &next) == VAULT_OK);
    assert(count == 0 && next == 513);
    assert(vault_categories(v, reader, next, page, &count, &next) == VAULT_OK);
    assert(count == 8 && next == 523);
    assert(!strcmp(page[0].name, "Z") && page[0].count == 3);
    assert(!strcmp(page[7].name, "S") && page[7].count == 2);
    assert(vault_categories(v, reader, next, page, &count, &next) == VAULT_OK);
    assert(count == 1 && next == 0 && !strcmp(page[0].name, "z") && page[0].count == 1);
    assert(vault_categories(v, reader, 517, page, &count, &next) == VAULT_OK);
    assert(count == 7 && !next && !strcmp(page[0].name, "X"));
    assert(!strcmp(page[6].name, "z"));
    vault_close(v);
    puts("PASS: vault category counts across empty windows and eight-row page breaks");
}

/* Skip holes for counts and copying, but keep the ID budget of a page. */
static void sparse_files(const char *root, const Principal *manager, const Principal *reader) {
    Vault *v = NULL;
    assert(vault_open(root, &v) == VAULT_OK);
    VaultCategory page[8];
    size_t count;
    uint32_t next;
    assert(vault_categories(v, reader, 0, page, &count, &next) == VAULT_OK);
    assert(count == 1 && next == 257 && !strcmp(page[0].name, "Docs") && page[0].count == 2);
    assert(vault_categories(v, reader, next, page, &count, &next) == VAULT_OK);
    assert(count == 0 && next == 513);
    assert(vault_categories(v, reader, 4096, page, &count, &next) == VAULT_OK);
    assert(count == 1 && !next && !*page[0].name && page[0].count == 1);
    assert(vault_categories(v, reader, 4097, page, &count, &next) == VAULT_OK);
    assert(!count && !next);
    assert(vault_board_metadata(v, manager, "", 'v', "MENU 0 0") == VAULT_INVALID);
    char output[4096];
    int n = snprintf(output, sizeof(output), "%s/copy.dat", root);
    assert(n > 0 && (size_t)n < sizeof(output));
    assert(vault_compact_index(v, output) == VAULT_OK);
    vault_close(v);
    puts("PASS: sparse vault totals, board occupancy and snapshot");
}

/* Hidden files and reservations must not suppress a category's first
 * visible occurrence or inflate its count across a page boundary. */
static void visible_pages(const char *root, const Principal *reader) {
    Vault *v = NULL;
    assert(vault_open(root, &v) == VAULT_OK);
    VaultEntry files[VAULT_PAGE_ENTRIES];
    VaultCategory categories[VAULT_PAGE_ENTRIES];
    size_t count;
    uint32_t next;
    assert(vault_list(v, reader, 0, files, &count, &next) == VAULT_OK);
    assert(!count && next == 257);
    assert(vault_list(v, reader, next, files, &count, &next) == VAULT_OK);
    assert(count == 2 && files[0].id == 258 && files[1].id == 512 && next == 513);
    assert(vault_news(v, reader, next, 0, files, &count, &next) == VAULT_OK);
    assert(count == 1 && files[0].id == 513 && next == 769);
    assert(vault_search(v, reader, 257, "", "Private", files, &count, &next) == VAULT_OK);
    assert(!count && next == 513);
    assert(vault_categories(v, reader, 0, categories, &count, &next) == VAULT_OK);
    assert(!count && next == 257);
    assert(vault_categories(v, reader, next, categories, &count, &next) == VAULT_OK);
    assert(count == 1 && !strcmp(categories[0].name, "Docs") && categories[0].count == 3);
    assert(next == 513);
    assert(vault_categories(v, reader, next, categories, &count, &next) == VAULT_OK);
    assert(!count && next == 769);
    assert(vault_categories(v, reader, next, categories, &count, &next) == VAULT_OK);
    assert(!count && !next);
    vault_close(v);
    puts("PASS: vault visibility, category totals and numeric page boundaries");
}

/* Gaps consume numeric positions but never rows. A full page resumes at
 * the ID after its last row, even if the next assigned ID is far away. */
static void sparse_pages(const char *root, const Principal *reader) {
    Vault *v = NULL;
    assert(vault_open(root, &v) == VAULT_OK);
    VaultEntry files[VAULT_PAGE_ENTRIES];
    VaultCategory categories[VAULT_PAGE_ENTRIES];
    size_t count;
    uint32_t next;
    assert(vault_list(v, reader, 0, files, &count, &next) == VAULT_OK);
    assert(count == 8 && files[0].id == 2 && files[7].id == 201 && next == 202);
    assert(vault_list(v, reader, next, files, &count, &next) == VAULT_OK);
    assert(count == 2 && files[0].id == 256 && files[1].id == 257 && next == 458);
    assert(vault_list(v, reader, next, files, &count, &next) == VAULT_OK);
    assert(count == 1 && files[0].id == 600 && !next);
    assert(vault_search(v, reader, 1, "", "Last", files, &count, &next) == VAULT_OK);
    assert(!count && next == 257);
    assert(vault_list(v, reader, 258, files, &count, &next) == VAULT_OK);
    assert(!count && next == 514);
    assert(vault_list(v, reader, VAULT_ID_MAX, files, &count, &next) == VAULT_OK);
    assert(!count && !next);
    assert(vault_categories(v, reader, 0, categories, &count, &next) == VAULT_OK);
    assert(count == 8 && !strcmp(categories[7].name, "H") && next == 202);
    assert(vault_categories(v, reader, next, categories, &count, &next) == VAULT_OK);
    assert(count == 1 && !strcmp(categories[0].name, "I") && categories[0].count == 2);
    assert(next == 458);
    assert(vault_categories(v, reader, next, categories, &count, &next) == VAULT_OK);
    assert(count == 1 && !strcmp(categories[0].name, "Last") && !next);
    vault_close(v);
    puts("PASS: sparse vault pages preserve scan windows and resume immediately after full rows");
}

static void scan_limit(const char *root, const Principal *reader) {
    Vault *v = NULL;
    assert(vault_open(root, &v) == VAULT_OK);
    VaultEntry page[8];
    size_t count;
    uint32_t next;
    uint64_t created = (UINT64_C(1) << 32) + 3;
    assert(vault_search(v, reader, 0, "", "Docs", page, &count, &next) == VAULT_OK);
    assert(!count && next == 257);
    assert(vault_search(v, reader, next, "", "Docs", page, &count, &next) == VAULT_OK);
    assert(count == 1 && page[0].id == 257 && !next);
    assert(vault_news_in(v, reader, 0, created, "Docs", page, &count, &next) == VAULT_OK);
    assert(!count && next == 257);
    assert(vault_news_in(v, reader, next, created, "Docs", page, &count, &next) == VAULT_OK);
    assert(count == 1 && page[0].id == 257 && !next);
    category_scan_limit(v, reader);
    vault_close(v);
    puts("PASS: empty vault pages retain the next ID after 256 scanned files");
}

static int check_limits(const char *directory, int valid) {
    Vault *v = NULL;
    assert(vault_open(directory, &v) == (valid ? VAULT_OK : VAULT_INVALID));
    assert((v != NULL) == valid);
    vault_close(v);
    return 0;
}

static void standalone_access(const char *root, const char *source, const Principal *foreign,
                              const Principal *reader) {
    Principal guest = {0};
    assert(vault_init(root) == VAULT_OK);
    Vault *v = NULL;
    assert(vault_open(root, &v) == VAULT_OK);
    check_entry_permissions(v);
    VaultEntry e, rows[8];
    size_t count;
    uint32_t next;
    assert(vault_import(v, reader, source, "x", "", &e) == VAULT_DENIED);
    assert(vault_import(v, foreign, source, "x", "standalone", &e) == VAULT_OK);
    assert(!strcmp(e.publisher, foreign->subject));
    check_protocol(v, &guest, 0, VAULT_DENIED, NULL);
    check_protocol(v, &guest, 1, VAULT_DENIED, NULL);
    check_protocol(v, reader, 0, VAULT_INVALID, NULL);
    check_protocol(v, reader, 2, VAULT_NOT_FOUND, NULL);
    check_protocol(v, reader, 1, VAULT_OK, "UNKNOWN");
    assert(vault_list(v, &guest, 0, rows, &count, &next) == VAULT_DENIED);
    assert(vault_list(v, reader, 0, rows, &count, &next) == VAULT_OK && count == 1);
    VaultEvent events[4];
    assert(vault_category(v, reader, e.id, "Docs") == VAULT_DENIED);
    assert(vault_category(v, foreign, e.id, "Docs") == VAULT_OK);
    assert(vault_search(v, reader, 0, "STAND", "Docs", rows, &count, &next) == VAULT_OK &&
           count == 1);
    page_admission(v, foreign, reader, &guest);
    page_without_index(foreign, reader);
    default_board(v, reader);
    flat_filters(v, reader, &guest);
    assert(vault_audit(v, reader, 0, events, &count, &next) == VAULT_DENIED);
    assert(vault_audit(v, foreign, 0, events, &count, &next) == VAULT_OK && count == 2);
    assert(events[1].action == 'C' && !strcmp(events[1].actor, foreign->subject) &&
           !strcmp(events[1].after, "Docs"));
    assert(vault_hide(v, reader, e.id) == VAULT_DENIED);
    assert(vault_hide(v, foreign, e.id) == VAULT_OK);
    assert(vault_info(v, reader, e.id, &e) == VAULT_NOT_FOUND);
    assert(vault_restore(v, foreign, 1) == VAULT_OK);
    partial_operations(root, v, foreign, reader);
}

int main(int argc, char **argv) {
    policy_value();
    board_layout();
    quota_policy();
    record_budget();
    file_event_replay();
    digest_text();
    index_lengths();
    entry_tags();
    quota_usage();
    assert(argc == 3);
    Principal foreign = {
        "future-identity:uuid-123", CAP_VAULT_READ | CAP_VAULT_MANAGE, 0, 0, {0}, {0}};
    Principal reader = {"another-provider:9", CAP_VAULT_READ, 0, 0, {0}, {0}};
    if (!strcmp(argv[1], "--limits") || !strcmp(argv[1], "--bad-limits")) {
        return check_limits(argv[2], !strcmp(argv[1], "--limits"));
    }
    if (!strcmp(argv[1], "--sparse")) {
        sparse_files(argv[2], &foreign, &reader);
        return 0;
    }
    if (!strcmp(argv[1], "--category-windows")) {
        category_windows(argv[2], &reader);
        return 0;
    }
    if (!strcmp(argv[1], "--visible-pages")) {
        visible_pages(argv[2], &reader);
        return 0;
    }
    if (!strcmp(argv[1], "--sparse-pages")) {
        sparse_pages(argv[2], &reader);
        return 0;
    }
    if (!strcmp(argv[1], "--scan-limit")) {
        scan_limit(argv[2], &reader);
        return 0;
    }
    standalone_access(argv[1], argv[2], &foreign, &reader);
    payload_publication(argv[1], argv[2], &foreign);
    quota_settings(argv[1], argv[2], &foreign);
    allocation_order(argv[1], argv[2], &foreign);
    protocol_retries(argv[1], argv[2], &foreign);
    reserved_events(argv[1], argv[2], &foreign);
    guide_replay();
    guide_fragments();
    guide_budget(argv[1], &foreign);
    guide_limits(argv[1], &foreign);
    puts("PASS: journal space for upload cancellation, copy metadata and guide fragments");
    payload_names(argv[1], argv[2], &foreign);
    staged_upload_retry(argv[1], &foreign);
    payload_size_changes(argv[1], &foreign);
    copy_with_unindexed_pair(argv[1], &foreign);
    board_order_changes(argv[1], &foreign, &reader);
    board_ancestry(argv[1], &foreign, &reader);
    board_delegation(argv[1], &foreign, &reader);
    legacy_destination(argv[1], argv[2], &foreign, &reader);
    board_destinations(argv[1], argv[2], &foreign, &reader);
    board_metadata(argv[1], &foreign, &reader);
    audit_pages(argv[1], &foreign, &reader);
    category_pages(argv[1], argv[2], &foreign, &reader);
    file_attributes(argv[1], argv[2], &foreign, &reader);
    interrupted_guide(argv[1], &foreign);
    puts(
        "PASS: standalone vault uses namespaced principals and capabilities without BBS/account/UI linkage");
    return 0;
}
