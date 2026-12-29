#include "batch_protocol.h"
#include "decimal_input.h"
#include <stdio.h>

BatchIds batch_response_ids(const char *p) {
    BatchIds ids = {0};
    while (*p == ' ' && ids.count < BATCH_CAPACITY) {
        const char *tail;
        uint32_t id;
        if (!decimal_content_prefix(++p, &id, &tail)) {
            break;
        }
        ids.ids[ids.count++] = id;
        p = tail;
    }
    return ids;
}
static int format_ids(const uint32_t *ids, unsigned count, char *out, size_t size) {
    if (!size) {
        return 0;
    }
    out[0] = 0;
    if (count > BATCH_CAPACITY) {
        return 0;
    }
    size_t used = 0;
    for (unsigned i = 0; i < count; i++) {
        int n = snprintf(out + used, size - used, "%s%u", i ? "," : "", ids[i]);
        if (n < 0 || (size_t)n >= size - used) {
            out[0] = 0;
            return 0;
        }
        used += (size_t)n;
    }
    return 1;
}

int batch_format_ids(const BatchIds *ids, char *out, size_t size) {
    return format_ids(ids->ids, ids->count, out, size);
}

int batch_format_pending(const BatchSelection *batch, char *out, size_t size, unsigned *count) {
    BatchIds pending = batch_ids(batch, 1);
    int ok = batch_format_ids(&pending, out, size);
    *count = ok ? pending.count : 0;
    return ok;
}

int batch_format_attachments(const uint32_t *ids, unsigned count, char *out, size_t size) {
    return count && format_ids(ids, count, out, size);
}

int batch_download_receipt(const char *text, uint32_t *id) {
    unsigned value = 0;
    *id = 0;
    if (sscanf(text, "DOWNLOADED %u", &value) != 1) {
        return 0;
    }
    *id = value;
    return 1;
}
