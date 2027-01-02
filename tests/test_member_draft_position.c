/* A committed draft must be readable without another seek to discover
 * the row position. Inject only the journal seek, never the index reads. */
#define _POSIX_C_SOURCE 200809L
#include "members.h"
#include "storage_sqlite.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static int fail_end;
static unsigned queries;

#ifdef _WIN32
#include <io.h>
typedef int64_t Position;
#else
typedef off_t Position;
#endif

static Position test_position(int handle, Position offset, int origin) {
    if (origin == SEEK_CUR) {
        queries++;
        return -1;
    }
    if (origin == SEEK_END && fail_end) {
        fail_end = 0;
        return -1;
    }
#ifdef _WIN32
    return _lseeki64(handle, offset, origin);
#else
    return storage_seek(handle, offset, origin);
#endif
}

#ifdef _WIN32
#define _lseeki64 test_position
#else
#define storage_seek test_position
#endif
#undef _POSIX_C_SOURCE
#include "../src/members.c"
#ifdef _WIN32
#undef _lseeki64
#else
#undef storage_seek
#endif

static void check_body(const MemberDraft *expected, uint32_t revision) {
    static MemberDraft actual;
    assert(members_draft(1, &actual) && !members_broken());
    assert(actual.revision == revision && actual.board == expected->board);
    assert(!strcmp(actual.title, expected->title) && !strcmp(actual.body, expected->body));
}

/* A second path forces replay without the first store's checkpoints. */
static void copy_journal(void) {
    FILE *src = fopen("local", "rb");
    FILE *dst = fopen("replay", "wb");
    assert(src && dst);
    unsigned char block[4096];
    size_t n;
    while ((n = fread(block, 1, sizeof(block), src))) {
        assert(fwrite(block, 1, n, dst) == n);
    }
    assert(feof(src) && !ferror(src));
    assert(!fclose(src) && !fclose(dst));
}

int main(int argc, char **argv) {
    if (argc != 2 || strcmp(argv[1], "--temporary-directory")) {
        return 1;
    }
    static MemberDraft draft = {.board = 5, .title = "first", .body = "reply\r\n"};
    uint32_t revision = 0;
    assert(members_open("local"));
    members_registration(0);
    members_id_mode(0);
    assert(members_auth("reader", "first-account", 1) == 1);
    assert(members_store_draft(1, &draft, 0, 0, &revision) == 1 && revision == 1);
    check_body(&draft, revision);
    fail_end = 1;
    assert(members_store_draft(1, &draft, 1, 0, &revision) == -1 && !fail_end);
    assert(revision == 1);
    check_body(&draft, revision);
    assert(members_store_draft(1, NULL, 1, 1, &revision) == 1 && revision == 2);
    memset(draft.body, 'x', 4096);
    strcpy(draft.body + 4096, "\r\n");
    assert(members_store_draft(1, &draft, 0, 0, &revision) == 1 && revision == 3);
    check_body(&draft, revision);
    members_close();

    copy_journal();
    assert(members_open("replay"));
    check_body(&draft, revision);
    members_close();
    assert(!queries);
    puts("PASS: live and replayed draft positions, failed append, removal and replacement");
    return 0;
}
