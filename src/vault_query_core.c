#define _POSIX_C_SOURCE 200809L
#include "vault_query_core.h"
#include "vault_board_path.h"
#include "vault.h"
#include "runtime_limits.h"
#include "vault_core_result.h"
#include <string.h>

/* Keep the repository cursor even if the entire page is newer than the cutoff. */
static void apply_news_cutoff(VaultQueryFiles *out, uint64_t until) {
    size_t kept = 0;
    for (size_t i = 0; i < out->count; i++) {
        if (out->rows[i].created <= until) {
            out->rows[kept++] = out->rows[i];
        }
    }
    memset(out->rows + kept, 0, sizeof(out->rows) - kept * sizeof(out->rows[0]));
    out->count = kept;
}

/** A failed scope lookup is indistinguishable from a board the reader cannot access. */
static int scope_visible(Vault *v, const Principal *p, const char *name) {
    VaultBoard board;
    return vault_board_get(v, p, name, &board) == VAULT_OK;
}

/** Check an explicit scope (even the root) before reporting invalid filters.
 * The repository also enforces read access when it fetches the actual page. */
static VaultResult validate_file_query(Vault *v, const Principal *p, const VaultQuery *q) {
    if (!q || (q->check_scope && !q->scope)) {
        return VAULT_INVALID;
    }
    if (q->check_scope && !scope_visible(v, p, q->scope)) {
        return VAULT_DENIED;
    }
    if (q->news ? !q->date_valid : !q->pattern) {
        return VAULT_INVALID;
    }
    return VAULT_OK;
}

VaultResult vault_query_files(Vault *v, const Principal *p, const VaultQuery *q,
                              VaultQueryFiles *out) {
    VaultResult r = vault_core_begin(v, p, out, sizeof(*out));
    if (r != VAULT_OK) {
        return r;
    }
    r = validate_file_query(v, p, q);
    if (r != VAULT_OK) {
        return r;
    }
    if (q->news) {
        r = vault_news_in(v, p, q->cursor, q->since, q->scope, out->rows, &out->count, &out->next);
        if (r == VAULT_OK && q->has_until) {
            apply_news_cutoff(out, q->until);
        }
    } else {
        r = vault_search_field(v, p, q->cursor, q->pattern, q->scope, q->field, out->rows,
                               &out->count, &out->next);
    }
    return vault_core_finish(r, out, sizeof(*out));
}

typedef struct {
    uint64_t files;
    uint64_t file_bytes;
    uint64_t batch_bytes;
} MatchLimits;

/** Filter one successful repository page before charging any of its entries. */
static VaultResult match_page(VaultQueryMatch *out, const VaultEntry *rows, size_t count,
                              const char *scope, const MatchLimits *limits) {
    for (size_t i = 0; i < count; i++) {
        const VaultEntry *entry = &rows[i];
        if (scope && strcmp(entry->category, scope)) {
            continue;
        }
        if (out->count >= limits->files || entry->size > limits->file_bytes ||
            out->bytes + entry->size > limits->batch_bytes) {
            return VAULT_LIMIT;
        }
        out->ids[out->count++] = entry->id;
        out->bytes += entry->size;
    }
    return VAULT_OK;
}

VaultResult vault_query_match(Vault *v, const Principal *p, const char *pattern, const char *scope,
                              VaultQueryMatch *out) {
    VaultResult r = vault_core_begin(v, p, out, sizeof(*out));
    if (r != VAULT_OK) {
        return r;
    }
    if (!pattern) {
        return VAULT_INVALID;
    }
    const MatchLimits limits = {.files = ln_batch_file_limit(),
                                .file_bytes = ln_file_byte_limit(),
                                .batch_bytes = ln_batch_byte_limit()};
    uint32_t cursor = 0;
    do {
        VaultEntry rows[VAULT_PAGE_ENTRIES];
        size_t count;
        r = vault_search(v, p, cursor, pattern, scope, rows, &count, &cursor);
        if (r == VAULT_OK) {
            r = match_page(out, rows, count, scope, &limits);
        }
    } while (r == VAULT_OK && cursor);
    return vault_core_finish(r, out, sizeof(*out));
}

/** Keep the full path for navigation and use the leaf name only as a missing label. */
static void append_direct_child(VaultQueryChildren *out, const VaultBoard *board,
                                const char *parent, size_t length) {
    const char *name = board->name;
    const char *leaf = vault_descendant_path(name, parent, length);
    if (!leaf || strchr(leaf, '/')) {
        return;
    }
    VaultQueryChild *row = &out->rows[out->count++];
    strcpy(row->name, name);
    strcpy(row->display, *board->display ? board->display : leaf);
}

VaultResult vault_query_children(Vault *v, const Principal *p, const char *parent, uint32_t cursor,
                                 VaultQueryChildren *out) {
    VaultResult r = vault_core_begin(v, p, out, sizeof(*out));
    if (r != VAULT_OK) {
        return r;
    }
    if (!parent) {
        return VAULT_INVALID;
    }
    size_t length = strlen(parent);
    if (length > VAULT_CATEGORY_BYTES) {
        return VAULT_INVALID;
    }
    /* Root navigation does not require a registered root board. */
    if (length && !scope_visible(v, p, parent)) {
        return VAULT_DENIED;
    }
    do {
        VaultBoard boards[VAULT_PAGE_ENTRIES];
        size_t count;
        r = vault_boards(v, p, cursor, boards, &count, &cursor);
        if (r != VAULT_OK) {
            break;
        }
        /* The cursor points past the entire page, so never stop inside it. */
        for (size_t i = 0; i < count; i++) {
            append_direct_child(out, &boards[i], parent, length);
        }
    } while (cursor && out->count < VAULT_PAGE_ENTRIES);
    out->next = cursor;
    return vault_core_finish(r, out, sizeof(*out));
}

VaultResult vault_query_detail(Vault *v, const Principal *p, uint32_t id, VaultQueryDetail *out) {
    VaultResult r = vault_core_begin(v, p, out, sizeof(*out));
    if (r != VAULT_OK) {
        return r;
    }
    r = vault_info(v, p, id, &out->entry);
    if (r == VAULT_OK && vault_protocol(v, p, id, out->protocol) != VAULT_OK) {
        r = VAULT_STORAGE;
    }
    return vault_core_finish(r, out, sizeof(*out));
}
VaultResult vault_query_boards(Vault *v, const Principal *p, uint32_t cursor,
                               VaultQueryBoards *out) {
    VaultResult r = vault_core_begin(v, p, out, sizeof(*out));
    if (r != VAULT_OK) {
        return r;
    }
    return vault_core_finish(vault_boards(v, p, cursor, out->rows, &out->count, &out->next), out,
                             sizeof(*out));
}
VaultResult vault_query_categories(Vault *v, const Principal *p, uint32_t cursor,
                                   VaultQueryCategories *out) {
    VaultResult r = vault_core_begin(v, p, out, sizeof(*out));
    if (r != VAULT_OK) {
        return r;
    }
    return vault_core_finish(vault_categories(v, p, cursor, out->rows, &out->count, &out->next),
                             out, sizeof(*out));
}
VaultResult vault_query_audit(Vault *v, const Principal *p, uint32_t cursor, VaultQueryAudit *out) {
    VaultResult r = vault_core_begin(v, p, out, sizeof(*out));
    if (r != VAULT_OK) {
        return r;
    }
    return vault_core_finish(vault_audit(v, p, cursor, out->rows, &out->count, &out->next), out,
                             sizeof(*out));
}
