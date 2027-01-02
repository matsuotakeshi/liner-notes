#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "userlog.h"
#include "reply_text.h"
#include "app_limits.h"
#include "durable.h"
#include "journal_lock.h"
#include "journal_number.h"
#include "journal_retention.h"
#include "store_limits.h"
#include <stdlib.h>
#include <inttypes.h>
unsigned userlog_keep = 1000;
int userlog_public;
static char journal_path[4096];
static Durable ledger_lock = {-1, 0, 0};
typedef struct {
    uint32_t id, user;
    uint64_t elapsed, start, checkpoint;
} Live;
typedef struct {
    uint32_t id, user, connection;
    char kind;
    uint64_t at;
    /* Rebuilt during replay. Positions are one-based, zero means absent.
     * No pointers into the growable event array survive an append. */
    union {
        size_t active_login;  /* C */
        size_t last_duration; /* L */
        uint64_t elapsed;     /* T, O, E, X */
    };
    union {
        char transport[8];
        uint64_t ordinal;
    };
} Event;
typedef struct {
    uint64_t logins, elapsed, last;
} Stats;
static Durable journal = {-1, 0, 0};
static Live live[CONNECTION_MAX];
static Stats totals[MEMBER_MAX + 1];
static Stats combined;
static uint32_t highest_user;
static Event *events;
static size_t count, capacity;
static int enabled;
static size_t closed_connections;
static uint32_t checked;
static size_t checked_count;

static void add_usage(Stats *total, Stats delta) {
    total->logins += delta.logins;
    total->elapsed += delta.elapsed;
    if (delta.last > total->last) {
        total->last = delta.last;
    }
}

/** Apply one validated summary, login or checkpoint delta to both scopes.
 * @param user Nonzero member ID validated by the caller.
 * @param delta Recorded usage only. Per-member overflow checks precede this
 * update. The combined value keeps the unsigned sum used by USERSTATS ALL.
 */
static void record_usage(uint32_t user, Stats delta) {
    if (user > highest_user) {
        highest_user = user;
    }
    add_usage(&totals[user], delta);
    add_usage(&combined, delta);
}

static size_t account_slots(void) {
    return (size_t)highest_user + 1;
}

/* Reset the derived state together on close or before replaying a replacement.
 * A replacement can reuse the event allocation, but never its old counts. */
static void reset_history(void) {
    count = 0;
    closed_connections = 0;
    checked = 0;
    checked_count = 0;
    memset(live, 0, sizeof(live));
    memset(totals, 0, account_slots() * sizeof(*totals));
    combined = (Stats){0};
    highest_user = 0;
}

static int reserve_event(void) {
    Event *grown = store_reserve_append(events, count, &capacity, 256, sizeof(*events));
    if (!grown) {
        return 0;
    }
    events = grown;
    return 1;
}
static Live *connection(uint32_t id) {
    for (unsigned i = 0; i < CONNECTION_MAX; i++) {
        if (live[i].id == id) {
            return &live[i];
        }
    }
    return NULL;
}
/* Summary rows precede connection events and must be in canonical form. */
static int apply_summary(const DurableRow *row) {
    if (count || !row->actor || row->target || totals[row->actor].logins) {
        return 0;
    }
    const char *cursor = row->text;
    Stats summary;
    if (!journal_number64(&cursor, UINT64_MAX, ' ', &summary.logins) || !summary.logins ||
        !journal_number64(&cursor, UINT64_MAX, ' ', &summary.elapsed) ||
        !journal_number64(&cursor, UINT64_C(253402300799), '\0', &summary.last)) {
        return 0;
    }
    record_usage(row->actor, summary);
    return 1;
}

/* Summaries precede all logins, including after retention. Return the
 * resulting one-based ordinal, or zero if the login was rejected. */
static uint64_t apply_login(Live *l, const DurableRow *r) {
    if (!r->actor || l->user || *r->text) {
        return 0;
    }
    if (totals[r->actor].logins == UINT64_MAX) {
        return 0;
    }
    l->user = r->actor;
    l->elapsed = 0;
    record_usage(l->user, (Stats){.logins = 1, .last = r->time});
    return totals[l->user].logins;
}

static int apply_duration(Live *l, const DurableRow *r) {
    uint64_t elapsed;
    int n = 0;
    if (!strchr("TOEX", r->kind) || !r->kind || r->actor != l->user ||
        sscanf(r->text, "%" SCNu64 "%n", &elapsed, &n) != 1 || r->text[n] || elapsed < l->elapsed ||
        (!l->user && elapsed)) {
        return 0;
    }
    if (l->user) {
        uint64_t delta = elapsed - l->elapsed;
        if (UINT64_MAX - totals[l->user].elapsed < delta) {
            return 0;
        }
        record_usage(l->user, (Stats){.elapsed = delta});
    }
    l->elapsed = elapsed;
    return 1;
}

/* Logout leaves the connection open for another member. */
static int closes_connection(char kind) {
    return kind == 'E' || kind == 'X';
}

/** Resolve a connection in this ledger after its summary prefix.
 * @param id Journal ID of the connection start, not a runtime slot.
 * @param before Exclusive event index, at most count.
 * @return Borrowed start until the next append or reset, or NULL if absent.
 */
static Event *connection_start(uint32_t id, size_t before) {
    if (!before || id < events[0].id) {
        return NULL;
    }
    size_t start = id - events[0].id;
    if (start >= before || events[start].kind != 'C' || events[start].id != id) {
        return NULL;
    }
    return &events[start];
}

/** Update the start and login positions just before storing an accepted event.
 * @param event Validated login or duration record for the reserved slot at count.
 * A checkpoint replaces the previous one. Logout or disconnect seals the
 * duration even if the same member returns.
 */
static void index_session(const Event *event) {
    Event *start = connection_start(event->connection, count);
    if (!start) {
        return;
    }
    if (event->kind == 'L') {
        start->active_login = count + 1;
    } else if (start->active_login) {
        events[start->active_login - 1].last_duration = count + 1;
        if (event->kind != 'T') {
            start->active_login = 0;
        }
    }
}

/** Apply one event to a reserved entry and the selected connection.
 * The live writer supplies its slot. Replay resolves the recorded connection
 * number instead, because runtime slot numbers are never stored on disk. */
static int apply_event(void *context, const DurableRow *row) {
    Live *slot = context;
    if (!slot || slot->id != row->target || row->actor > MEMBER_MAX) {
        return 0;
    }
    Event event = {.id = row->sequence, .user = row->actor, .kind = row->kind, .at = row->time};
    if (row->kind == 'C') {
        if (row->actor || row->target ||
            (strcmp(row->text, "TELNET") && strcmp(row->text, "RAW"))) {
            return 0;
        }
        slot->id = row->sequence;
        event.active_login = 0;
        snprintf(event.transport, sizeof(event.transport), "%.7s", row->text);
    } else if (row->kind == 'L') {
        event.last_duration = 0;
        event.ordinal = apply_login(slot, row);
        if (!event.ordinal) {
            return 0;
        }
    } else {
        if (!apply_duration(slot, row)) {
            return 0;
        }
        event.elapsed = slot->elapsed;
    }
    event.connection = slot->id;
    if (event.kind != 'C') {
        index_session(&event);
    }
    events[count++] = event;
    if (closes_connection(row->kind)) {
        closed_connections++;
        memset(slot, 0, sizeof(*slot));
    } else if (row->kind == 'O') {
        slot->user = 0;
        slot->elapsed = slot->start = slot->checkpoint = 0;
    }
    return 1;
}

static int replay(void *unused, const DurableRow *row) {
    (void)unused;
    if (row->actor > MEMBER_MAX) {
        return 0;
    }
    if (row->kind == 'S') {
        return apply_summary(row);
    }
    /* A connection start targets zero, selecting the first vacant slot. */
    return reserve_event() && apply_event(connection(row->target), row);
}

static int append(char kind, Live *slot, uint64_t elapsed, const char *text, uint32_t user) {
    if (!reserve_event()) {
        return 0;
    }
    DurableRow row = {.kind = kind, .target = slot->id, .actor = user};
    if (text) {
        snprintf(row.text, sizeof(row.text), "%s", text);
    } else {
        snprintf(row.text, sizeof(row.text), "%" PRIu64, elapsed);
    }
    return dj_append_apply(&journal, &row, apply_event, slot);
}

int userlog_open(const char *base) {
    char path[4096];
    int n = snprintf(path, sizeof(path), "%s.userlog", base);
    return n > 0 && (size_t)n < sizeof(path) && userlog_open_file(path);
}
int userlog_open_file(const char *path) {
    userlog_close();
    if (strlen(path) >= sizeof(journal_path)) {
        return 0;
    }
    strcpy(journal_path, path);
    char lockpath[4120];
    snprintf(lockpath, sizeof(lockpath), "%s.lock", path);
    if (!dj_open(&ledger_lock, lockpath, "LNULOCK1", NULL, NULL)) {
        return 0;
    }
    if (!dj_open(&journal, path, "LNUSER01", replay, NULL)) {
        goto fail;
    }
    /* A crash has no reliable end time. Keep only checkpointed duration. */
    for (unsigned i = 0; i < CONNECTION_MAX; i++) {
        if (live[i].id && !append('X', &live[i], live[i].elapsed, NULL, live[i].user)) {
            goto fail;
        }
    }
    enabled = 1;
    if (userlog_maintain()) {
        return 1;
    }
fail:
    /* Replay can leave an accepted prefix in memory. No caller owns a
     * failed open. Closing leaves any completed recovery records intact. */
    userlog_close();
    return 0;
}
void userlog_close(void) {
    dj_close(&journal);
    dj_close(&ledger_lock);
    free(events);
    events = NULL;
    capacity = 0;
    reset_history();
    enabled = 0;
}
int userlog_connect(int slot, const char *transport, uint64_t now) {
    if (!enabled) {
        return 1;
    }
    if (slot < 0 || slot >= CONNECTION_MAX || live[slot].id) {
        return 0;
    }
    Live *entry = &live[slot];
    if (!append('C', entry, 0, transport, 0)) {
        return 0;
    }
    entry->start = entry->checkpoint = now;
    return 1;
}

int userlog_update(int slot, uint32_t user, uint64_t now) {
    if (!enabled) {
        return 1;
    }
    if (slot < 0 || slot >= CONNECTION_MAX || user > MEMBER_MAX) {
        return 0;
    }
    Live *l = &live[slot];
    if (!l->id) {
        return 1;
    }
    if (l->user != user) {
        if (l->user &&
            !append('O', l, now >= l->start ? now - l->start : l->elapsed, NULL, l->user)) {
            return 0;
        }
        if (user) {
            if (!append('L', l, 0, "", user)) {
                return 0;
            }
            l->start = l->checkpoint = now;
        }
    } else if (user && now >= l->checkpoint && now - l->checkpoint >= 60000) {
        if (!append('T', l, now - l->start, NULL, user)) {
            return 0;
        }
        l->checkpoint = now;
    }
    return !journal.broken;
}
int userlog_disconnect(int slot, uint64_t now) {
    if (!enabled) {
        return 1;
    }
    if (slot < 0 || slot >= CONNECTION_MAX) {
        return 0;
    }
    Live *l = &live[slot];
    if (!l->id) {
        return 1;
    }
    int ok = append('E', l, l->user && now >= l->start ? now - l->start : 0, NULL, l->user);
    return ok && userlog_maintain();
}
uint64_t userlog_last_login(uint32_t user) {
    return enabled && user && user <= MEMBER_MAX ? totals[user].last : 0;
}
static const char *page_error(uint32_t user, uint32_t cursor) {
    if (!enabled || journal.broken) {
        return !enabled ? "ERR userlog disabled\r\n" : "ERR userlog storage\r\n";
    }
    if (user > MEMBER_MAX || cursor > count + 1) {
        return "ERR command\r\n";
    }
    return NULL;
}

/* Both reports scan backwards from a validated, one-based cursor. Checkpoints
 * and other members' events count toward the budget even on an empty page. */
enum { USERLOG_SCAN_LIMIT = 256 };
typedef struct {
    size_t position;
    size_t lower;
} HistoryWindow;

static HistoryWindow history_window(uint32_t cursor) {
    size_t position = cursor ? cursor - 1 : count;
    size_t lower = position > USERLOG_SCAN_LIMIT ? position - USERLOG_SCAN_LIMIT : 0;
    return (HistoryWindow){position, lower};
}

/* Consume every visited row, even when it cannot appear in the result.
 * Call only while the output page has room, so the cursor never skips a row. */
static int advance_history(HistoryWindow *window, uint32_t user, int all) {
    while (window->position > window->lower) {
        const Event *event = &events[--window->position];
        if (event->kind != 'T' && (all || event->user == user)) {
            return 1;
        }
    }
    return 0;
}

static uint32_t history_continuation(HistoryWindow window) {
    return window.position ? (uint32_t)(window.position + 1) : 0;
}

/** Combine lifetime totals with the time not yet recorded for each active slot.
 * @param user Validated member, including zero for an empty personal scope.
 * @param all Include every registered member regardless of user.
 * @param now Monotonic milliseconds at the time of the request.
 * @return Totals with elapsed milliseconds and the original login timestamp.
 * Reading statistics never advances a checkpoint.
 */
static Stats usage_totals(uint32_t user, int all, uint64_t now) {
    Stats sum = all ? combined : totals[user];
    for (unsigned i = 0; i < CONNECTION_MAX; i++) {
        const Live *slot = &live[i];
        if (!slot->user || (!all && slot->user != user) || now < slot->start) {
            continue;
        }
        uint64_t duration = now - slot->start;
        if (duration > slot->elapsed) {
            sum.elapsed += duration - slot->elapsed;
        }
    }
    return sum;
}

const char *userlog_snapshot(uint32_t user, uint32_t cursor, int all, int stats, uint64_t now,
                             UserlogReport *page) {
    memset(page, 0, sizeof(*page));
    const char *error = page_error(user, cursor);
    if (error) {
        return error;
    }
    page->user = all ? 0 : user;
    if (stats) {
        Stats usage = usage_totals(user, all, now);
        page->logins = usage.logins;
        page->last = usage.last;
        page->seconds = usage.elapsed / 1000;
        return NULL;
    }
    HistoryWindow window = history_window(cursor);
    while (page->count < sizeof(page->rows) / sizeof(page->rows[0]) &&
           advance_history(&window, user, all)) {
        const Event *e = &events[window.position];
        uint64_t seconds = e->kind == 'C' || e->kind == 'L' ? 0 : e->elapsed / 1000;
        page->rows[page->count++] =
            (UserlogRow){e->id, e->connection, e->user, e->kind, e->at, seconds};
    }
    page->next = history_continuation(window);
    return NULL;
}

/* A partial page cannot be resumed safely without its complete cursor. */
static void finish_log_page(ReplyText *out, uint32_t next) {
    reply_append(out, "END NEXT %u\r\n", next);
    if (out->failed && out->capacity) {
        out->text[0] = '\0';
    }
}

void userlog_report(uint32_t user, uint32_t cursor, int all, int stats, uint64_t now, char *out,
                    size_t size) {
    UserlogReport page;
    const char *error = userlog_snapshot(user, cursor, all, stats, now, &page);
    if (error) {
        snprintf(out, size, "%s", error);
        return;
    }
    if (stats) {
        snprintf(out, size,
                 "USERSTATS %u LOGINS %" PRIu64 " SECONDS %" PRIu64 " LAST %" PRIu64
                 "\r\nEND USERSTATS\r\n",
                 page.user, page.logins, page.seconds, page.last);
        return;
    }
    ReplyText reply = {.text = out, .capacity = size};
    reply_append(&reply, "USERLOG\r\n");
    for (unsigned i = 0; i < page.count; i++) {
        const UserlogRow *e = &page.rows[i];
        reply_append(&reply, "USERROW %u %u %u %c %" PRIu64 " %" PRIu64 "\r\n", e->id,
                     e->connection, e->user, e->kind, e->at, e->seconds);
    }
    finish_log_page(&reply, page.next);
}
/* Keep the most recent complete connections and every live one. */
static void select_connections(unsigned char *keep) {
    unsigned remaining = userlog_keep;
    for (size_t i = count; i > 0 && remaining; i--) {
        const Event *e = &events[i - 1];
        if (closes_connection(e->kind)) {
            keep[e->connection] = 1;
            remaining--;
        }
    }
    for (unsigned i = 0; i < CONNECTION_MAX; i++) {
        if (live[i].id) {
            keep[live[i].id] = 1;
        }
    }
}

/* Remove retained logins and checkpoint deltas from the lifetime baseline.
 * The per-connection clock is needed only here, before ID remapping. */
static int retention_baseline(const unsigned char *keep, size_t slots, Stats *base) {
    uint64_t *previous = calloc(slots, sizeof(*previous));
    if (!previous) {
        return 0;
    }
    memcpy(base, totals, account_slots() * sizeof(*base));
    for (size_t i = 0; i < count; i++) {
        const Event *e = &events[i];
        if (!keep[e->connection] || !e->user) {
            continue;
        }
        if (e->kind == 'L') {
            base[e->user].logins--;
            previous[e->connection] = 0;
        } else if (strchr("TOEX", e->kind)) {
            base[e->user].elapsed -= e->elapsed - previous[e->connection];
            previous[e->connection] = e->kind == 'O' ? 0 : e->elapsed;
        }
    }
    free(previous);
    return 1;
}

static int write_retained_rows(Durable *next, const Stats *base, const unsigned char *keep,
                               uint32_t *mapping) {
    for (uint32_t i = 1; i <= highest_user; i++) {
        if (!base[i].logins) {
            continue;
        }
        char text[100];
        snprintf(text, sizeof(text), "%" PRIu64 " %" PRIu64 " %" PRIu64, base[i].logins,
                 base[i].elapsed, base[i].last);
        if (!dj_snapshot(next, 'S', i, 0, 0, text)) {
            return 0;
        }
    }
    for (size_t i = 0; i < count; i++) {
        const Event *e = &events[i];
        if (!keep[e->connection]) {
            continue;
        }
        if (e->kind == 'C') {
            if (!dj_snapshot(next, 'C', 0, 0, e->at, e->transport)) {
                return 0;
            }
            mapping[e->connection] = next->sequence;
            continue;
        }
        char text[32] = {0};
        if (e->kind != 'L') {
            snprintf(text, sizeof(text), "%" PRIu64, e->elapsed);
        }
        if (!dj_snapshot(next, e->kind, e->user, mapping[e->connection], e->at, text)) {
            return 0;
        }
    }
    return 1;
}

/** Prepare a synchronized ledger and a matching copy of the current runtime
 * slots without touching live state. The caller owns next even on failure.
 * Only successful staging makes the temporary name and saved slots usable.
 */
static int stage_retention(Durable *next, char *temporary, size_t path_capacity,
                           Live saved[CONNECTION_MAX]) {
    size_t slots = (size_t)journal.sequence + 1;
    unsigned char *keep = calloc(slots, 1);
    Stats *base = malloc(account_slots() * sizeof(*base));
    uint32_t *mapping = NULL;
    if (keep && base) {
        select_connections(keep);
        if (retention_baseline(keep, slots, base)) {
            mapping = calloc(slots, sizeof(*mapping));
        }
    }
    int ok = mapping != NULL;
    if (ok) {
        next->fd = journal_retention_open(journal_path, temporary, path_capacity);
        ok = next->fd >= 0 && journal_write_exact(next->fd, "LNUSER01", 8) &&
             write_retained_rows(next, base, keep, mapping) && DJ_SYNC(next->fd) == 0;
    }
    if (ok) {
        memcpy(saved, live, sizeof(live));
        for (unsigned i = 0; i < CONNECTION_MAX; i++) {
            if (saved[i].id) {
                saved[i].id = mapping[saved[i].id];
            }
        }
    }
    free(keep);
    free(mapping);
    free(base);
    return ok;
}

/* The connection ledger always replays the replacement under its separate lock. */
static int replace_journal(Durable *next, const char *temporary) {
    if (!dj_replace_snapshot(&journal, next, temporary, journal_path)) {
        return 0;
    }
#ifndef _WIN32
    dj_close(next);
    if (!journal_sync_parent(journal_path)) {
        journal.broken = 1;
        return 0;
    }
#endif
    return 1;
}

/* Retain complete connection graphs plus lifetime totals. No live session is
 * discarded. The separate ledger lock survives atomic snapshot replacement. */
int userlog_maintain(void) {
    if (!enabled || !userlog_keep) {
        return 1;
    }
    if (journal.broken) {
        return 0;
    }
    if (checked == journal.sequence && checked_count == count) {
        return 1;
    }
    checked = journal.sequence;
    checked_count = count;
    if (closed_connections <= userlog_keep) {
        return 1;
    }
    Durable next = {.fd = -1};
    char temporary[4160];
    Live saved[CONNECTION_MAX];
    if (!stage_retention(&next, temporary, sizeof(temporary), saved)) {
        dj_close(&next);
        return 0;
    }
    if (!replace_journal(&next, temporary)) {
        return 0;
    }
    reset_history();
    if (!dj_open(&journal, journal_path, "LNUSER01", replay, NULL)) {
        journal.broken = 1;
        return 0;
    }
    memcpy(live, saved, sizeof(live));
    checked = journal.sequence;
    checked_count = count;
    return 1;
}

/** Preserve lookup for a login with target zero accepted by legacy replay.
 * @param login Index of a login without a matching connection start.
 * @return Borrowed duration event until append or reset, or NULL if absent.
 */
static const Event *unlinked_duration(size_t login) {
    const Event *last = NULL;
    for (size_t i = login + 1; i < count; i++) {
        if (events[i].connection == events[login].connection && strchr("TOEX", events[i].kind)) {
            last = &events[i];
            if (last->kind != 'T') {
                break;
            }
        }
    }
    return last;
}

static void session_row(size_t index, uint64_t now, UserlogSessionRow *row) {
    const Event *e = &events[index];
    const Event *start = connection_start(e->connection, index);
    const Event *last = NULL;
    if (!start) {
        last = unlinked_duration(index);
    } else if (e->last_duration) {
        last = &events[e->last_duration - 1];
    }
    uint64_t end = last && last->kind != 'T' ? last->at : 0;
    uint64_t elapsed = last ? last->elapsed : 0;
    if (!end) {
        Live *l = connection(e->connection);
        if (l && l->user == e->user && now >= l->start) {
            elapsed = now - l->start;
        }
    }
    *row = (UserlogSessionRow){.connection = e->connection,
                               .user = e->user,
                               .login_at = e->at,
                               .logout_at = end,
                               .seconds = elapsed / 1000,
                               .ordinal = e->ordinal};
    strcpy(row->transport, start ? start->transport : "UNKNOWN");
}

const char *userlog_session_page(uint32_t user, uint32_t cursor, int all, uint64_t now,
                                 UserlogSessionPage *page) {
    memset(page, 0, sizeof(*page));
    const char *error = page_error(user, cursor);
    if (error) {
        return error;
    }
    HistoryWindow window = history_window(cursor);
    while (page->count < sizeof(page->rows) / sizeof(page->rows[0]) &&
           advance_history(&window, user, all)) {
        if (events[window.position].kind == 'L') {
            session_row(window.position, now, &page->rows[page->count++]);
        }
    }
    page->next = history_continuation(window);
    return NULL;
}

void userlog_table(uint32_t user, uint32_t cursor, int all, uint64_t now, char *out, size_t size) {
    UserlogSessionPage page;
    const char *error = userlog_session_page(user, cursor, all, now, &page);
    if (error) {
        snprintf(out, size, "%s", error);
        return;
    }
    ReplyText reply = {.text = out, .capacity = size};
    reply_append(&reply, "USERTABLE LOGIN LOGOUT SECONDS COUNT TRANSPORT\r\n");
    for (unsigned i = 0; i < page.count; i++) {
        const UserlogSessionRow *row = &page.rows[i];
        reply_append(&reply,
                     "SESSIONROW %u %u %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %s\r\n",
                     row->connection, row->user, row->login_at, row->logout_at, row->seconds,
                     row->ordinal, row->transport);
    }
    finish_log_page(&reply, page.next);
}
