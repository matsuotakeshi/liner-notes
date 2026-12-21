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
    uint64_t since;       /* Inclusive for news. */
} VaultFilter;

int vault_category_under(const char *name, const char *parent);
int vault_filter_matches(const VaultFilter *filter, const VaultEntry *entry, int has_boards);

#endif
