#include "batch_core.h"
#include <string.h>
void batch_reset(BatchSelection *b) {
    memset(b, 0, sizeof(*b));
}
/** Selection edits affect the first occurrence. Download receipts apply to every match. */
static unsigned first_index(const BatchSelection *b, uint32_t id) {
    unsigned i = 0;
    while (i < b->count && b->ids[i] != id) {
        i++;
    }
    return i;
}

/** A new or vacated slot must not inherit the previous file's size or receipts. */
static void reset_slot(BatchSelection *b, unsigned i, uint32_t id) {
    b->ids[i] = id;
    b->sizes[i] = 0;
    b->done[i] = 0;
    b->copied[i] = 0;
}

static int select_file(BatchSelection *b, uint32_t id, unsigned limit, const uint32_t *bytes) {
    if (!id) {
        return 0;
    }
    unsigned i = first_index(b, id);
    if (i == b->count) {
        if (i >= BATCH_CAPACITY || i >= limit) {
            return 0;
        }
        reset_slot(b, i, id);
        b->count++;
    }
    if (bytes) {
        b->sizes[i] = *bytes;
    }
    return 1;
}
int batch_add(BatchSelection *b, uint32_t id, unsigned limit) {
    return select_file(b, id, limit, NULL);
}
int batch_add_sized(BatchSelection *b, uint32_t id, unsigned limit, uint32_t bytes) {
    return select_file(b, id, limit, &bytes);
}
void batch_remove(BatchSelection *b, uint32_t id) {
    unsigned i = first_index(b, id);
    if (i == b->count) {
        return;
    }
    size_t tail = b->count - i - 1;
    memmove(b->ids + i, b->ids + i + 1, tail * sizeof(b->ids[0]));
    memmove(b->sizes + i, b->sizes + i + 1, tail * sizeof(b->sizes[0]));
    memmove(b->done + i, b->done + i + 1, tail * sizeof(b->done[0]));
    memmove(b->copied + i, b->copied + i + 1, tail * sizeof(b->copied[0]));
    b->count--;
    reset_slot(b, b->count, 0);
    if (i < b->copy_at) {
        b->copy_at--;
    }
}
void batch_replace(BatchSelection *b, const BatchIds *ids) {
    /* MATCH replaces selection/receipts; remembered destination remains local. */
    memset(b->ids, 0, sizeof(b->ids));
    memset(b->sizes, 0, sizeof(b->sizes));
    memset(b->done, 0, sizeof(b->done));
    memset(b->copied, 0, sizeof(b->copied));
    b->count = ids->count > BATCH_CAPACITY ? BATCH_CAPACITY : ids->count;
    b->copy_at = 0;
    memcpy(b->ids, ids->ids, b->count * sizeof(b->ids[0]));
}
void batch_downloaded(BatchSelection *b, uint32_t id) {
    for (unsigned i = 0; i < b->count; i++)
        if (b->ids[i] == id)
            b->done[i] = 1;
}
/** Skip acknowledged slots from the given position, keeping the two receipt sets separate. */
static unsigned next_pending(const unsigned char *receipts, unsigned at, unsigned count) {
    while (at < count && receipts[at]) {
        at++;
    }
    return at;
}

BatchIds batch_ids(const BatchSelection *b, int pending_only) {
    BatchIds out = {0};
    if (!pending_only) {
        out.count = b->count;
        memcpy(out.ids, b->ids, b->count * sizeof(out.ids[0]));
        return out;
    }
    unsigned i = next_pending(b->done, 0, b->count);
    while (i < b->count) {
        out.ids[out.count++] = b->ids[i];
        i = next_pending(b->done, i + 1, b->count);
    }
    return out;
}

int batch_download_complete(const BatchSelection *b, int transfer_ok) {
    return transfer_ok && next_pending(b->done, 0, b->count) == b->count;
}

static uint32_t copy_next(BatchSelection *b) {
    b->copy_at = next_pending(b->copied, b->copy_at, b->count);
    return b->copy_at < b->count ? b->ids[b->copy_at] : 0;
}

int batch_copy_begin(BatchSelection *b, const char *path, uint32_t *id) {
    *id = 0;
    if (!path || !*path || strlen(path) > BATCH_PATH_MAX || !b->count)
        return -1;
    for (const unsigned char *p = (const unsigned char *)path; *p; p++)
        if (*p < 32 || *p == 127)
            return -1;
    if (strcmp(path, b->copy_path))
        memset(b->copied, 0, sizeof(b->copied));
    strcpy(b->copy_path, path);
    b->copy_at = 0;
    *id = copy_next(b);
    return *id ? 1 : 0;
}
uint32_t batch_copy_complete(BatchSelection *b) {
    if (b->copy_at >= b->count)
        return 0;
    b->copied[b->copy_at++] = 1;
    return copy_next(b);
}
