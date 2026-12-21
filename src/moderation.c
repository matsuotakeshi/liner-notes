#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "app_limits.h"
#include "moderation.h"
#include "store_limits.h"
#include "members.h"
#include "catalog.h"
#include "durable.h"
#include "record_bytes.h"
#include <stdlib.h>

static unsigned char admins[(MEMBER_MAX + 1)], *hidden, suspended[(MEMBER_MAX + 1)];
static size_t hidden_capacity;
static uint32_t epochs[(MEMBER_MAX + 1)];
static int fd = -1, broken;
static uint32_t sequence;
static uint32_t (*article_board)(uint32_t);
static int (*article_history)(uint32_t, uint32_t);
int moderation_admins(const char *path) {
    memset(admins, 0, sizeof(admins));
    if (!path) {
        return 1;
    }
    if (!members_enabled()) {
        return 0;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        return 0;
    }
    char line[128];
    int ok = 1;
    while (fgets(line, sizeof(line), f)) {
        if (!strchr(line, '\n') && !feof(f)) {
            ok = 0;
            break;
        }
        line[strcspn(line, "\r\n")] = 0;
        if (!*line || *line == '#') {
            continue;
        }
        uint32_t user = 0;
        for (const char *p = line; *p; p++) {
            if (*p < '0' || *p > '9') {
                ok = 0;
                break;
            }
            user = user * 10 + (unsigned)(*p - '0');
            if (user > MEMBER_MAX) {
                ok = 0;
                break;
            }
        }
        if (!ok || !members_name(user) || admins[user]) {
            ok = 0;
            break;
        }
        admins[user] = 1;
    }
    if (ferror(f)) {
        ok = 0;
    }
    fclose(f);
    if (!ok) {
        memset(admins, 0, sizeof(admins));
    }
    return ok;
}
int moderation_admin(uint32_t user) {
    return user && user <= MEMBER_MAX && admins[user] && members_active(user);
}
int moderation_protected(uint32_t user) {
    return user && user <= MEMBER_MAX && admins[user];
}
int moderation_suspended(uint32_t user) {
    return user && user <= MEMBER_MAX &&
           (suspended[user] || members_pending(user) || !members_active(user));
}
uint32_t moderation_epoch(uint32_t user) {
    return user && user <= MEMBER_MAX ? epochs[user] : 0;
}
int moderation_hidden(uint32_t id) {
    return id && id < hidden_capacity && hidden[id];
}
int moderation_broken(void) {
    return broken;
}
void moderation_close(void) {
    if (fd >= 0) {
        DJ_CLOSE(fd);
    }
    fd = -1;
    free(hidden);
    hidden = NULL;
    hidden_capacity = 0;
}
int moderation_open(const char *board_path, uint32_t count, uint32_t (*board_of)(uint32_t),
                    int (*was_on)(uint32_t, uint32_t)) {
    char path[4096];
    int size = snprintf(path, sizeof(path), "%s.moderation", board_path);
    if (size < 0 || (size_t)size >= sizeof(path)) {
        return 0;
    }
    article_board = board_of;
    article_history = was_on;
    free(hidden);
    hidden = NULL;
    hidden_capacity = 0;
    if (!store_reserve((void **)&hidden, &hidden_capacity, (size_t)count + 1, 1)) {
        return 0;
    }
    memset(suspended, 0, sizeof(suspended));
    memset(epochs, 0, sizeof(epochs));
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
    if (!dj_prepare(fd, path, "RTMOD001")) {
        goto fail;
    }
    unsigned char row[32];
    int n;
    while ((n = dj_io(fd, row, sizeof(row), 0)) != 0) {
        if (n != 32) {
            goto fail;
        }
        uint32_t id = record_get32(row + 8), actor = record_get32(row + 16);
        uint64_t stamp = record_get64(row + 20);
        if (record_fnv1a(row, 28) != record_get32(row + 28) || sequence == UINT32_MAX ||
            record_get32(row + 4) != sequence + 1 || row[1] > 1 || row[2] || row[3] ||
            !members_name(actor) || stamp > 253402300799ULL) {
            goto fail;
        }
        if (row[0] == 'M') {
            if (!id || id > count || !article_history(id, record_get32(row + 12))) {
                goto fail;
            }
            hidden[id] = row[1];
        } else if (row[0] == 'K') {
            if (!members_name(id) || record_get32(row + 12) || id == actor || row[1] != 1) {
                goto fail;
            }
        } else if (row[0] == 'S') {
            if (!members_name(id) || record_get32(row + 12) != 0 || id == actor) {
                goto fail;
            }
            suspended[id] = row[1];
            epochs[id]++;
        } else {
            goto fail;
        }
        sequence++;
    }
    for (uint32_t user = 1; user <= MEMBER_MAX; user++) {
        if (admins[user] && suspended[user]) {
            goto fail;
        }
    }
    return 1;
fail:
    moderation_close();
    return 0;
}
/* Validate permissions and no-ops in the caller. Publish changes only after sync. */
static int append_action(char kind, uint32_t id, uint32_t board, uint32_t actor, int enabled) {
    if (sequence == UINT32_MAX) {
        broken = 1;
        return 0;
    }
    unsigned char row[32] = {0};
    row[0] = (unsigned char)kind;
    row[1] = (unsigned char)!!enabled;
    record_put32(row + 4, sequence + 1);
    record_put32(row + 8, id);
    record_put32(row + 12, board);
    record_put32(row + 16, actor);
    time_t clock_now = time(NULL);
    uint64_t stamp = clock_now > 0 ? (uint64_t)clock_now : 0;
    record_put64(row + 20, stamp);
    record_put32(row + 28, record_fnv1a(row, 28));
    if (!dj_append_bytes(fd, row, sizeof(row))) {
        broken = 1;
        return 0;
    }
    sequence++;
    return 1;
}

int moderation_set(uint32_t id, uint32_t board, uint32_t actor, int hide) {
    if (fd < 0 || broken || !id || id > CONTENT_ID_MAX || !catalog_manage(board, actor)) {
        return 0;
    }
    if (!store_reserve((void **)&hidden, &hidden_capacity, (size_t)id + 1, 1)) {
        return 0;
    }
    if (hidden[id] == !!hide) {
        return 1;
    }
    if (!append_action('M', id, board, actor, hide)) {
        return 0;
    }
    hidden[id] = (unsigned char)!!hide;
    return 1;
}

int moderation_suspend(uint32_t user, uint32_t actor, int suspend) {
    if (fd < 0 || broken || !members_name(user) || !moderation_admin(actor) ||
        moderation_suspended(actor) || user == actor || moderation_protected(user)) {
        return 0;
    }
    if (suspended[user] == !!suspend) {
        return 1;
    }
    if (!append_action('S', user, 0, actor, suspend)) {
        return 0;
    }
    suspended[user] = (unsigned char)!!suspend;
    epochs[user]++;
    return 1;
}

uint32_t moderation_count(void) {
    return sequence;
}
int moderation_entry(uint32_t number, ModerationEntry *entry) {
    if (fd < 0 || broken || !number || number > sequence) {
        return 0;
    }
    unsigned char row[32];
    int64_t offset = 8 + ((int64_t)number - 1) * 32;
    if (DJ_SEEK(fd, offset, SEEK_SET) < 0 || dj_io(fd, row, sizeof(row), 0) != 32 ||
        record_fnv1a(row, 28) != record_get32(row + 28) || record_get32(row + 4) != number ||
        row[1] > 1 || row[2] || row[3]) {
        goto fail;
    }
    entry->sequence = number;
    entry->kind = (char)row[0];
    entry->enabled = row[1];
    entry->target = record_get32(row + 8);
    entry->board = record_get32(row + 12);
    entry->actor = record_get32(row + 16);
    entry->time = record_get64(row + 20);
    if (!members_name(entry->actor) || entry->time > 253402300799ULL) {
        goto fail;
    }
    if (entry->kind == 'M') {
        if (!entry->target || entry->target > CONTENT_ID_MAX || !entry->board ||
            !article_history(entry->target, entry->board)) {
            goto fail;
        }
        entry->board = article_board(entry->target);
    } else if (entry->kind == 'K') {
        if (!members_name(entry->target) || entry->board || entry->target == entry->actor ||
            entry->enabled != 1) {
            goto fail;
        }
    } else if (entry->kind == 'S') {
        if (!members_name(entry->target) || entry->board || entry->target == entry->actor) {
            goto fail;
        }
    } else {
        goto fail;
    }
    return 1;
fail:
    broken = 1;
    return 0;
}

void moderation_credentials_changed(uint32_t user) {
    if (user && user <= MEMBER_MAX) {
        epochs[user]++;
    }
}

int moderation_chat_kick(uint32_t user, uint32_t actor) {
    if (fd < 0 || broken || !members_name(user) || !moderation_admin(actor) ||
        moderation_suspended(actor) || user == actor || moderation_protected(user)) {
        return 0;
    }
    return append_action('K', user, 0, actor, 1);
}
