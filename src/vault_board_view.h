#ifndef LINER_VAULT_BOARD_VIEW_H
#define LINER_VAULT_BOARD_VIEW_H

/** @file
 * @brief Project authorized board records into caller-owned results.
 * The caller checks the read capability and request syntax and holds the
 * journal lock. The catalog and principal are borrowed only for this call.
 */
#include "vault_catalog.h"

/** Clear out even if the exact board is missing or hidden. Only a permitted
 * detail includes the guide, delegate, layout and management flag. */
VaultResult vault_board_detail(const VaultCatalog *catalog, const Principal *p, const char *name,
                               VaultBoard *out);

/** Return the number of summaries copied. Only the catalog order cache may
 * change. A zero cursor starts the list and a zero next ends it. */
size_t vault_board_page(VaultCatalog *catalog, const Principal *p, uint32_t cursor,
                        VaultBoard out[VAULT_PAGE_ENTRIES], uint32_t *next);

#endif
