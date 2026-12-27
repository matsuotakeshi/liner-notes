#include "activity_repository.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
extern unsigned gather_limit;
static unsigned validations;
int activity_open(const char *);
void activity_close(void);
/* Replay identity and text validation seams; the Core unit and socket tests
 * exercise actual admission. This test exercises the real durable journal. */
const char *members_name(uint32_t id) {
    return id == 1 || id == 2 ? "member" : NULL;
}
int activity_gather_valid(const char *s) {
    validations++;
    size_t n = strlen(s);
    return n >= 2 && !strcmp(s + n - 2, "\r\n");
}

/* The Python fixture supplies a valid first row. A malformed second row must
 * never reach activity validation. A rejected action must stop replay too. */
static void check_replay(const char *base, const char *mode) {
    int valid = !strcmp(mode, "valid");
    int rejected = !strcmp(mode, "rejected");
    assert(valid || rejected || !strcmp(mode, "damaged"));
    assert(activity_open(base) == valid);
    assert(activity_repository_ready() == valid);
    assert(validations == (valid || rejected ? 2u : 1u));
    ActivityRecord item;
    if (valid) {
        assert(activity_repository_count() == 2 && activity_repository_read(1, &item));
        assert(item.sequence == 2 && item.actor == 2 && item.time == UINT64_MAX);
        assert(strlen(item.body) == ACTIVITY_BODY);
        assert(!strcmp(item.body + ACTIVITY_BODY - 2, "\r\n"));
    } else {
        assert(!activity_repository_read(0, &item));
    }
    activity_close();
}

/* Audit rows occupy journal sequence numbers but not GATHER positions.
 * Compare all logical cursors before and after each eviction. */
static void check_window(unsigned total) {
    unsigned kept = total < gather_limit ? total : gather_limit;
    assert(activity_repository_count() == kept);
    ActivityRecord entry;
    for (unsigned i = 0; i < kept; i++) {
        unsigned id = total - kept + i;
        char body[32];
        snprintf(body, sizeof(body), "entry %u\r\n", id);
        assert(activity_repository_read(i, &entry));
        assert(entry.sequence == id * 2 + 1 && entry.actor == 1 + id % 2);
        assert(!strcmp(entry.body, body));
    }
    memset(&entry, 1, sizeof(entry));
    assert(!activity_repository_read(kept, &entry));
    assert(!entry.sequence && !entry.actor && !entry.time && !entry.body[0]);
    assert(!activity_repository_read(UINT32_MAX, &entry));
    assert(!activity_repository_read(0, NULL));
}

static void check_gather_order(const char *base) {
    char path[4096];
    int bytes = snprintf(path, sizeof(path), "%s.gathers", base);
    assert(bytes > 0 && (size_t)bytes < sizeof(path));
    gather_limit = 3;
    assert(activity_open(path));
    check_window(0);
    for (unsigned i = 0; i < 11; i++) {
        char body[32];
        snprintf(body, sizeof(body), "entry %u\r\n", i);
        assert(activity_repository_append('G', 1 + i % 2, 0, body));
        check_window(i + 1);
        assert(activity_repository_append('A', 1, 0, "notice"));
        check_window(i + 1);
    }
    activity_close();

    const unsigned limits[] = {3, 1, 0, 5, 11, 12};
    for (size_t i = 0; i < sizeof(limits) / sizeof(limits[0]); i++) {
        gather_limit = limits[i];
        assert(activity_open(path));
        check_window(11);
        activity_close();
        assert(!activity_repository_count());
    }
    puts("PASS: GATHER order across repeated evictions, audit gaps and changed limits");
}

int main(int argc, char **argv) {
    if (argc == 3) {
        check_replay(argv[1], argv[2]);
        return 0;
    }
    assert(argc == 2);
    const char *base = argv[1];
    check_gather_order(base);
    ActivityRecord row;
    assert(!activity_repository_ready());
    gather_limit = 2;
    assert(activity_open(base) && activity_repository_ready());
    assert(activity_repository_append('G', 1, 0, "old\r\n"));
    assert(activity_repository_append('G', 2, 0, "retained\r\n"));
    assert(activity_repository_append('A', 1, 0, "notice"));
    assert(activity_repository_append('G', 1, 0, "new\r\n"));
    assert(activity_repository_count() == 2 && activity_repository_read(0, &row));
    assert(row.sequence == 2 && row.actor == 2 && !strcmp(row.body, "retained\r\n"));
    assert(activity_repository_read(1, &row) && row.sequence == 4 && !strcmp(row.body, "new\r\n"));
    assert(!activity_repository_read(2, &row));
    activity_close();
    assert(activity_open(base) && activity_repository_count() == 2);
    assert(activity_repository_read(0, &row) && row.sequence == 2);
    assert(activity_repository_append('K', 1, 42, "reason"));
    assert(activity_repository_append('S', 1, 30, "shutdown"));
    assert(activity_repository_append('C', 1, 0, ""));
    activity_close();
    assert(!activity_repository_ready());
    assert(!activity_repository_append('G', 1, 0, "closed\r\n"));
    puts("PASS: actual append journal, audit sequence, retention and restart");
    gather_limit = 1;
    assert(activity_open(base));
    assert(activity_repository_count() == 1);
    assert(activity_repository_read(0, &row) && row.sequence == 4);
    activity_close();
    gather_limit = 0;
    assert(activity_open(base));
    assert(!activity_repository_count());
    activity_close();
    assert(!activity_repository_ready());
    gather_limit = 2;
    assert(activity_open(base) && activity_repository_ready());
    assert(activity_repository_count() == 2);
    activity_close();
    char path[4096];
    assert(snprintf(path, sizeof(path), "%s.activity", base) > 0);
    FILE *f = fopen(path, "ab");
    assert(f);
    assert(fwrite("bad", 1, 3, f) == 3);
    assert(!fclose(f));
    assert(!activity_open(base));
    activity_close();
    f = fopen(path, "rb");
    assert(f);
    assert(!fseek(f, 0, SEEK_END));
    assert(ftell(f) == 8 + 7 * 4096 + 3);
    assert(!fclose(f));
    puts("PASS: retention reload/disable, damaged-tail refusal without repair or truncation");
    return 0;
}
