#ifndef LINER_VAULT_FILTER_H
#define LINER_VAULT_FILTER_H

#include "vault_types.h"

/* Internal selection criteria only. Strings are borrowed for a single page.
 * The vault must check visibility before passing an entry to the filter.
 */
typedef struct {
    enum { VAULT_FILTER_SEARCH, VAULT_FILTER_NEWS } kind;
    const char *category; /* NULL includes every visible category. */
    const char *query;    /* Required only for search. */
    VaultSearchField field;
    uint64_t since; /* Inclusive for news. */
} VaultFilter;

int vault_category_under(const char *name, const char *parent);
int vault_filter_matches(const VaultFilter *filter, const VaultEntry *entry, int has_boards);

enum { VAULT_PAGE_ENTRIES = 8, VAULT_SCAN_IDS = 256 };

/** Distinct visible names in one scan window, in file ID order.
 * A zero count means the name was also visible before this window.
 */
typedef struct {
    VaultCategory rows[VAULT_SCAN_IDS];
    uint32_t first[VAULT_SCAN_IDS];
    size_t used;
} VaultCategoryWindow;

/** Borrow the matching row, or NULL. Root and case are significant. */
VaultCategory *vault_category_match(VaultCategory *rows, size_t count, const char *name);
/** Add one visible file from the window. No index pointers are retained. */
void vault_category_collect(VaultCategoryWindow *window, const VaultEntry *entry);
/** Copy up to eight new names. On a full page, resume after the eighth first ID. */
size_t vault_category_select(const VaultCategoryWindow *window, VaultCategory out[VAULT_PAGE_ENTRIES],
                             uint32_t *resume);

#endif
