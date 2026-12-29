#define _POSIX_C_SOURCE 200809L
#include "activity_repository.h"
#include "durable.h"
#include "members.h"
#include <stdlib.h>
static Durable journal = {-1, 0, 0};
_Static_assert(ACTIVITY_BODY >= DJ_TEXT, "GATHER records must fit the journal text");
typedef struct {
    ActivityRecord *rows;
    unsigned count, oldest, capacity;
} GatherHistory;
static GatherHistory gathers;
unsigned gather_limit = 16;

/* The configured capacity (0..1000) is fixed between open and close.
 * Only nonempty storage has slots. Cursor zero always names the oldest row. */
static unsigned gather_slot(unsigned cursor) {
    return (gathers.oldest + cursor) % gathers.capacity;
}

static void retain_gather(const DurableRow *row) {
    if (!gathers.capacity) {
        return;
    }
    ActivityRecord *record = &gathers.rows[gather_slot(gathers.count)];
    *record = (ActivityRecord){.sequence = row->sequence, .actor = row->actor, .time = row->time};
    strcpy(record->body, row->text);
    if (gathers.count == gathers.capacity) {
        gathers.oldest = gather_slot(1);
    } else {
        gathers.count++;
    }
}

static int apply(void *ctx, const DurableRow *r) {
    (void)ctx;
    if (!members_name(r->actor)) {
        return 0;
    }
    if (r->kind != 'G') {
        return strchr("AKSC", r->kind) != NULL;
    }
    if (!activity_gather_valid(r->text)) {
        return 0;
    }
    retain_gather(r);
    return 1;
}

int activity_open(const char *base) {
    gathers.count = 0;
    gathers.oldest = 0;
    gathers.capacity = gather_limit;
    char path[4096];
    int n = snprintf(path, sizeof(path), "%s.activity", base);
    if (n < 0 || (size_t)n >= sizeof(path)) {
        return 0;
    }
    if (gathers.capacity) {
        gathers.rows = calloc(gathers.capacity, sizeof(*gathers.rows));
        if (!gathers.rows) {
            return 0;
        }
    }
    if (!dj_open(&journal, path, "LNACTV01", apply, NULL)) {
        free(gathers.rows);
        gathers.rows = NULL;
        return 0;
    }
    return 1;
}

void activity_close(void) {
    dj_close(&journal);
    free(gathers.rows);
    gathers = (GatherHistory){0};
}

int activity_repository_ready(void) {
    return journal.fd >= 0 && !journal.broken;
}
unsigned activity_repository_limit(void) {
    return gather_limit;
}
unsigned activity_repository_count(void) {
    return gathers.count;
}
int activity_repository_read(unsigned cursor, ActivityRecord *out) {
    if (!out) {
        return 0;
    }
    if (!activity_repository_ready() || cursor >= gathers.count) {
        memset(out, 0, sizeof(*out));
        return 0;
    }
    *out = gathers.rows[gather_slot(cursor)];
    return 1;
}
int activity_repository_append(char kind, uint32_t actor, uint32_t target, const char *text) {
    if (!text || strlen(text) > DJ_TEXT || !kind || !strchr("GAKSC", kind)) {
        return 0;
    }
    DurableRow row = {0};
    row.kind = kind;
    row.actor = actor;
    row.target = target;
    strcpy(row.text, text);
    if (!dj_append(&journal, &row)) {
        return 0;
    }
    return kind != 'G' || apply(NULL, &row);
}
