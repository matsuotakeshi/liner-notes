#ifndef VAULT_H
#define VAULT_H
#include "vault_types.h"
/* No BBS, account-store, sockets, UI or authentication dependencies. One owner
 * thread per handle. Separate processes coordinate using the journal lock. */
VaultResult vault_init(const char *directory);
VaultResult vault_open(const char *directory, Vault **out);
void vault_close(Vault *vault);
uint32_t vault_last_id(Vault *);
VaultResult vault_compact_index(Vault *, const char *new_output);
/* Optional live authorization checkpoint; callback never performs storage I/O. */
void vault_set_guard(Vault *, int (*guard)(void *), void *context);
VaultResult vault_list(Vault *, const Principal *, uint32_t cursor,
                       VaultEntry out[VAULT_PAGE_ENTRIES], size_t *count, uint32_t *next);
VaultResult vault_info(Vault *, const Principal *, uint32_t id, VaultEntry *out);
VaultResult vault_read(Vault *, const Principal *, uint32_t id, uint32_t offset,
                       unsigned char out[VAULT_CHUNK], size_t *count);
VaultResult vault_read_block(Vault *, const Principal *, uint32_t, uint32_t, unsigned char *,
                             size_t, size_t *);
/* Local administration only; no filesystem path is accepted from BBS clients. */
VaultResult vault_import(Vault *, const Principal *, const char *source, const char *name,
                         const char *description, VaultEntry *out);
VaultResult vault_upload_protocol(Vault *, const Principal *, uint32_t, const char *);
VaultResult vault_protocol(Vault *, const Principal *, uint32_t, char[VAULT_PROTOCOL_BYTES + 1]);
VaultResult vault_copy(Vault *, const Principal *, uint32_t, const char *, VaultEntry *);
VaultResult vault_rename(Vault *, const Principal *, uint32_t, const char *);
VaultResult vault_password(Vault *, const Principal *, const char *, const char *);
VaultResult vault_unlock(Vault *, const Principal *, const char *, const char *, uint32_t *,
                         uint32_t *);
VaultResult vault_owner(Vault *, const Principal *, uint32_t, const char *);
VaultResult vault_ascii(Vault *, const Principal *, uint32_t, int);
VaultResult vault_board_metadata(Vault *, const Principal *, const char *, char, const char *);
VaultResult vault_description(Vault *, const Principal *, uint32_t, const char *);
VaultResult vault_restore(Vault *, const Principal *, uint32_t);
VaultResult vault_news_in(Vault *, const Principal *, uint32_t, uint64_t, const char *,
                          VaultEntry[VAULT_PAGE_ENTRIES], size_t *, uint32_t *);
VaultResult vault_news(Vault *, const Principal *, uint32_t, uint64_t,
                       VaultEntry out[VAULT_PAGE_ENTRIES], size_t *, uint32_t *);
VaultResult vault_board_check(Vault *, const Principal *, const char *);
int vault_log_policy(Vault *, uint32_t, unsigned *, unsigned *);
VaultResult vault_board_get(Vault *, const Principal *, const char *, VaultBoard *);
VaultResult vault_board_set(Vault *, const Principal *, const char *, const char *, const char *);
VaultResult vault_boards(Vault *, const Principal *, uint32_t, VaultBoard out[VAULT_PAGE_ENTRIES],
                         size_t *, uint32_t *);
VaultResult vault_import_in(Vault *, const Principal *, const char *, const char *, const char *,
                            const char *, VaultEntry *);
VaultResult vault_upload_start_in(Vault *, const Principal *, uint32_t, const unsigned char[32],
                                  const char *, const char *, const char *, uint32_t *);
VaultResult vault_reclaim(Vault *, const Principal *, uint32_t);
VaultResult vault_hide(Vault *, const Principal *, uint32_t id);
VaultResult vault_search_field(Vault *, const Principal *, uint32_t, const char *, const char *,
                               VaultSearchField, VaultEntry[VAULT_PAGE_ENTRIES], size_t *,
                               uint32_t *);
VaultResult vault_search(Vault *, const Principal *, uint32_t cursor, const char *query,
                         const char *category, VaultEntry out[VAULT_PAGE_ENTRIES], size_t *count,
                         uint32_t *next);
VaultResult vault_category(Vault *, const Principal *, uint32_t id, const char *category);
VaultResult vault_categories(Vault *, const Principal *, uint32_t cursor,
                             VaultCategory out[VAULT_PAGE_ENTRIES], size_t *count, uint32_t *next);
VaultResult vault_audit(Vault *, const Principal *, uint32_t cursor, VaultEvent out[VAULT_AUDIT_PAGE_ENTRIES],
                        size_t *count, uint32_t *next);
/* Caller authenticates on every call. Upload IDs are not bearer credentials.
 * Reservation and finalization are durable. Data is sequential; identical
 * chunk retries are accepted. A successful commit can be retried safely. */
VaultResult vault_upload_start(Vault *, const Principal *, uint32_t size,
                               const unsigned char sha256[32], const char *name,
                               const char *description, uint32_t *id);
VaultResult vault_upload_status(Vault *, const Principal *, uint32_t id, VaultUpload *out);
VaultResult vault_upload_write(Vault *, const Principal *, uint32_t id, uint32_t offset,
                               const unsigned char *bytes, size_t count, uint32_t *received);
VaultResult vault_upload_write_block(Vault *, const Principal *, uint32_t, uint32_t,
                                     const unsigned char *, size_t, uint32_t *);
VaultResult vault_upload_finish(Vault *, const Principal *, uint32_t id, VaultEntry *out);
VaultResult vault_upload_cancel(Vault *, const Principal *, uint32_t id);
const char *vault_result_name(VaultResult result);
#endif
