#define _POSIX_C_SOURCE 200809L
#include "runtime_limits.h"
#include "app_limits.h"
/* Board-worker-owned catalog. Online changes are durable overlays. */
#include "catalog.h"
#include "bounded_text.h"
#include "decimal_input.h"
#include "config_entry.h"
#include "board_policy.h"
#include "members.h"
#include "moderation.h"
#include "durable.h"
#include "record_bytes.h"
#include "group_bits.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct {
    int kind, level;
    uint32_t groups[4], users[32];
    unsigned count;
} Acl;
typedef struct {
    int present;
    uint32_t parent;
    Acl read, write;
    char title[81], description[321], read_text[256], write_text[256];
} Board;
static Board boards[CATALOG_MAX + 1];
static unsigned char guest_posts[CATALOG_MAX + 1];
void catalog_guest(uint32_t id, int enabled) {
    if (id <= CATALOG_MAX)
        guest_posts[id] = (unsigned char)enabled;
}
static Durable changes = {-1, 0, 0}, roles = {-1, 0, 0};
static uint32_t sigops[CATALOG_MAX + 1];
/* Split mutable catalog fields in place. An empty trailing field is not end-of-input. */
static char *take_field(char **cursor, char delimiter) {
    char *field = *cursor;
    char *end = strchr(field, delimiter);
    if (end) {
        *end++ = 0;
    }
    *cursor = end;
    return field;
}

static int add_group(Acl *acl, const char *number) {
    uint32_t group;
    return decimal_bounded_field(number, 0, GROUP_NUMBER_MAX, &group) &&
           group_bits_insert(acl->groups, group);
}

static int parse_requirements(char *cursor, Acl *acl) {
    if (!members_enabled()) {
        return 0;
    }
    acl->kind = 3;
    acl->level = 0;
    int level_set = 0;
    while (cursor) {
        const char *field = take_field(&cursor, '+');
        if (*field == 'l') {
            uint32_t level;
            if (level_set || !decimal_bounded_field(field + 1, 0, 5, &level)) {
                return 0;
            }
            acl->level = (int)level;
            level_set = 1;
        } else if (*field != 'g' || !add_group(acl, field + 1)) {
            return 0;
        }
    }
    return 1;
}

static int parse_acl(char *p, Acl *a) {
    if (*p == 'l' || *p == 'g') {
        return parse_requirements(p, a);
    }
    if (!strcmp(p, "all")) {
        a->kind = 1;
        return 1;
    }
    if (!strcmp(p, "member")) {
        a->kind = 2;
        return members_enabled();
    }
    if (!strcmp(p, "none")) {
        return 1;
    }
    while (p) {
        const char *field = take_field(&p, ',');
        uint32_t id;
        if (*field != 'u' || !decimal_bounded_field(field + 1, 0, MEMBER_MAX, &id) ||
            !members_name(id) || a->count == sizeof(a->users) / sizeof(a->users[0])) {
            return 0;
        }
        a->users[a->count++] = id;
    }
    return a->count > 0;
}

static int board_text(const char *text, size_t capacity) {
    if (strlen(text) >= capacity) {
        return 0;
    }
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        if (*p < 32 || *p == 127 || *p == '|') {
            return 0;
        }
    }
    return 1;
}

typedef enum { BOARD_FILE, BOARD_CHANGE } BoardSource;

/* Files allow forward references. Online changes and journal replay use the live hierarchy. */
static int board_parent(BoardSource source, uint32_t id, uint32_t parent) {
    if (id == parent) {
        return 0;
    }
    if (source == BOARD_FILE) {
        return !boards[id].present;
    }
    if (parent && (id == 1 || !catalog_exists(parent))) {
        return 0;
    }
    for (uint32_t p = parent; p; p = boards[p].parent) {
        if (p == id) {
            return 0;
        }
    }
    return 1;
}

/* Consume one mutable specification. The caller publishes the board only on success. */
static int parse_board(char *line, BoardSource source, Board *board, uint32_t *number) {
    char *part[5];
    for (size_t i = 0; i < sizeof(part) / sizeof(*part); i++) {
        if (!line) {
            return 0;
        }
        part[i] = take_field(&line, '|');
    }
    if (!line && source == BOARD_CHANGE) {
        return 0;
    }
    const char *description = line ? line : "";
    uint32_t id, parent;
    if (!decimal_bounded_field(part[0], 1, CATALOG_MAX, &id) ||
        !decimal_bounded_field(part[1], 0, CATALOG_MAX, &parent) ||
        !board_parent(source, id, parent) || strlen(part[2]) >= sizeof(board->read_text) ||
        strlen(part[3]) >= sizeof(board->write_text) || !*part[4] ||
        !board_text(part[4], sizeof(board->title)) ||
        !board_text(description, sizeof(board->description))) {
        return 0;
    }
    memset(board, 0, sizeof(*board));
    /* Preserve spelling before the ACL parser consumes its delimiters. */
    strcpy(board->read_text, part[2]);
    strcpy(board->write_text, part[3]);
    if (!parse_acl(part[2], &board->read) || !parse_acl(part[3], &board->write)) {
        return 0;
    }
    board->present = 1;
    board->parent = parent;
    strcpy(board->title, part[4]);
    strcpy(board->description, description);
    *number = id;
    return 1;
}

static int valid_hierarchy(void) {
    if (!boards[1].present || boards[1].parent) {
        return 0;
    }
    /* Each walk has a unique, nonzero starting ID. A mark from this walk
     * is a cycle. An earlier walk already checked the path up to a root. */
    uint32_t seen_from[CATALOG_MAX + 1] = {0};
    for (uint32_t start = 1; start <= CATALOG_MAX; start++) {
        if (!boards[start].present) {
            continue;
        }
        for (uint32_t id = start; id; id = boards[id].parent) {
            if (id > CATALOG_MAX || !boards[id].present || seen_from[id] == start) {
                return 0;
            }
            if (seen_from[id]) {
                break;
            }
            seen_from[id] = start;
        }
    }
    return 1;
}

int catalog_load(const char *path) {
    memset(boards, 0, sizeof(boards));
    if (!path) {
        boards[1].present = 1;
        boards[1].read.kind = 1;
        boards[1].write.kind = members_enabled() ? 2 : 1;
        strcpy(boards[1].title, "General");
        strcpy(boards[1].read_text, "all");
        strcpy(boards[1].write_text, members_enabled() ? "member" : "all");
        return 1;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        return 0;
    }
    char line[1024];
    int ok = 1;
    while (config_next_entry(f, line, sizeof(line), &ok)) {
        Board board;
        uint32_t id;
        if (!parse_board(line, BOARD_FILE, &board, &id)) {
            ok = 0;
            break;
        }
        boards[id] = board;
    }
    fclose(f);
    return ok && valid_hierarchy();
}

static int allows(const Acl *a, uint32_t user) {
    if (members_pending(user))
        return 0;
    if (a->kind == 3) {
        if (!members_name(user)) {
            return 0;
        }
        MemberAccess access = members_access(user);
        return access.level >= a->level && group_bits_include(access.groups, a->groups);
    }
    if (a->kind == 1)
        return 1;
    if (a->kind == 2)
        return members_name(user) != NULL;
    for (unsigned i = 0; i < a->count; i++)
        if (a->users[i] == user)
            return 1;
    return 0;
}
int catalog_known(uint32_t id) {
    return id > 0 && id <= CATALOG_MAX && boards[id].present;
}
int catalog_exists(uint32_t id) {
    return catalog_known(id) && !policy_deleted(id);
}
int catalog_under(uint32_t id, uint32_t parent) {
    if (!catalog_exists(id) || !catalog_exists(parent))
        return 0;
    for (uint32_t n = id; n; n = boards[n].parent)
        if (n == parent)
            return 1;
    return 0;
}
int catalog_sigop(uint32_t id, uint32_t user) {
    if (!catalog_exists(id) || !user || !members_approved(user) || moderation_suspended(user)) {
        return 0;
    }
    for (uint32_t n = id; n; n = boards[n].parent)
        if (catalog_exists(n) && sigops[n] == user)
            return 1;
    return 0;
}
/* Group numbers in parsed requirements and validated moves are 1..100. */
static int acl_has_group(const Acl *acl, unsigned group) {
    GroupBit bit = group_bit(group);
    return (acl->groups[bit.word] & bit.mask) != 0;
}

int catalog_group(uint32_t id, unsigned group) {
    if (!catalog_exists(id) || !group_number_valid(group)) {
        return 0;
    }
    return acl_has_group(&boards[id].read, group) || acl_has_group(&boards[id].write, group);
}
int catalog_manage(uint32_t id, uint32_t user) {
    return catalog_exists(id) && (moderation_admin(user) || catalog_sigop(id, user));
}
int catalog_visible(uint32_t id, uint32_t user) {
    if (!catalog_exists(id))
        return 0;
    if (catalog_sigop(id, user))
        return 1;
    for (uint32_t n = id; n; n = boards[n].parent)
        if (!allows(&boards[n].read, user))
            return 0;
    return 1;
}
int catalog_read(uint32_t id, uint32_t user) {
    return catalog_visible(id, user) && !policy_locked(id, user);
}
int catalog_write(uint32_t id, uint32_t user) {
    if (!catalog_exists(id) || policy_menu(id))
        return 0;
    return catalog_sigop(id, user) ||
           ((!members_enabled() || members_name(user) || guest_posts[id]) &&
            catalog_read(id, user) && allows(&boards[id].write, user));
}
uint32_t catalog_parent(uint32_t id) {
    return boards[id].parent;
}
unsigned catalog_depth(uint32_t id) {
    unsigned n = 0;
    while (boards[id].parent) {
        id = boards[id].parent;
        n++;
    }
    return n;
}
const char *catalog_title(uint32_t id) {
    return boards[id].title;
}

typedef struct {
    uint32_t order;
    uint32_t id;
} SiblingKey;

static int sibling_before(SiblingKey left, SiblingKey right) {
    return left.order < right.order || (left.order == right.order && left.id < right.id);
}

static uint32_t next_sibling(uint32_t parent, uint32_t after) {
    /* Board 1 starts the walk outside the sorted set of roots. The zero
     * key precedes every real board, including those with order zero. */
    uint32_t first_id = parent ? 1 : 2;
    SiblingKey lower = {0};
    if (after >= first_id) {
        lower = (SiblingKey){policy_order(after), after};
    }

    SiblingKey best = {0};
    for (uint32_t id = first_id; id <= CATALOG_MAX; id++) {
        if (id == after || boards[id].parent != parent || !catalog_exists(id)) {
            continue;
        }
        SiblingKey candidate = {policy_order(id), id};
        if (sibling_before(lower, candidate) && (!best.id || sibling_before(candidate, best))) {
            best = candidate;
        }
    }
    return best.id;
}

uint32_t catalog_next(uint32_t id) {
    uint32_t child = next_sibling(id, 0);
    if (child)
        return child;
    while (id) {
        uint32_t next = next_sibling(boards[id].parent, id);
        if (next)
            return next;
        id = boards[id].parent;
    }
    return 0;
}

const char *catalog_description(uint32_t id) {
    return catalog_exists(id) ? boards[id].description : "";
}

static int decode_change(const char *text, Board *board, uint32_t *number) {
    _Static_assert(CATALOG_SPEC_CAPACITY <= DJ_TEXT + 1, "board specification must fit journal");
    char copy[CATALOG_SPEC_CAPACITY];
    if (!bounded_text_copy(copy, sizeof(copy), text)) {
        return 0;
    }
    return parse_board(copy, BOARD_CHANGE, board, number);
}

static int change_apply(void *unused, const DurableRow *row) {
    (void)unused;
    uint32_t id;
    Board board;
    if (row->kind != 'B' || !members_name(row->actor) || !decode_change(row->text, &board, &id)) {
        return 0;
    }
    boards[id] = board;
    return row->target == id;
}
static int role_apply(void *unused, const DurableRow *r) {
    (void)unused;
    uint32_t user;
    if (r->kind != 'S' || !catalog_exists(r->target) || !members_name(r->actor) ||
        !decimal_bounded_field(r->text, 0, MEMBER_MAX, &user) || (user && !members_name(user))) {
        return 0;
    }
    sigops[r->target] = user;
    return 1;
}
int catalog_role_set(uint32_t id, uint32_t user, uint32_t actor, uint32_t *previous) {
    if ((!moderation_admin(actor) &&
         !(catalog_exists(id) && catalog_sigop(boards[id].parent, actor))) ||
        !catalog_exists(id) ||
        (user && (!members_name(user) || members_pending(user) || moderation_suspended(user))))
        return 0;
    *previous = sigops[id];
    if (user == *previous)
        return 2;
    DurableRow row = {0};
    row.kind = 'S';
    row.actor = actor;
    row.target = id;
    snprintf(row.text, sizeof(row.text), "%u", user);
    if (!dj_append(&roles, &row))
        return -1;
    return role_apply(NULL, &row) ? 1 : -1;
}
int catalog_storage_broken(void) {
    return changes.broken || roles.broken;
}
int catalog_role_get(uint32_t board, uint32_t *user) {
    if (!user)
        return 0;
    *user = 0;
    if (catalog_storage_broken() || !catalog_exists(board))
        return 0;
    *user = sigops[board];
    return 1;
}
int catalog_open_changes(const char *base) {
    char path[4096];
    int n = snprintf(path, sizeof(path), "%s.catalog", base);
    if (n <= 0 || (size_t)n >= sizeof(path) ||
        !dj_open(&changes, path, "LNCAT001", change_apply, NULL))
        return 0;
    memset(sigops, 0, sizeof(sigops));
    n = snprintf(path, sizeof(path), "%s.sigops", base);
    return n > 0 && (size_t)n < sizeof(path) && dj_open(&roles, path, "LNSIG001", role_apply, NULL);
}
void catalog_close_changes(void) {
    dj_close(&changes);
    dj_close(&roles);
}
int catalog_set(uint32_t actor, const char *text, uint32_t *id) {
    unsigned long proposed = strtoul(text, NULL, 10);
    if (proposed > ln_limit("BOARDS", CATALOG_MAX) && !catalog_known((uint32_t)proposed))
        return 0;
    Board board;
    if (!members_name(actor) || !decode_change(text, &board, id) || policy_deleted(*id)) {
        return 0;
    }
    if (!moderation_admin(actor)) {
        if ((!catalog_exists(*id) || boards[*id].parent != board.parent) &&
            !catalog_sigop(board.parent, actor)) {
            return 0;
        }
        if (catalog_exists(*id) && !catalog_sigop(*id, actor)) {
            return 0;
        }
    }
    DurableRow row = {0};
    row.kind = 'B';
    row.actor = actor;
    row.target = *id;
    strcpy(row.text, text);
    if (!dj_append(&changes, &row))
        return -1;
    return change_apply(NULL, &row) ? 1 : -1;
}
static void copy_config(uint32_t id, const Board *board, CatalogConfig *out) {
    out->id = id;
    out->parent = board->parent;
    strcpy(out->read_acl, board->read_text);
    strcpy(out->write_acl, board->write_text);
    strcpy(out->title, board->title);
    strcpy(out->description, board->description);
}

int catalog_config(uint32_t id, CatalogConfig *out) {
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (catalog_storage_broken() || !catalog_exists(id)) {
        return 0;
    }
    copy_config(id, &boards[id], out);
    return 1;
}

int catalog_decode(const char *specification, CatalogConfig *out) {
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    Board board;
    uint32_t id;
    if (!specification || !decode_change(specification, &board, &id)) {
        return 0;
    }
    copy_config(id, &board, out);
    return 1;
}
uint32_t catalog_change_count(void) {
    return changes.sequence;
}

/* A history lookup checks the requested sequence and board-specific payload.
 * Replay also checks the journal envelope and applies the live hierarchy. */
static int decode_history_row(const unsigned char bytes[DJ_ROW], uint32_t sequence,
                              CatalogChange *out) {
    uint32_t length = record_get32(bytes + DJ_TEXT_OFFSET - 4);
    if (dj_sum(bytes) != record_get32(bytes + DJ_CHECKSUM_OFFSET) ||
        record_get32(bytes + 4) != sequence || length >= sizeof(out->specification) ||
        bytes[0] != 'B') {
        return 0;
    }
    out->sequence = sequence;
    out->actor = record_get32(bytes + DJ_ACTOR_OFFSET);
    out->board = record_get32(bytes + DJ_TARGET_OFFSET);
    out->time = record_get64(bytes + DJ_TIME_OFFSET);
    memcpy(out->specification, bytes + DJ_TEXT_OFFSET, length);
    out->specification[length] = 0;
    return 1;
}

int catalog_change_get(uint32_t sequence, CatalogChange *out) {
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (catalog_storage_broken() || !sequence || sequence > changes.sequence) {
        return 0;
    }
    unsigned char bytes[DJ_ROW];
    int64_t offset = 8 + (int64_t)(sequence - 1) * DJ_ROW;
    if (DJ_SEEK(changes.fd, offset, SEEK_SET) < 0 ||
        dj_io(changes.fd, bytes, DJ_ROW, 0) != DJ_ROW ||
        !decode_history_row(bytes, sequence, out)) {
        changes.broken = 1;
        return 0;
    }
    return 1;
}

/* Keep spelling and order for all other requirements. The destination may
 * already occur in one ACL but be absent from the other. */
static int rewrite_group(const Acl *acl, const char *text, unsigned from, unsigned to, char *out,
                         size_t capacity) {
    char copy[sizeof(boards[0].read_text)];
    if (strlen(text) >= sizeof(copy)) {
        return 0;
    }
    strcpy(copy, text);
    char *cursor = copy;
    size_t used = 0;
    while (cursor) {
        const char *field = take_field(&cursor, '+');
        const char *separator = used ? "+" : "";
        int n;
        if (*field == 'g' && strtoul(field + 1, NULL, 10) == from) {
            if (acl_has_group(acl, to)) {
                continue;
            }
            n = snprintf(out + used, capacity - used, "%sg%u", separator, to);
        } else {
            n = snprintf(out + used, capacity - used, "%s%s", separator, field);
        }
        if (n < 0 || (size_t)n >= capacity - used) {
            return 0;
        }
        used += (size_t)n;
    }
    return used != 0;
}

static int group_specification(uint32_t b, unsigned from, unsigned to, char *line, size_t size) {
    const Board *board = &boards[b];
    char read[sizeof(board->read_text)], write[sizeof(board->write_text)];
    if (!rewrite_group(&board->read, board->read_text, from, to, read, sizeof(read)) ||
        !rewrite_group(&board->write, board->write_text, from, to, write, sizeof(write))) {
        return 0;
    }
    int n = snprintf(line, size, "%u|%u|%s|%s|%s|%s", b, board->parent, read, write, board->title,
                     board->description);
    return n >= 0 && (size_t)n < size;
}

int catalog_group_move_fits(uint32_t b, unsigned from, unsigned to) {
    char line[CATALOG_SPEC_CAPACITY];
    return group_number_valid(to) && from != to && catalog_group(b, from) &&
           group_specification(b, from, to, line, sizeof(line));
}

int catalog_replace_group(uint32_t b, uint32_t actor, unsigned from, unsigned to) {
    if (!catalog_exists(b) || !group_move_valid(from, to)) {
        return 0;
    }
    if (!catalog_group(b, from)) {
        return catalog_group(b, to) ? 2 : 0;
    }
    char line[CATALOG_SPEC_CAPACITY];
    if (!group_specification(b, from, to, line, sizeof(line))) {
        return 0;
    }
    uint32_t id;
    return catalog_set(actor, line, &id);
}
