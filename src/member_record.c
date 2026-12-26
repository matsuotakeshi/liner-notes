#include "member_record.h"
#include "member_removal.h"
#include "content_limits.h"
#include "record_bytes.h"
#include "terminal_limits.h"
#include <string.h>

enum { CHECKSUM_BYTES = 4, FIXED_PAYLOAD = MEMBER_ROW_BYTES - CHECKSUM_BYTES };

int member_record_seal(unsigned char *row, size_t size) {
    if (size < MEMBER_ROW_BYTES) {
        return 0;
    }
    size_t payload = size - CHECKSUM_BYTES;
    record_put32(row + payload, record_fnv1a(row, payload));
    return 1;
}

int member_record_checked_key(const unsigned char *row, size_t size, uint32_t *key) {
    if (size < MEMBER_ROW_BYTES) {
        return 0;
    }
    size_t payload = size - CHECKSUM_BYTES;
    if (record_get32(row + payload) != record_fnv1a(row, payload)) {
        return 0;
    }
    *key = record_get32(row + 4);
    return 1;
}

/** The key is an account ID except for a group move, which uses the source group. */
static void fixed_event(unsigned char *row, unsigned char tag, uint32_t id) {
    memset(row, 0, MEMBER_ROW_BYTES);
    row[0] = tag;
    record_put32(row + 4, id);
}

static void credential_event(unsigned char *row, unsigned char tag, uint32_t id) {
    fixed_event(row, tag, id);
    record_put32(row + MEMBER_ITERATIONS_OFFSET, MEMBER_PASSWORD_ITERATIONS);
}

static int valid_iterations(const unsigned char *row) {
    return record_get32(row + MEMBER_ITERATIONS_OFFSET) == MEMBER_PASSWORD_ITERATIONS;
}

int member_record_read_account(const unsigned char *row, MemberAccountRecord *out) {
    if ((row[0] != 'A' && row[0] != 'J') || row[1] != (row[0] == 'J') || !valid_iterations(row)) {
        return 0;
    }
    /* Legacy account rows may contain nonzero padding, unlike password changes. */
    memcpy(out->name, row + 8, sizeof(out->name) - 1);
    out->name[sizeof(out->name) - 1] = '\0';
    out->pending = row[1];
    return 1;
}

int member_record_read_password_actor(const unsigned char *row, uint32_t *actor) {
    if (!valid_iterations(row) || !record_zero_range(row, 1, 4) ||
        !record_zero_range(row, 92, FIXED_PAYLOAD)) {
        return 0;
    }
    uint32_t reset_actor = 0;
    if (row[0] == 'Q') {
        reset_actor = record_get32(row + 8);
        uint64_t when = record_get64(row + 12);
        if (!reset_actor || !when || when > MEMBER_TIME_MAX || !record_zero_range(row, 20, 40)) {
            return 0;
        }
    } else if (row[0] != 'P' || !record_zero_range(row, 8, 40)) {
        return 0;
    }
    *actor = reset_actor;
    return 1;
}

void member_record_password_init(unsigned char *row, uint32_t id, uint32_t actor, uint64_t when) {
    credential_event(row, actor ? 'Q' : 'P', id);
    if (actor) {
        record_put32(row + 8, actor);
        record_put64(row + 12, when);
    }
}

void member_record_account(unsigned char *row, uint32_t id, int pending, const char *name,
                           const unsigned char salt[MEMBER_SALT_BYTES],
                           const unsigned char hash[MEMBER_HASH_BYTES]) {
    credential_event(row, pending ? 'J' : 'A', id);
    row[1] = (unsigned char)pending;
    memcpy(row + 8, name, strlen(name));
    memcpy(row + MEMBER_SALT_OFFSET, salt, MEMBER_SALT_BYTES);
    memcpy(row + MEMBER_HASH_OFFSET, hash, MEMBER_HASH_BYTES);
}

void member_record_profile(unsigned char *row, uint32_t id) {
    fixed_event(row, 'p', id);
}

void member_record_removal(unsigned char *row, uint32_t id, unsigned kind, uint32_t actor,
                           uint64_t when) {
    fixed_event(row, 'X', id);
    row[8] = (unsigned char)kind;
    record_put32(row + 12, actor);
    record_put64(row + 16, when);
}

void member_record_seen(unsigned char *row, uint32_t id, uint32_t article, int seen) {
    fixed_event(row, 'R', id);
    record_put32(row + 8, article);
    row[12] = (unsigned char)seen;
}

/* A full record must carry valid dimensions. Never interpret an invalid f as F. */
int member_record_preferences_valid(const PreferenceRecord *value, int full) {
    if (value->language < 0 || value->language > 1 || value->pager < 0 || value->pager > 1) {
        return 0;
    }
    if (!full) {
        return value->columns == 0 && value->rows == 0;
    }
    return value->editor >= 0 && value->editor <= 1 && value->aux <= 15 &&
           terminal_size_valid(value->columns, value->rows);
}

int member_record_read_preferences(const unsigned char *row, PreferenceRecord *out) {
    if (row[0] != 'F' && row[0] != 'f') {
        return 0;
    }
    int full = row[0] == 'f';
    if (!record_zero_range(row, 1, 4) || !record_zero_range(row, full ? 20 : 10, FIXED_PAYLOAD)) {
        return 0;
    }
    PreferenceRecord value = {.language = row[8], .pager = row[9]};
    if (full) {
        value.editor = row[10];
        value.aux = row[11];
        value.columns = record_get32(row + 12);
        value.rows = record_get32(row + 16);
    }
    if (!member_record_preferences_valid(&value, full)) {
        return 0;
    }
    *out = value;
    return 1;
}

/* The same 128-byte event is sealed by append or by the offline snapshot writer. */
void member_record_preferences(unsigned char *row, uint32_t id, const PreferenceRecord *value) {
    fixed_event(row, value->columns ? 'f' : 'F', id);
    row[8] = (unsigned char)value->language;
    row[9] = (unsigned char)value->pager;
    if (value->columns) {
        row[10] = (unsigned char)value->editor;
        row[11] = (unsigned char)value->aux;
        record_put32(row + 12, value->columns);
        record_put32(row + 16, value->rows);
    }
}

int member_record_read_notification(const unsigned char *row, NotificationRecord *out) {
    if (row[0] != 'C' && row[0] != 'N' && row[0] != 'M') {
        return 0;
    }
    if (row[8] > 1 || !record_zero_range(row, 1, 4)) {
        return 0;
    }
    uint32_t target = 0;
    if (row[0] == 'M') {
        if (!record_zero_range(row, 9, 12) || !record_zero_range(row, 16, FIXED_PAYLOAD)) {
            return 0;
        }
        target = record_get32(row + 12);
    } else if (!record_zero_range(row, 9, FIXED_PAYLOAD)) {
        return 0;
    }
    *out = (NotificationRecord){.tag = row[0], .enabled = row[8], .target = target};
    return 1;
}

void member_record_notification(unsigned char *row, uint32_t id, NotificationRecord event) {
    fixed_event(row, event.tag, id);
    row[8] = (unsigned char)event.enabled;
    record_put32(row + 12, event.target);
}

/** After the actor, each rights or removal event ends with a time and zero padding up to the CRC. */
static int valid_time_tail(const unsigned char *row, size_t time_offset) {
    return record_zero_range(row, time_offset + 8, FIXED_PAYLOAD) &&
           record_get64(row + time_offset) <= MEMBER_TIME_MAX;
}

int member_record_read_removal(const unsigned char *row, MemberRemovalRecord *out) {
    if (row[0] != 'X' || !member_removal_valid(row[8]) || !record_zero_range(row, 1, 4) ||
        !record_zero_range(row, 9, 12) || !valid_time_tail(row, 16)) {
        return 0;
    }
    *out = (MemberRemovalRecord){
        .kind = row[8],
        .actor = record_get32(row + 12),
        .when = record_get64(row + 16),
    };
    return 1;
}

int member_record_read_seen(const unsigned char *row, MemberSeenRecord *out) {
    /* Legacy R readers ignore unused bytes, including those following the flag. */
    uint32_t article = record_get32(row + 8);
    if (row[0] != 'R' || !article || article > CONTENT_ID_MAX || row[12] > 1) {
        return 0;
    }
    *out = (MemberSeenRecord){.article = article, .seen = row[12]};
    return 1;
}

int member_record_profile_valid(const unsigned char *row) {
    return row[0] == 'p' && record_zero_range(row, 1, 4) &&
           record_zero_range(row, 8, FIXED_PAYLOAD);
}

int member_record_read_group_move(const unsigned char *row, MemberGroupMoveRecord *out) {
    if (row[0] != 'g' || !record_zero_range(row, 1, 4) || !valid_time_tail(row, 16)) {
        return 0;
    }
    *out = (MemberGroupMoveRecord){
        .actor = record_get32(row + 12),
        .from = record_get32(row + 4),
        .to = record_get32(row + 8),
    };
    return 1;
}

void member_record_group_move(unsigned char *row, unsigned from, unsigned to, uint32_t actor,
                              uint64_t when) {
    fixed_event(row, 'g', from);
    record_put32(row + 8, to);
    record_put32(row + 12, actor);
    record_put64(row + 16, when);
}

int member_record_read_rights(const unsigned char *row, MemberRightsRecord *out) {
    if ((row[0] != 'L' && row[0] != 'V') || row[8] > 5 || !record_zero_range(row, 1, 4) ||
        !record_zero_range(row, 9, 12) || !valid_time_tail(row, 20)) {
        return 0;
    }
    uint32_t groups = record_get32(row + 12);
    if (row[0] == 'V' && (row[8] || groups)) {
        return 0;
    }
    *out = (MemberRightsRecord){
        .actor = record_get32(row + 16),
        .level = row[8],
        .groups = groups,
    };
    return 1;
}

static void rights_event(unsigned char *row, unsigned char tag, uint32_t id, uint32_t actor,
                         uint64_t when) {
    fixed_event(row, tag, id);
    record_put32(row + 16, actor);
    record_put64(row + 20, when);
}

void member_record_approval(unsigned char *row, uint32_t id, uint32_t actor, uint64_t when) {
    rights_event(row, 'V', id, actor, when);
}

void member_record_level(unsigned char *row, uint32_t id, uint32_t actor, int level,
                         uint32_t groups, uint64_t when) {
    rights_event(row, 'L', id, actor, when);
    row[8] = (unsigned char)level;
    record_put32(row + 12, groups);
}

int member_record_read_groups(const unsigned char *row, MemberGroupsRecord *out) {
    if (row[0] != 'G' || !record_zero_range(row, 1, 4) || record_get32(row + 20) > 15 ||
        !valid_time_tail(row, 28)) {
        return 0;
    }
    out->actor = record_get32(row + 24);
    for (unsigned i = 0; i < 4; i++) {
        out->words[i] = record_get32(row + 8 + 4 * i);
    }
    return 1;
}

void member_record_groups(unsigned char *row, uint32_t id, uint32_t actor, const uint32_t words[4],
                          uint64_t when) {
    fixed_event(row, 'G', id);
    for (unsigned i = 0; i < 4; i++) {
        record_put32(row + 8 + 4 * i, words[i]);
    }
    record_put32(row + 24, actor);
    record_put64(row + 28, when);
}

/** Both the writer and journal replay require a nonempty title and complete CRLF lines.
 * Lengths exclude terminators. Replay supplies byte spans without any terminator.
 */
int member_record_draft_valid(const MemberDraftRecord *value) {
    const unsigned char *title = value->title;
    const unsigned char *body = value->body;
    size_t title_len = value->title_len;
    size_t body_len = value->body_len;
    if (!value->board || value->board > 10000 || value->parent > CONTENT_ID_MAX || !title_len ||
        title_len > 80 || body_len > CONTENT_BODY) {
        return 0;
    }
    for (size_t i = 0; i < title_len; i++) {
        if (title[i] < 32 || title[i] == 127) {
            return 0;
        }
    }
    for (size_t i = 0; i < body_len; i++) {
        if (body[i] == '\r') {
            if (i + 1 >= body_len || body[i + 1] != '\n') {
                return 0;
            }
            i++;
        } else if (body[i] < 32 || body[i] == 127) {
            return 0;
        }
    }
    return !body_len || (body_len >= 2 && body[body_len - 2] == '\r' && body[body_len - 1] == '\n');
}

enum { DRAFT_FIXED_LIMIT = 1024, DRAFT_FIXED_SIZE = 1152, DRAFT_TITLE_OFFSET = 32 };

/** The checksum follows the payload, with zero padding up to the minimum record size. */
static size_t draft_row_size(unsigned char tag, size_t body_len) {
    if (tag == 'D') {
        return DRAFT_FIXED_SIZE;
    }
    size_t size = MEMBER_DRAFT_BODY_OFFSET + body_len + CHECKSUM_BYTES;
    return size < MEMBER_ROW_BYTES ? MEMBER_ROW_BYTES : size;
}

size_t member_record_draft_size(const unsigned char *row) {
    uint32_t length = record_get32(row + 24);
    if ((row[0] != 'D' && row[0] != 'd') ||
        length > (row[0] == 'D' ? DRAFT_FIXED_LIMIT : CONTENT_BODY)) {
        return 0;
    }
    return draft_row_size(row[0], length);
}

int member_record_draft_header(const unsigned char *row, uint32_t *revision) {
    if (row[1] > 1 || row[2] || row[3]) {
        return 0;
    }
    *revision = record_get32(row + 16);
    return 1;
}

int member_record_read_draft(const unsigned char *row, size_t size, MemberDraftRecord *out) {
    if (size < MEMBER_ROW_BYTES || size != member_record_draft_size(row)) {
        return 0;
    }
    size_t title_len = record_get32(row + 20);
    size_t body_len = record_get32(row + 24);
    if (title_len > 80 || !record_zero_range(row, 28, DRAFT_TITLE_OFFSET) ||
        !record_zero_range(row, DRAFT_TITLE_OFFSET + title_len, MEMBER_DRAFT_BODY_OFFSET) ||
        !record_zero_range(row, MEMBER_DRAFT_BODY_OFFSET + body_len, size - CHECKSUM_BYTES)) {
        return 0;
    }
    MemberDraftRecord value = {
        .board = record_get32(row + 8),
        .parent = record_get32(row + 12),
        .title = row + DRAFT_TITLE_OFFSET,
        .body = row + MEMBER_DRAFT_BODY_OFFSET,
        .title_len = title_len,
        .body_len = body_len,
    };
    if (row[1]) {
        if (!member_record_draft_valid(&value)) {
            return 0;
        }
    } else if (value.board || value.parent || title_len || body_len) {
        return 0;
    }
    *out = value;
    return 1;
}

size_t member_record_draft(unsigned char *row, uint32_t id, uint32_t revision,
                           const MemberDraftRecord *value, MemberDraftFormat format) {
    size_t body_len = value ? value->body_len : 0;
    unsigned char tag = format == MEMBER_DRAFT_SNAPSHOT || body_len > DRAFT_FIXED_LIMIT ? 'd' : 'D';
    size_t size = draft_row_size(tag, body_len);
    memset(row, 0, size);
    row[0] = tag;
    record_put32(row + 4, id);
    record_put32(row + 16, revision);
    if (value) {
        row[1] = 1;
        record_put32(row + 8, value->board);
        record_put32(row + 12, value->parent);
        record_put32(row + 20, (uint32_t)value->title_len);
        record_put32(row + 24, (uint32_t)body_len);
        memcpy(row + DRAFT_TITLE_OFFSET, value->title, value->title_len);
        memcpy(row + MEMBER_DRAFT_BODY_OFFSET, value->body, body_len);
    }
    return size;
}
