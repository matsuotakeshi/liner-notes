#include "batch_core.h"
#include "batch_protocol.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
static void selected_sizes(void) {
    BatchSelection b = {0};
    assert(batch_add_sized(&b, 3, 2, 15));
    assert(batch_add_sized(&b, 7, 2, 19));
    batch_downloaded(&b, 7);
    assert(batch_add_sized(&b, 7, 1, UINT32_MAX));
    assert(b.count == 2 && b.sizes[1] == UINT32_MAX && b.done[1]);
    BatchSelection before = b;
    assert(!batch_add_sized(&b, 8, 2, 23));
    batch_remove(&b, 9);
    assert(!memcmp(&before, &b, sizeof(b)));
    batch_remove(&b, 3);
    assert(b.ids[0] == 7 && b.sizes[0] == UINT32_MAX && b.done[0] && !b.sizes[1]);
    assert(batch_add(&b, 7, 2) && b.sizes[0] == UINT32_MAX);
    assert(batch_add(&b, 3, 2) && !b.sizes[1]);
    batch_replace(&b, &(BatchIds){{3, 7}, 2});
    assert(!b.sizes[0] && !b.sizes[1]);
    assert(batch_add_sized(&b, 3, 2, 17));
    batch_reset(&b);
    assert(!b.sizes[0] && !b.count);
}

static void selection(void) {
    BatchSelection b = {0};
    assert(!batch_add(&b, 0, 16));
    assert(!batch_add(&b, 1, 0));
    assert(batch_add(&b, 10, 2) && batch_add(&b, 20, 2));
    batch_downloaded(&b, 20);
    b.copied[1] = 1;
    BatchSelection before = b;
    assert(batch_add(&b, 20, 1) && !memcmp(&b, &before, sizeof(b)));
    assert(!batch_add(&b, 30, 2) && !memcmp(&b, &before, sizeof(b)));
    batch_remove(&b, 999);
    batch_downloaded(&b, 999);
    assert(!memcmp(&b, &before, sizeof(b)));
    batch_remove(&b, 10);
    assert(b.count == 1 && b.ids[0] == 20 && b.done[0] && b.copied[0]);
    assert(batch_add(&b, 10, 16));
    assert(!b.done[1] && !b.copied[1] && b.ids[1] == 10);
    batch_remove(&b, 20);
    assert(b.count == 1 && b.ids[0] == 10 && !b.done[0] && !b.copied[0]);
    batch_reset(&b);
    BatchSelection zero = {0};
    assert(!memcmp(&b, &zero, sizeof(b)));
    for (unsigned i = 1; i <= 16; i++) {
        assert(batch_add(&b, i, 100));
    }
    before = b;
    assert(!batch_add(&b, 17, 100) && !memcmp(&b, &before, sizeof(b)));
    BatchIds all = batch_ids(&b, 0);
    assert(all.count == 16 && all.ids[15] == 16);
}
static void remove_at_copy_cursor(unsigned count, unsigned cursor) {
    BatchSelection original = {0};
    for (unsigned i = 0; i < count; i++) {
        assert(batch_add_sized(&original, i + 1, BATCH_CAPACITY, 100 + i));
        if (i % 2) {
            batch_downloaded(&original, i + 1);
        }
    }
    uint32_t next;
    assert(batch_copy_begin(&original, "dest", &next) == 1 && next == 1);
    for (unsigned i = 0; i < cursor; i++) {
        batch_copy_complete(&original);
    }
    for (unsigned removed = 0; removed < count; removed++) {
        BatchSelection b = original;
        batch_remove(&b, removed + 1);
        assert(b.count == count - 1 && b.copy_at == cursor - (removed < cursor));
        assert(!strcmp(b.copy_path, "dest"));
        for (unsigned i = 0; i < b.count; i++) {
            unsigned old = i + (i >= removed);
            assert(b.ids[i] == old + 1 && b.sizes[i] == 100 + old);
            assert(b.done[i] == old % 2 && b.copied[i] == (old < cursor));
        }
        assert(!b.ids[b.count] && !b.sizes[b.count]);
        assert(!b.done[b.count] && !b.copied[b.count]);
    }
}

static void duplicate_batch_ids(void) {
    /* Legacy input may repeat an ID. Refresh/remove the first, acknowledge all. */
    BatchSelection b = {0};
    batch_replace(&b, &(BatchIds){{5, 8, 5}, 3});
    assert(batch_add_sized(&b, 5, 1, 123) && b.sizes[0] == 123 && !b.sizes[2]);
    batch_downloaded(&b, 5);
    assert(b.done[0] && !b.done[1] && b.done[2]);
    batch_remove(&b, 5);
    assert(b.count == 2 && b.ids[0] == 8 && b.ids[1] == 5 && b.done[1] && !b.sizes[1]);
}

/** Remove any position before, at or after the next copy, including a finished copy. */
static void remove_during_copy(void) {
    for (unsigned count = 1; count <= BATCH_CAPACITY; count++) {
        for (unsigned cursor = 0; cursor <= count; cursor++) {
            remove_at_copy_cursor(count, cursor);
        }
    }
    duplicate_batch_ids();
}

/** Replacing a completed selection keeps only the destination, even at the count cap. */
static void replace_completed_selection(void) {
    BatchSelection b = {0};
    BatchIds replacement = {.count = BATCH_CAPACITY + 1};
    for (unsigned i = 0; i < BATCH_CAPACITY; i++) {
        assert(batch_add_sized(&b, i + 1, BATCH_CAPACITY, 100 + i));
        batch_downloaded(&b, i + 1);
        replacement.ids[i] = BATCH_CAPACITY - i;
    }
    uint32_t next;
    assert(batch_copy_begin(&b, "dest", &next) == 1);
    for (unsigned i = 0; i < BATCH_CAPACITY; i++) {
        assert(next == i + 1);
        next = batch_copy_complete(&b);
    }
    assert(!next && b.copy_at == BATCH_CAPACITY);
    batch_replace(&b, &replacement);
    assert(b.count == BATCH_CAPACITY && !b.copy_at && !strcmp(b.copy_path, "dest"));
    for (unsigned i = 0; i < b.count; i++) {
        assert(b.ids[i] == replacement.ids[i]);
        assert(!b.sizes[i] && !b.done[i] && !b.copied[i]);
    }
    assert(batch_copy_begin(&b, "dest", &next) == 1 && next == replacement.ids[0]);
}

static void transfer_and_copy(void) {
    BatchSelection b = {0}, other = {0};
    uint32_t next;
    assert(batch_add(&b, 1, 16) && batch_add(&b, 2, 16) && batch_add(&b, 3, 16));
    batch_downloaded(&b, 2);
    batch_downloaded(&b, 2);
    batch_downloaded(&other, 2);
    BatchIds pending = batch_ids(&b, 1);
    assert(pending.count == 2 && pending.ids[0] == 1 && pending.ids[1] == 3 && !other.count);
    assert(batch_copy_begin(&b, "tools", &next) == 1 && next == 1);
    assert(batch_copy_complete(&b) == 2);
    assert(b.copied[0] && !b.copied[1]);
    /* Failed second copy does not acknowledge it; same destination retries it. */
    assert(batch_copy_begin(&b, "tools", &next) == 1 && next == 2);
    assert(batch_copy_complete(&b) == 3 && batch_copy_complete(&b) == 0);
    assert(batch_copy_complete(&b) == 0); /* no out-of-bounds write after completion */
    assert(batch_copy_begin(&b, "tools", &next) == 0 && !next);
    pending = batch_ids(&b, 1);
    assert(pending.count == 2); /* copies never count as downloads */
    assert(batch_copy_begin(&b, "other", &next) == 1 && next == 1 && !b.copied[0] && b.done[1]);
    BatchSelection before = b;
    char long_path[50];
    memset(long_path, 'p', 49);
    long_path[49] = 0;
    const char *bad[] = {"", long_path, "bad\npath", "bad\177path"};
    for (unsigned i = 0; i < 4; i++) {
        assert(batch_copy_begin(&b, bad[i], &next) == -1 && !next &&
               !memcmp(&before, &b, sizeof(b)));
    }
    assert(batch_copy_begin(&b, NULL, &next) == -1 && !next && !memcmp(&before, &b, sizeof(b)));
    BatchSelection boundary = b;
    assert(batch_copy_begin(&boundary, "\200\377", &next) == 1 && next == 1);
    assert(!strcmp(boundary.copy_path, "\200\377"));
    assert(batch_copy_begin(&boundary, long_path + 1, &next) == 1 && next == 1);
    assert(!strcmp(boundary.copy_path, long_path + 1));
    assert(batch_copy_begin(&other, "tools", &next) == -1);
    batch_downloaded(&b, 1);
    batch_downloaded(&b, 3);
    assert(!batch_ids(&b, 1).count);
    batch_remove(&b, 2);
    assert(batch_add(&b, 2, 16));
    pending = batch_ids(&b, 1);
    assert(pending.count == 1 && pending.ids[0] == 2);
    BatchIds replacement = {{7, 8}, 2};
    batch_replace(&b, &replacement);
    assert(b.count == 2 && b.ids[0] == 7 && !b.done[0] && !b.copied[0] &&
           !strcmp(b.copy_path, "other"));
    assert(batch_copy_begin(&b, "other", &next) == 1 && next == 7);
    batch_reset(&b);
    assert(!b.count && !*b.copy_path && !b.copy_at);
}
static void protocol(void) {
    struct {
        const char *input;
        unsigned count;
    } cases[] = {{"", 0},
                 {" 1 2\r\n", 2},
                 {" 1  2", 1},
                 {" 1x 2", 1},
                 {" 0 1", 0},
                 {" 01 2", 2},
                 {" 2147483647", 1},
                 {" 2147483648", 0},
                 {" 1 1", 2},
                 {"1 2", 0},
                 {" 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17", 16}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        assert(batch_response_ids(cases[i].input).count == cases[i].count);
    }
    BatchIds partial = batch_response_ids(" 000001 2147483647 2147483648 5");
    assert(partial.count == 2 && partial.ids[0] == 1 && partial.ids[1] == 2147483647u);
    BatchIds ids = batch_response_ids(" 7 8 9");
    char out[192];
    assert(batch_format_ids(&ids, out, sizeof(out)) && !strcmp(out, "7,8,9"));
    for (size_t n = 1; n <= 5; n++) {
        assert(!batch_format_ids(&ids, out, n) && !*out);
    }
    assert(batch_format_ids(&ids, out, 6));
    assert(!batch_format_ids(&ids, out, 0) && !strcmp(out, "7,8,9"));
    ids.count = 0;
    assert(batch_format_ids(&ids, out, 1) && !*out);
    ids.count = 16;
    for (unsigned i = 0; i < 16; i++) {
        ids.ids[i] = UINT32_MAX;
    }
    assert(batch_format_ids(&ids, out, sizeof(out)) && strlen(out) == 175);
    char attachments[176] = "previous";
    assert(!batch_format_attachments(ids.ids, 0, attachments, sizeof(attachments)));
    assert(!strcmp(attachments, "previous"));
    assert(batch_format_attachments(ids.ids, 16, attachments, sizeof(attachments)));
    assert(!strcmp(attachments, out));
    assert(!batch_format_attachments(ids.ids, 16, attachments, 175) && !*attachments);
    assert(!batch_format_attachments(ids.ids, 17, attachments, sizeof(attachments)));
    assert(!*attachments);
    ids.count = 17;
    assert(!batch_format_ids(&ids, out, sizeof(out)) && !*out);
    uint32_t id;
    assert(batch_download_receipt("DOWNLOADED 42\r\n", &id) && id == 42);
    assert(batch_download_receipt("DOWNLOADED 42 extra", &id) &&
           id == 42); /* preserve old helper grammar */
    assert(!batch_download_receipt("ERR transfer failed", &id) && !id);
    assert(!batch_download_receipt("UPLOADED 42", &id) && !id);
}
static void pending_text(void) {
    BatchSelection b = {0};
    char text[5] = "prev";
    unsigned count = 42;
    assert(!batch_format_pending(&b, text, 0, &count) && !count && !strcmp(text, "prev"));
    assert(batch_format_pending(&b, text, sizeof(text), &count) && !count && !*text);
    batch_replace(&b, &(BatchIds){{12, 8, 5}, 3});
    batch_downloaded(&b, 8);
    b.copied[0] = 1;
    assert(batch_format_pending(&b, text, sizeof(text), &count));
    assert(count == 2 && !strcmp(text, "12,5"));
    assert(!batch_format_pending(&b, text, sizeof(text) - 1, &count));
    assert(!count && !*text);
    assert(b.copied[0] && b.done[1] && b.count == 3);
}

/** Use the mask itself to predict transfer text, independently of the pending-ID list. */
static void check_retry(const BatchSelection *selection, unsigned mask) {
    BatchSelection b = *selection;
    char expected[64] = {0}, actual[64];
    unsigned count = 0;
    unsigned first_copy = 0;
    strcpy(b.copy_path, "same");
    for (unsigned i = 0; i < 16; i++) {
        /* The opposite receipts force download and copy to consult different state. */
        b.copied[i] = !(mask & (1u << i));
        if (b.copied[i]) {
            size_t used = strlen(expected);
            int n =
                snprintf(expected + used, sizeof(expected) - used, "%s%u", count ? "," : "", i + 1);
            assert(n > 0 && (size_t)n < sizeof(expected) - used);
            count++;
        } else if (!first_copy) {
            first_copy = i + 1;
        }
    }
    unsigned pending;
    assert(batch_format_pending(&b, actual, strlen(expected) + 1, &pending));
    assert(count == pending && !strcmp(expected, actual));
    assert(batch_download_complete(&b, 1) == !pending);
    assert(!batch_format_pending(&b, actual, strlen(expected), &pending) && !pending);
    assert(!*actual);
    uint32_t next;
    assert(batch_copy_begin(&b, "same", &next) == (first_copy != 0));
    assert(next == first_copy);
    assert(batch_download_complete(&b, 1) == !count);
}

static void completion_orders(void) {
    /* All 16-file subsets: pending list must contain only the unacknowledged
     * IDs in original order, regardless of reverse/repeated completion. */
    for (unsigned mask = 0; mask < 65536; mask++) {
        BatchSelection b = {0};
        for (unsigned n = 1; n <= 16; n++) {
            assert(batch_add(&b, n, 16));
        }
        for (unsigned n = 16; n; n--) {
            if (mask & (1u << (n - 1))) {
                batch_downloaded(&b, n);
                batch_downloaded(&b, n);
            }
        }
        BatchIds pending = batch_ids(&b, 1);
        unsigned at = 0;
        for (unsigned n = 1; n <= 16; n++) {
            if (!(mask & (1u << (n - 1)))) {
                assert(pending.ids[at++] == n);
            }
        }
        assert(at == pending.count);
        check_retry(&b, mask);
        assert(!batch_download_complete(&b, 0));
        assert(batch_download_complete(&b, 1) == (mask == 65535));
    }
}
int main(void) {
    BatchSelection empty = {0};
    assert(!batch_download_complete(&empty, 0));
    assert(batch_download_complete(&empty, 1));
    selected_sizes();
    selection();
    remove_during_copy();
    replace_completed_selection();
    transfer_and_copy();
    protocol();
    pending_text();
    completion_orders();
    puts(
        "PASS: batch selection/capacity, per-ID receipts, copy resume/destination changes, protocol bounds and 65536 completion subsets");
    return 0;
}
