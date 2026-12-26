#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "app_limits.h"
#include "extras.h"
#include "store_limits.h"
#include "members.h"
#include "durable.h"
#include "record_bytes.h"
#include <stdlib.h>

/* RTEXTRA1 permits a timestamp and moderation anchor only on tagged article events. */
enum {
    EXTRA_TEXT_OFFSET = 20,
    EXTRA_TEXT_MAX = 320,
    EXTRA_TIME_OFFSET = EXTRA_TEXT_OFFSET + EXTRA_TEXT_MAX,
    EXTRA_ANCHOR_OFFSET = 348,
    EXTRA_PADDING_OFFSET = 352,
    EXTRA_CHECKSUM_OFFSET = 508,
    EXTRA_ROW_BYTES = 512
};

static int fd = -1, broken;
static uint32_t sequence;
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
    char handle[81], bio[EXTRA_TEXT_MAX + 1], fields[5][EXTRA_TEXT_MAX + 1];
} LegacyProfile;
static DbIndex legacy_db;
static LegacyProfile *legacy(uint32_t u) {
    return db_at(&legacy_db, u);
}
static const char field_keys[] = "ROIWK";

static int article_event(char kind) {
    return kind == 'D' || kind == 'T' || kind == 'A';
}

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

ExtrasArticleEdits extras_article_edits(uint32_t id) {
    if (!id || id >= extra_capacity) {
        return (ExtrasArticleEdits){"", ""};
    }
    const Extra *extra = extra_at(id);
    return (ExtrasArticleEdits){extra->title, extra->author};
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
        return n <= EXTRA_TEXT_MAX;
    }
    if ((kind == 'H' || kind == 'B') && id == actor && members_name(id)) {
        return n <= (kind == 'H' ? 80 : EXTRA_TEXT_MAX);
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

static int matches_record(const unsigned char row[EXTRA_ROW_BYTES], uint32_t number) {
    return record_fnv1a(row, EXTRA_CHECKSUM_OFFSET) == record_get32(row + EXTRA_CHECKSUM_OFFSET) &&
           record_get32(row + 4) == number;
}

/** Validate the text span before copying it. Untagged rows reserve the entire
 * tail, including the bytes used for metadata by newer article events. */
static int valid_payload(const unsigned char row[EXTRA_ROW_BYTES], uint32_t length) {
    if (length > EXTRA_TEXT_MAX || memchr(row + EXTRA_TEXT_OFFSET, 0, length)) {
        return 0;
    }
    size_t end = EXTRA_TEXT_OFFSET + length;
    if (!row[1]) {
        return record_zero_range(row, end, EXTRA_CHECKSUM_OFFSET);
    }
    return record_zero_range(row, end, EXTRA_TIME_OFFSET) &&
           record_zero_range(row, EXTRA_PADDING_OFFSET, EXTRA_CHECKSUM_OFFSET);
}

/** The combined number counts preceding moderation records and article edits.
 * The caller checks that the sum fits before publishing the index entry. */
static void index_event(uint32_t anchor, uint32_t record) {
    *audit_at(audit_count) = (AuditIndex){anchor + audit_count + 1, record};
    audit_count++;
}

/** Reconstruct an event's position without consulting current operator roles.
 * A rejected row aborts startup and extras_close discards the partial indexes. */
static int replay_extra(const unsigned char row[EXTRA_ROW_BYTES], uint32_t article_count) {
    char kind = (char)row[0];
    int event = article_event(kind);
    if (sequence == UINT32_MAX || !matches_record(row, sequence + 1) || row[1] > 1 || row[2] ||
        row[3] || (row[1] && !event)) {
        return 0;
    }
    uint32_t length = record_get32(row + 16);
    if (!valid_payload(row, length)) {
        return 0;
    }
    if (event) {
        uint32_t anchor = row[1] ? record_get32(row + EXTRA_ANCHOR_OFFSET) : 0;
        uint32_t moderation = moderation_count();
        if (anchor > moderation || audit_count >= UINT32_MAX - moderation ||
            (audit_count && anchor < audit_at(audit_count - 1)->global - audit_count)) {
            return 0;
        }
        index_event(anchor, sequence + 1);
    }
    uint32_t id = record_get32(row + 8);
    uint32_t actor = record_get32(row + 12);
    char text[EXTRA_TEXT_MAX + 1];
    memcpy(text, row + EXTRA_TEXT_OFFSET, length);
    text[length] = 0;
    if (!valid(kind, id, actor, text, article_count)) {
        return 0;
    }
    apply(kind, id, text);
    sequence++;
    return 1;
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
    unsigned char row[EXTRA_ROW_BYTES];
    int n;
    while ((n = dj_io(fd, row, sizeof(row), 0)) != 0) {
        if (n != EXTRA_ROW_BYTES || !replay_extra(row, count)) {
            goto fail;
        }
    }
    return 1;
fail:
    extras_close();
    return 0;
}

/** Append and sync one validated change. Keep profile fields untagged, even
 * when moderation records exist. The worker publishes indexes only on success. */
static int append_extra(char kind, uint32_t id, uint32_t actor, const char *text, uint32_t anchor) {
    unsigned char row[EXTRA_ROW_BYTES] = {0};
    row[0] = (unsigned char)kind;
    if (article_event(kind)) {
        time_t now = time(NULL);
        row[1] = 1;
        record_put64(row + EXTRA_TIME_OFFSET, now > 0 ? (uint64_t)now : 0);
        record_put32(row + EXTRA_ANCHOR_OFFSET, anchor);
    }
    size_t length = strlen(text);
    record_put32(row + 4, sequence + 1);
    record_put32(row + 8, id);
    record_put32(row + 12, actor);
    record_put32(row + 16, (uint32_t)length);
    memcpy(row + EXTRA_TEXT_OFFSET, text, length);
    record_put32(row + EXTRA_CHECKSUM_OFFSET, record_fnv1a(row, EXTRA_CHECKSUM_OFFSET));
    return dj_append_bytes(fd, row, sizeof(row));
}

int extras_set(char kind, uint32_t id, uint32_t actor, const char *text) {
    if (fd < 0 || broken || !valid(kind, id, actor, text, CONTENT_ID_MAX)) {
        return 0;
    }
    int event = article_event(kind);
    if (event && extra_capacity <= (size_t)id) {
        extra_capacity = (size_t)id + 1;
    }
    if (kind == 'D' && (*extra_at(id)).removed) {
        return 1;
    }
    if (sequence == UINT32_MAX) {
        broken = 1;
        return 0;
    }
    /* The board worker serializes both journals. Use one anchor for the
     * capacity check, the durable row and its combined history number. */
    uint32_t anchor = event ? moderation_count() : 0;
    if ((event && audit_count >= UINT32_MAX - anchor) ||
        !append_extra(kind, id, actor, text, anchor)) {
        broken = 1;
        return 0;
    }
    apply(kind, id, text);
    sequence++;
    if (event) {
        index_event(anchor, sequence);
    }
    return 1;
}

int extras_audit_entry(uint32_t global, ModerationEntry *entry, uint32_t *moderation_sequence) {
    uint32_t lo = 0, hi = audit_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (audit_at(mid)->global < global) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    *moderation_sequence = global - lo;
    if (lo == audit_count) {
        return 1;
    }
    AuditIndex indexed = *audit_at(lo);
    if (indexed.global != global) {
        return 1;
    }
    unsigned char row[EXTRA_ROW_BYTES];
    int64_t offset = 8 + ((int64_t)indexed.record - 1) * EXTRA_ROW_BYTES;
    if (fd < 0 || broken || DJ_SEEK(fd, offset, SEEK_SET) < 0 ||
        dj_io(fd, row, sizeof(row), 0) != EXTRA_ROW_BYTES || !matches_record(row, indexed.record) ||
        !article_event((char)row[0])) {
        broken = 1;
        return 0;
    }
    memset(entry, 0, sizeof(*entry));
    entry->sequence = global;
    entry->kind = (char)row[0];
    entry->target = record_get32(row + 8);
    entry->actor = record_get32(row + 12);
    entry->time = row[1] ? record_get64(row + EXTRA_TIME_OFFSET) : 0;
    *moderation_sequence = 0;
    return 1;
}
