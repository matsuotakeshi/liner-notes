#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "app_limits.h"
#include "extras.h"
#include "store_limits.h"
#include "members.h"
#include "durable.h"
#include "record_bytes.h"
#include <stdlib.h>

static int fd = -1, broken;
static uint32_t sequence, article_limit;
typedef struct {
    uint32_t global, record;
} AuditIndex;
#include "db_index.h"
static DbIndex audit_db, extra_db;
static AuditIndex *audit_at(uint32_t id) {
    if (!audit_db.sql) {
        db_open(&audit_db, NULL, "", sizeof(AuditIndex));
    }
    return db_at(&audit_db, id);
}
static uint32_t audit_count;

uint32_t extras_audit_count(void) {
    return audit_count;
}
typedef struct Extra {
    unsigned char removed;
    char title[81], author[33];
} Extra;
static Extra *extra_at(uint32_t id) {
    if (!extra_db.sql) {
        db_open(&extra_db, NULL, "", sizeof(Extra));
    }
    return db_at(&extra_db, id);
}
static size_t extra_capacity;
typedef struct {
    char handle[81], bio[321], fields[5][321];
} LegacyProfile;
static DbIndex legacy_db;
static LegacyProfile *legacy(uint32_t u) {
    return db_at(&legacy_db, u);
}
static const char field_keys[] = "ROIWK";

const char *extras_field(uint32_t user, unsigned field) {
    return user && user <= MEMBER_MAX && field < 5 ? legacy(user)->fields[field] : "";
}
int extras_profile_match(uint32_t user, const char *query) {
    for (unsigned i = 0; i < 5; i++) {
        if (strstr(extras_field(user, i), query)) {
            return 1;
        }
    }
    return 0;
}
void extras_close(void) {
    db_close(&legacy_db);
    if (fd >= 0) {
        DJ_CLOSE(fd);
    }
    fd = -1;
    db_close(&audit_db);
    db_close(&extra_db);
    audit_count = 0;
    extra_capacity = 0;
}
int extras_descriptor(void) {
    return fd;
}
int extras_broken(void) {
    return broken;
}
int extras_removed(uint32_t id) {
    return id && id < extra_capacity && (*extra_at(id)).removed;
}
const char *extras_title(uint32_t id) {
    return id && id < extra_capacity ? (*extra_at(id)).title : "";
}
const char *extras_author(uint32_t id) {
    return id && id < extra_capacity ? (*extra_at(id)).author : "";
}
const char *extras_handle(uint32_t id) {
    return id && id <= MEMBER_MAX ? legacy(id)->handle : "";
}
const char *extras_bio(uint32_t id) {
    return id && id <= MEMBER_MAX ? legacy(id)->bio : "";
}
static int valid(char kind, uint32_t id, uint32_t actor, const char *text, uint32_t limit) {
    if (!members_name(actor)) {
        return 0;
    }
    size_t n = strlen(text);
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        if (*p < 32 || *p == 127) {
            return 0;
        }
    }
    if (kind == 'A') {
        return id && id <= limit && n > 0 && n <= 32 && members_find(text);
    }
    if (kind == 'D' || kind == 'T') {
        return id && id <= limit &&
               (kind == 'D' ? n == 0 : (n > 0 && n <= 80 && !extras_removed(id)));
    }
    if (kind && strchr(field_keys, kind) && id == actor && members_name(id)) {
        return n <= 320;
    }
    if ((kind == 'H' || kind == 'B') && id == actor && members_name(id)) {
        return n <= (kind == 'H' ? 80 : 320);
    }
    return 0;
}
static void apply(char kind, uint32_t id, const char *text) {
    if (kind == 'D') {
        (*extra_at(id)).removed = 1;
    } else if (kind == 'A') {
        strcpy((*extra_at(id)).author, text);
    } else if (kind == 'T') {
        strcpy((*extra_at(id)).title, text);
    } else if (kind == 'H') {
        strcpy(legacy(id)->handle, text);
    } else if (kind == 'B') {
        strcpy(legacy(id)->bio, text);
    } else {
        const char *key = strchr(field_keys, kind);
        if (key) {
            strcpy(legacy(id)->fields[key - field_keys], text);
        }
    }
}
int extras_open(const char *board_path, uint32_t count) {
    char path[4096];
    int size = snprintf(path, sizeof(path), "%s.extras", board_path);
    if (size < 0 || (size_t)size >= sizeof(path)) {
        return 0;
    }
    db_close(&extra_db);
    extra_capacity = (size_t)count + 1;
    db_close(&legacy_db);
    db_open(&legacy_db, board_path, "legacy-profile-index", sizeof(LegacyProfile));
    broken = 0;
    sequence = 0;
    article_limit = count;
#ifdef _WIN32
    fd = DJ_OPEN(path);
#else
    fd = storage_open(path, O_RDWR | O_CREAT, 0600);
#endif
    if (fd < 0) {
        return 0;
    }
    if (!dj_prepare(fd, path, "RTEXTRA1")) {
        goto fail;
    }
    unsigned char row[512];
    int n;
    while ((n = dj_io(fd, row, sizeof(row), 0)) != 0) {
        if (n != 512 || record_fnv1a(row, 508) != record_get32(row + 508) || row[1] > 1 || row[2] ||
            row[3] || (row[1] && row[0] != 'D' && row[0] != 'T' && row[0] != 'A')) {
            goto fail;
        }
        uint32_t seq = record_get32(row + 4), id = record_get32(row + 8),
                 actor = record_get32(row + 12), len = record_get32(row + 16);
        if (sequence == UINT32_MAX || seq != sequence + 1 || len > 320 ||
            memchr(row + 20, 0, len)) {
            goto fail;
        }
        for (size_t i = 20 + len; i < 508; i++) {
            if ((!row[1] || i < 340 || i >= 352) && row[i]) {
                goto fail;
            }
        }
        if (row[0] == 'D' || row[0] == 'T' || row[0] == 'A') {
            uint32_t anchor = row[1] ? record_get32(row + 348) : 0;
            if (anchor > moderation_count() || audit_count >= UINT32_MAX - moderation_count() ||
                (audit_count && anchor < (*audit_at(audit_count - 1)).global - audit_count)) {
                goto fail;
            }
            (*audit_at(audit_count)) = (AuditIndex){anchor + audit_count + 1, seq};
            audit_count++;
        }
        char text[321];
        memcpy(text, row + 20, len);
        text[len] = 0;
        if (!valid((char)row[0], id, actor, text, article_limit)) {
            goto fail;
        }
        apply((char)row[0], id, text);
        sequence++;
    }
    return 1;
fail:
    extras_close();
    return 0;
}
int extras_set(char kind, uint32_t id, uint32_t actor, const char *text) {
    if (fd < 0 || broken || !valid(kind, id, actor, text, CONTENT_ID_MAX)) {
        return 0;
    }
    if ((kind == 'D' || kind == 'T' || kind == 'A') && extra_capacity <= (size_t)id) {
        extra_capacity = (size_t)id + 1;
    }
    if (kind == 'D' && (*extra_at(id)).removed) {
        return 1;
    }
    if (sequence == UINT32_MAX) {
        broken = 1;
        return 0;
    }
    int event = kind == 'D' || kind == 'T' || kind == 'A';
    if (event && audit_count >= UINT32_MAX - moderation_count()) {
        broken = 1;
        return 0;
    }
    unsigned char row[512] = {0};
    row[0] = (unsigned char)kind;
    if (event) {
        time_t now = time(NULL);
        uint64_t stamp = now > 0 ? (uint64_t)now : 0;
        row[1] = 1;
        record_put64(row + 340, stamp);
        record_put32(row + 348, moderation_count());
    }
    record_put32(row + 4, sequence + 1);
    record_put32(row + 8, id);
    record_put32(row + 12, actor);
    record_put32(row + 16, (uint32_t)strlen(text));
    memcpy(row + 20, text, strlen(text));
    record_put32(row + 508, record_fnv1a(row, 508));
    if (!dj_append_bytes(fd, row, sizeof(row))) {
        broken = 1;
        return 0;
    }
    apply(kind, id, text);
    sequence++;
    if (event) {
        (*audit_at(audit_count)) = (AuditIndex){moderation_count() + audit_count + 1, sequence};
        audit_count++;
    }
    return 1;
}

int extras_audit_entry(uint32_t global, ModerationEntry *entry, uint32_t *moderation_sequence) {
    uint32_t lo = 0, hi = audit_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if ((*audit_at(mid)).global < global) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    *moderation_sequence = global - lo;
    if (lo == audit_count || (*audit_at(lo)).global != global) {
        return 1;
    }
    unsigned char row[512];
    if (fd < 0 || broken ||
        DJ_SEEK(fd, 8 + (int64_t)((*audit_at(lo)).record - 1) * 512, SEEK_SET) < 0 ||
        dj_io(fd, row, sizeof(row), 0) != 512 ||
        record_fnv1a(row, 508) != record_get32(row + 508) ||
        record_get32(row + 4) != (*audit_at(lo)).record ||
        (row[0] != 'D' && row[0] != 'T' && row[0] != 'A')) {
        broken = 1;
        return 0;
    }
    memset(entry, 0, sizeof(*entry));
    entry->sequence = global;
    entry->kind = (char)row[0];
    entry->target = record_get32(row + 8);
    entry->actor = record_get32(row + 12);
    entry->time = row[1] ? record_get64(row + 340) : 0;
    *moderation_sequence = 0;
    return 1;
}
