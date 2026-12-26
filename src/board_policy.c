#define _POSIX_C_SOURCE 200809L
#include "board_policy.h"
#include "catalog.h"
#include "members.h"
#include "journal_number.h"
#include "journal_text.h"
#include "store_limits.h"
#include "board_password.h"
#include "hex_lower.h"
#include <openssl/crypto.h>
#include <string.h>
#include <stdio.h>
typedef struct {
    int deleted, menu;
    uint32_t order, max_articles, keep, revision;
    uint64_t max_bytes;
    unsigned char salt[BOARD_PASSWORD_SALT], hash[BOARD_PASSWORD_HASH];
    char info[BOARD_INFO_MAX + 1];
} Policy;
static Policy boards[CATALOG_MAX + 1];
static Durable journal = {-1, 0, 0};
static const uint32_t *unlocked;
static JournalText guide;
static char pending_info[BOARD_INFO_MAX + 1];

/** Check the complete record before changing any policy field. The live
 * command passes NULL to validate before append. Replay publishes the values
 * while keeping existing guide, password and deletion state intact. */
static int parse_options(const char *text, Policy *out) {
    int menu;
    if (!strncmp(text, "BOARD ", 6)) {
        menu = 0;
        text += 6;
    } else if (!strncmp(text, "MENU ", 5)) {
        menu = 1;
        text += 5;
    } else {
        return 0;
    }
    uint32_t order;
    uint32_t articles;
    uint64_t bytes;
    uint32_t keep;
    if (!journal_number32(&text, UINT32_MAX, ' ', &order) ||
        !journal_number32(&text, CONTENT_ID_MAX, ' ', &articles) ||
        !journal_number64(&text, UINT64_C(1099511627776), ' ', &bytes) ||
        !journal_number32(&text, 100000, '\0', &keep)) {
        return 0;
    }
    if (out) {
        out->menu = menu;
        out->order = order;
        out->max_articles = articles;
        out->max_bytes = bytes;
        out->keep = keep;
    }
    return 1;
}

static int information_valid(const char *s) {
    for (const unsigned char *p = (const unsigned char *)s; *p; p++)
        if ((*p < 32 && *p != '\r' && *p != '\n' && *p != '\t') || *p == 127)
            return 0;
    return 1;
}
static int apply_guide(Policy *policy, const DurableRow *row) {
    JournalTextStatus status = journal_text_next(&guide, row);
    if (status != JOURNAL_TEXT_COMPLETE) {
        return status == JOURNAL_TEXT_MORE;
    }
    if (!information_valid(guide.text)) {
        return 0;
    }
    memcpy(policy->info, guide.text, guide.used + 1);
    guide.target = 0;
    return 1;
}

static int apply(void *unused, const DurableRow *r) {
    (void)unused;
    if (!catalog_known(r->target) || !members_name(r->actor)) {
        return 0;
    }
    Policy *p = &boards[r->target];
    if (guide.target) {
        return apply_guide(p, r);
    }
    if (r->kind == 'I') {
        uint32_t length;
        const char *cursor = r->text;
        return journal_number32(&cursor, BOARD_INFO_MAX, '\0', &length) &&
               journal_text_begin(&guide, r, length, pending_info, sizeof(pending_info));
    }
    if (r->kind == 'O') {
        return parse_options(r->text, p);
    }
    if (r->kind == 'D') {
        if (*r->text || r->target == 1 || p->deleted)
            return 0;
        p->deleted = 1;
        return 1;
    }
    if (r->kind == 'P') {
        if (!*r->text) {
            p->revision = 0;
            OPENSSL_cleanse(p->salt, sizeof(p->salt));
            OPENSSL_cleanse(p->hash, sizeof(p->hash));
            return 1;
        }
        const size_t split = 2 * sizeof(p->salt);
        if (strlen(r->text) != BOARD_PASSWORD_TEXT || r->text[split] != ' ' ||
            !hex_lower_decode_span(r->text, split, p->salt, sizeof(p->salt)) ||
            !hex_lower_decode(r->text + split + 1, p->hash, sizeof(p->hash))) {
            return 0;
        }
        p->revision = r->sequence;
        return 1;
    }
    return 0;
}
int policy_open(const char *base) {
    memset(boards, 0, sizeof(boards));
    for (unsigned i = 1; i <= CATALOG_MAX; i++) {
        boards[i].order = i;
        boards[i].keep = 1000;
    }
    unlocked = NULL;
    guide.target = 0;
    char path[4096];
    int n = snprintf(path, sizeof(path), "%s.boardpolicy", base);
    if (n <= 0 || (size_t)n >= sizeof(path) || !dj_open(&journal, path, "LNBDP001", apply, NULL) ||
        guide.target) {
        policy_close();
        return 0;
    }
    return 1;
}
void policy_close(void) {
    dj_close(&journal);
    unlocked = NULL;
    memset(boards, 0, sizeof(boards));
}
int policy_broken(void) {
    return journal.broken;
}
void policy_context(const uint32_t *grants) {
    unlocked = grants;
}
int policy_deleted(uint32_t b) {
    return b && b <= CATALOG_MAX && boards[b].deleted;
}
int policy_menu(uint32_t b) {
    return b && b <= CATALOG_MAX && boards[b].menu;
}
uint32_t policy_order(uint32_t b) {
    return boards[b].order;
}
uint32_t policy_log_keep(uint32_t b) {
    return boards[b].keep;
}
uint32_t policy_max_articles(uint32_t b) {
    return boards[b].max_articles;
}
uint64_t policy_max_bytes(uint32_t b) {
    return boards[b].max_bytes;
}
const char *policy_info(uint32_t b) {
    return boards[b].info;
}
int policy_locked(uint32_t b, uint32_t user) {
    if (catalog_manage(b, user))
        return 0;
    for (uint32_t p = b; p; p = catalog_parent(p))
        if (boards[p].revision && (!unlocked || unlocked[p] != boards[p].revision))
            return (int)p;
    return 0;
}

static int append_policy(DurableRow *row) {
    if (!dj_append(&journal, row) || !apply(NULL, row)) {
        journal.broken = 1;
        return 0;
    }
    return 1;
}

static int append(uint32_t board, uint32_t actor, char kind, const char *text) {
    DurableRow row = {.kind = kind, .actor = actor, .target = board};
    snprintf(row.text, sizeof(row.text), "%s", text);
    return append_policy(&row);
}

int policy_options(uint32_t board, uint32_t actor, const char *text) {
    if (!parse_options(text, NULL)) {
        return -1;
    }
    return append(board, actor, 'O', text);
}

int policy_password(uint32_t b, uint32_t actor, const char *password) {
    if (!*password) {
        return append(b, actor, 'P', "");
    }
    char text[BOARD_PASSWORD_TEXT + 1];
    if (board_password_create(password, text) != BOARD_PASSWORD_OK) {
        return 0;
    }
    int ok = append(b, actor, 'P', text);
    OPENSSL_cleanse(text, sizeof(text));
    return ok;
}

uint32_t policy_unlock(uint32_t b, const char *password) {
    if (!b || b > CATALOG_MAX || !boards[b].revision) {
        return 0;
    }
    const Policy *p = &boards[b];
    return board_password_check(password, p->salt, p->hash) == BOARD_PASSWORD_OK ? p->revision : 0;
}

int policy_information(uint32_t board, uint32_t actor, const char *body) {
    size_t bytes = strlen(body);
    if (bytes > BOARD_INFO_MAX || !information_valid(body)) {
        return -1;
    }
    DurableRow row = {.actor = actor, .target = board};
    snprintf(row.text, sizeof(row.text), "%zu", bytes);
    return journal_text_write(&row, body, bytes, append_policy);
}

int policy_delete(uint32_t b, uint32_t actor) {
    return append(b, actor, 'D', "");
}
int policy_settings(uint32_t b, BoardPolicySettings *out) {
    if (!out)
        return 0;
    memset(out, 0, sizeof(*out));
    if (!catalog_exists(b) || policy_broken())
        return 0;
    const Policy *p = &boards[b];
    out->menu = p->menu;
    out->password_set = p->revision != 0;
    out->order = p->order;
    out->max_articles = p->max_articles;
    out->max_bytes = p->max_bytes;
    out->log_keep = p->keep;
    return 1;
}
