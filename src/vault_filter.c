#include "vault_filter.h"
#include "vault_board_path.h"
#include <string.h>

/* ASCII letters compare case-insensitively; UTF-8 text otherwise matches bytes.
 * No locale-dependent byte folding can damage Japanese text. */
static unsigned fold(unsigned c) {
    return c >= 'A' && c <= 'Z' ? c + 32 : c;
}
/* DOS-style matching compares the stem and extension separately. A star
 * accepts the rest of its part immediately. A question mark can match a
 * space beyond the actual name. Neither operation uses the host locale.
 */
static int wildcard_part(const char *name, size_t length, const char *pattern, size_t width) {
    for (size_t i = 0; i < width; i++) {
        if (pattern[i] == '*') {
            return 1;
        }
        unsigned value = i < length ? (unsigned char)name[i] : ' ';
        if (pattern[i] != '?' && fold((unsigned char)pattern[i]) != fold(value)) {
            return 0;
        }
    }
    return width >= length;
}

static int wildcard(const char *name, const char *pattern) {
    const char *separator = strrchr(pattern, '.');
    if (!separator) {
        return wildcard_part(name, strlen(name), pattern, strlen(pattern));
    }
    const char *dot = strrchr(name, '.');
    const char *extension = dot ? dot + 1 : "";
    size_t stem = dot ? (size_t)(dot - name) : strlen(name);
    return wildcard_part(name, stem, pattern, (size_t)(separator - pattern)) &&
           wildcard_part(extension, strlen(extension), separator + 1, strlen(separator + 1));
}

static int contains(const char *text, const char *query) {
    if (!*query) {
        return 1;
    }
    for (; *text; text++) {
        size_t i = 0;
        while (query[i] && text[i] &&
               fold((unsigned char)text[i]) == fold((unsigned char)query[i])) {
            i++;
        }
        if (!query[i]) {
            return 1;
        }
    }
    return 0;
}

static int matches_file(const VaultEntry *entry, const char *query, VaultSearchField field) {
    if (field == VAULT_SEARCH_DESCRIPTION) {
        return contains(entry->description, query);
    }
    if (strpbrk(query, "*?")) {
        return wildcard(entry->name, query);
    }
    return contains(entry->name, query) ||
           (field == VAULT_SEARCH_ALL &&
            (contains(entry->description, query) || contains(entry->category, query)));
}

int vault_category_under(const char *name, const char *parent) {
    return !strcmp(name, parent) || vault_descendant_path(name, parent, strlen(parent)) != NULL;
}

/* Before boards are configured, search matches a literal category. News
 * has always included descendants, even for an explicit empty root.
 */
int vault_filter_matches(const VaultFilter *filter, const VaultEntry *entry, int has_boards) {
    if (filter->category) {
        int subtree = has_boards || filter->kind == VAULT_FILTER_NEWS;
        int in_scope = subtree ? vault_category_under(entry->category, filter->category)
                               : !strcmp(entry->category, filter->category);
        if (!in_scope) {
            return 0;
        }
    }
    if (filter->kind == VAULT_FILTER_NEWS) {
        return entry->created >= filter->since;
    }
    return matches_file(entry, filter->query, filter->field);
}

VaultCategory *vault_category_match(VaultCategory *rows, size_t count, const char *name) {
    for (size_t i = 0; i < count; i++) {
        if (!strcmp(rows[i].name, name)) {
            return &rows[i];
        }
    }
    return NULL;
}

void vault_category_collect(VaultCategoryWindow *window, const VaultEntry *entry) {
    VaultCategory *row = vault_category_match(window->rows, window->used, entry->category);
    if (row) {
        row->count++;
    } else if (window->used < VAULT_SCAN_IDS) {
        size_t i = window->used++;
        window->first[i] = entry->id;
        strcpy(window->rows[i].name, entry->category);
        window->rows[i].count = 1;
    }
}

size_t vault_category_select(const VaultCategoryWindow *window,
                             VaultCategory out[VAULT_PAGE_ENTRIES], uint32_t *resume) {
    size_t count = 0;
    for (size_t i = 0; i < window->used; i++) {
        if (!window->rows[i].count) {
            continue;
        }
        out[count++] = window->rows[i];
        if (count == VAULT_PAGE_ENTRIES) {
            *resume = window->first[i] + 1;
            break;
        }
    }
    return count;
}
