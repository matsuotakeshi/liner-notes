#ifndef VAULT_H
#define VAULT_H

/** @file
 * @brief File vault operations independent of BBS, UI, sockets and account storage.
 *
 * One owner thread per handle. Separate processes coordinate through the journal lock.
 * Authenticate on every call and supply the current principal. File and reservation
 * IDs confer no authority. Inputs are borrowed for the call unless noted. The caller
 * owns all output storage and must check the result before consuming it.
 *
 * Locked operations can return VAULT_BUSY on contention or VAULT_STORAGE on failure.
 * A failed replay or index write can retire the handle. Close and reopen it to inspect
 * durable state before deciding whether to retry. A failed operation can leave records.
 */
#include "vault_types.h"

/** @brief Initialize a local vault or verify an existing index.
 * @param[in] directory Local vault directory to prepare.
 * @return VAULT_OK if usable. An existing index that cannot be reopened yields VAULT_STORAGE.
 */
VaultResult vault_init(const char *directory);

/** @brief Open a vault and replay its index with the configured limits.
 * @param[in] directory Local directory name copied into the handle.
 * @param[out] out New owned handle on success. NULL on failure. Release with vault_close.
 * @return VAULT_OK on success, VAULT_INVALID for invalid limits, or an open or replay error.
 */
VaultResult vault_open(const char *directory, Vault **out);

/** @brief Release cached state and the handle.
 * @param[in,out] v Owned handle consumed by the call. NULL is allowed.
 */
void vault_close(Vault *v);

/** @brief Inspect the cached high-water mark without replaying the journal.
 * @param[in] v Borrowed handle, possibly NULL.
 * @return Last assigned ID including reservations, or zero for NULL or no assignments.
 */
uint32_t vault_last_id(Vault *v);

/** @brief Project a locked vault into a separate offline index.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] output New exclusive local path. Retain the source as the audit history.
 * @return VAULT_OK for a synced copy. Discard any partial output on failure.
 */
VaultResult vault_compact_index(Vault *v, const char *output);

/** @brief Set the optional live authorization checkpoint.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] guard Callback retained until replaced or closed. No storage I/O. NULL disables it.
 * @param[in] context Borrowed callback state that must remain valid while installed.
 */
void vault_set_guard(Vault *v, int (*guard)(void *), void *context);

/** @brief List visible published files in ID order.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] cursor File ID to resume at, or zero to start.
 * @param[out] out Caller array of VAULT_PAGE_ENTRIES rows.
 * @param[out] count Number of rows copied. Zero on failure.
 * @param[out] next Continuation even for an empty page, or zero on exhaustion or error.
 * @return VAULT_OK for a valid page, otherwise an access, input or index error.
 */
VaultResult vault_list(Vault *v, const Principal *p, uint32_t cursor,
                       VaultEntry out[VAULT_PAGE_ENTRIES], size_t *count, uint32_t *next);

/** @brief Check visibility and open the payload before returning metadata.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] id Persistent file ID.
 * @param[out] out Entry copy on success only.
 * @return VAULT_OK on success. Readers get VAULT_NOT_FOUND for missing or inaccessible files.
 */
VaultResult vault_info(Vault *v, const Principal *p, uint32_t id, VaultEntry *out);

/** @brief Read up to VAULT_CHUNK bytes from a visible payload.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] id Persistent file ID.
 * @param[in] offset Starting byte position. The exact end is valid.
 * @param[out] out Caller buffer for VAULT_CHUNK bytes.
 * @param[out] count Bytes available in out, zero at EOF or on failure.
 * @return VAULT_OK including EOF. Ignore the buffer on any error.
 */
VaultResult vault_read(Vault *v, const Principal *p, uint32_t id, uint32_t offset,
                       unsigned char out[VAULT_CHUNK], size_t *count);

/** @brief Read up to VAULT_BLOCK bytes from a visible payload.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] id Persistent file ID.
 * @param[in] offset Starting byte position. The exact end is valid.
 * @param[out] out Caller buffer for limit bytes.
 * @param[in] limit Requested byte capacity from one through VAULT_BLOCK.
 * @param[out] count Bytes available in out, zero at EOF or on failure.
 * @return VAULT_OK including EOF. Ignore the buffer on any error.
 */
VaultResult vault_read_block(Vault *v, const Principal *p, uint32_t id, uint32_t offset,
                             unsigned char *out, size_t limit, size_t *count);

/** @brief Import a local file as a global manager into the root.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] source Trusted local source path. Never accept this path from a BBS client.
 * @param[in] name Display filename, never a filesystem path.
 * @param[in] description Initial file description.
 * @param[out] out Copy of the new entry on success.
 * @return VAULT_OK after publication. VAULT_LIMIT also covers failure to measure the source.
 */
VaultResult vault_import(Vault *v, const Principal *p, const char *source, const char *name,
                         const char *description, VaultEntry *out);

/** @brief Import a local file as a global manager into a category.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] source Trusted local source path. Never accept this path from a BBS client.
 * @param[in] name Display filename, never a filesystem path.
 * @param[in] description Initial file description.
 * @param[in] category Virtual destination path, empty for the root.
 * @param[out] out Copy of the new entry on success.
 * @return VAULT_OK after publication. VAULT_LIMIT also covers failure to measure the source.
 */
VaultResult vault_import_in(Vault *v, const Principal *p, const char *source, const char *name,
                            const char *description, const char *category, VaultEntry *out);

/** @brief Record a protocol label for the original uploader.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] id Upload reservation ID.
 * @param[in] protocol Validated transfer protocol label.
 * @return VAULT_OK on update or identical retry. A different subject gets VAULT_DENIED.
 */
VaultResult vault_upload_protocol(Vault *v, const Principal *p, uint32_t id, const char *protocol);

/** @brief Read the protocol label after the same payload checks as vault_info.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] id Persistent file ID.
 * @param[out] out Buffer for VAULT_PROTOCOL_BYTES plus NUL. Missing labels read as UNKNOWN.
 * @return VAULT_OK on success. Ignore the buffer on failure.
 */
VaultResult vault_protocol(Vault *v, const Principal *p, uint32_t id,
                           char out[VAULT_PROTOCOL_BYTES + 1]);

/** @brief Copy a published file while managing both source and destination.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] id Persistent file ID.
 * @param[in] category Virtual destination path, empty for the root.
 * @param[out] out Copy of the new entry on success.
 * @return VAULT_OK after all records. A metadata error can leave the new file published.
 */
VaultResult vault_copy(Vault *v, const Principal *p, uint32_t id, const char *category,
                       VaultEntry *out);

/** @brief Rename a retained file without changing its payload path.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] id Persistent file ID.
 * @param[in] name Display filename, never a filesystem path.
 * @return VAULT_OK after recording the name. Publisher identity alone is insufficient.
 */
VaultResult vault_rename(Vault *v, const Principal *p, uint32_t id, const char *name);

/** @brief Set or clear board password protection.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] name Virtual board path, empty for the root.
 * @param[in] password Borrowed plaintext. An empty string removes protection.
 * @return VAULT_OK on success or a validation, authorization or storage error.
 */
VaultResult vault_password(Vault *v, const Principal *p, const char *name, const char *password);

/** @brief Verify a board password without changing the supplied principal.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] name Virtual board path, empty for the root.
 * @param[in] password Borrowed candidate password.
 * @param[out] id One-based board ID on success.
 * @param[out] revision Matching grant revision on success. The caller manages session grants.
 * @return VAULT_OK on match. VAULT_NOT_FOUND if unprotected. Failure leaves both outputs intact.
 */
VaultResult vault_unlock(Vault *v, const Principal *p, const char *name, const char *password,
                         uint32_t *id, uint32_t *revision);

/** @brief Transfer publisher attribution under management authority.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] id Persistent file ID.
 * @param[in] subject New publisher subject.
 * @return VAULT_OK after recording the change, otherwise the edit error.
 */
VaultResult vault_owner(Vault *v, const Principal *p, uint32_t id, const char *subject);

/** @brief Change the text flag of a retained file.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] id Persistent file ID.
 * @param[in] ascii One for text or zero for binary.
 * @return VAULT_OK on success, VAULT_INVALID for a non-boolean flag, or the edit error.
 */
VaultResult vault_ascii(Vault *v, const Principal *p, uint32_t id, int ascii);

/** @brief Update board metadata under the applicable management scope.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] name Virtual board path, empty for the root.
 * @param[in] kind Metadata event selector.
 * @param[in] value Value encoded for this selector.
 * @return VAULT_OK on success. A failed live guide sequence requires closing the handle.
 */
VaultResult vault_board_metadata(Vault *v, const Principal *p, const char *name, char kind,
                                 const char *value);

/** @brief Update a retained description after checking publisher or manager access.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] id Persistent file ID.
 * @param[in] text New description.
 * @return VAULT_OK on update or an authorized unchanged value, otherwise the edit error.
 */
VaultResult vault_description(Vault *v, const Principal *p, uint32_t id, const char *text);

/** @brief Restore a hidden file after checking its payload.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] id Persistent file ID.
 * @return VAULT_OK if restored or already visible to an authorized caller. Reclaim is final.
 */
VaultResult vault_restore(Vault *v, const Principal *p, uint32_t id);

/** @brief List new visible entries in a subtree.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] cursor File ID to resume at, or zero to start.
 * @param[in] since Inclusive lower bound for the creation timestamp.
 * @param[in] category Subtree root, or NULL for all categories.
 * @param[out] out Caller array of VAULT_PAGE_ENTRIES rows.
 * @param[out] count Number of rows copied. Zero on failure.
 * @param[out] next Continuation even for an empty page, or zero on exhaustion or error.
 * @return VAULT_OK for a valid page, otherwise an access, input or index error.
 */
VaultResult vault_news_in(Vault *v, const Principal *p, uint32_t cursor, uint64_t since,
                          const char *category, VaultEntry out[VAULT_PAGE_ENTRIES], size_t *count,
                          uint32_t *next);

/** @brief List new visible entries across all categories.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] cursor File ID to resume at, or zero to start.
 * @param[in] since Inclusive lower bound for the creation timestamp.
 * @param[out] out Caller array of VAULT_PAGE_ENTRIES rows.
 * @param[out] count Number of rows copied. Zero on failure.
 * @param[out] next Continuation even for an empty page, or zero on exhaustion or error.
 * @return VAULT_OK for a valid page, otherwise an access, input or index error.
 */
VaultResult vault_news(Vault *v, const Principal *p, uint32_t cursor, uint64_t since,
                       VaultEntry out[VAULT_PAGE_ENTRIES], size_t *count, uint32_t *next);

/** @brief Check an upload destination without reserving it.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] category Virtual destination path, empty for the root.
 * @return VAULT_OK for an eligible reader with upload capability. Recheck at use.
 */
VaultResult vault_board_check(Vault *v, const Principal *p, const char *category);

/** @brief Read log retention by indexed category, including hidden files.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] file File ID for internal retention processing.
 * @param[out] board One-based board number, or zero if missing.
 * @param[out] keep Retention setting, or zero if no board matches.
 * @return One if the index was consulted, zero if unavailable. Outputs are set only on success.
 */
int vault_log_policy(Vault *v, uint32_t file, unsigned *board, unsigned *keep);

/** @brief Read a visible board or the implicit root before configuration.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] name Virtual board path, empty for the root.
 * @param[out] out Board detail copy on success.
 * @return VAULT_OK on success. Visibility can limit disclosure of missing names.
 */
VaultResult vault_board_get(Vault *v, const Principal *p, const char *name, VaultBoard *out);

/** @brief Create or update a managed board policy.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] name Virtual board path, empty for the root.
 * @param[in] read Read ACL expression.
 * @param[in] upload Upload ACL expression.
 * @return VAULT_OK on update or authorized repeat, otherwise a policy or index error.
 */
VaultResult vault_board_set(Vault *v, const Principal *p, const char *name, const char *read,
                            const char *upload);

/** @brief List visible board summaries and current upload eligibility.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] cursor Sorted board position to resume at, or zero to start.
 * @param[out] out Caller array of VAULT_PAGE_ENTRIES rows.
 * @param[out] count Number of rows copied. Zero on failure.
 * @param[out] next Continuation even for an empty page, or zero on exhaustion or error.
 * @return VAULT_OK for a valid page, otherwise an access, input or index error.
 */
VaultResult vault_boards(Vault *v, const Principal *p, uint32_t cursor,
                         VaultBoard out[VAULT_PAGE_ENTRIES], size_t *count, uint32_t *next);

/** @brief Reserve an upload in a virtual category.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] size Expected byte count.
 * @param[in] hash Expected 32-byte SHA-256 digest.
 * @param[in] name Display filename, never a filesystem path.
 * @param[in] description Initial file description.
 * @param[in] category Virtual destination path, empty for the root.
 * @param[out] id New ID on success. Unchanged above the site size limit, zero on other errors.
 * @return VAULT_OK after reservation. Verify durable state before retrying an uncertain write.
 */
VaultResult vault_upload_start_in(Vault *v, const Principal *p, uint32_t size,
                                  const unsigned char hash[32], const char *name,
                                  const char *description, const char *category, uint32_t *id);

/** @brief Reserve an upload in the root.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] size Expected byte count.
 * @param[in] hash Expected 32-byte SHA-256 digest.
 * @param[in] name Display filename, never a filesystem path.
 * @param[in] description Initial file description.
 * @param[out] id New ID on success. Unchanged above the site size limit, zero on other errors.
 * @return VAULT_OK after reservation. Verify durable state before retrying an uncertain write.
 */
VaultResult vault_upload_start(Vault *v, const Principal *p, uint32_t size,
                               const unsigned char hash[32], const char *name,
                               const char *description, uint32_t *id);

/** @brief Record deletion before discarding the payload.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] id Persistent file ID.
 * @return VAULT_OK after cleanup. Authorized retries can finish removal without a second event.
 */
VaultResult vault_reclaim(Vault *v, const Principal *p, uint32_t id);

/** @brief Hide a file without discarding the payload.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] id Persistent file ID.
 * @return VAULT_OK on hide or authorized repeat, otherwise the change error.
 */
VaultResult vault_hide(Vault *v, const Principal *p, uint32_t id);

/** @brief Search visible files by field.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] cursor File ID to resume at, or zero to start.
 * @param[in] query Required UTF-8 query, at most 80 bytes. Wildcards can select filenames.
 * @param[in] category NULL for all, otherwise a subtree or a literal name before board setup.
 * @param[in] field Name, description or all supported fields.
 * @param[out] out Caller array of VAULT_PAGE_ENTRIES rows.
 * @param[out] count Number of rows copied. Zero on failure.
 * @param[out] next Continuation even for an empty page, or zero on exhaustion or error.
 * @return VAULT_OK for a valid page, otherwise an access, input or index error.
 */
VaultResult vault_search_field(Vault *v, const Principal *p, uint32_t cursor, const char *query,
                               const char *category, VaultSearchField field,
                               VaultEntry out[VAULT_PAGE_ENTRIES], size_t *count, uint32_t *next);

/** @brief Search visible files across the supported fields.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] cursor File ID to resume at, or zero to start.
 * @param[in] query Required UTF-8 query, at most 80 bytes. Wildcards can select filenames.
 * @param[in] category NULL for all, otherwise a subtree or a literal name before board setup.
 * @param[out] out Caller array of VAULT_PAGE_ENTRIES rows.
 * @param[out] count Number of rows copied. Zero on failure.
 * @param[out] next Continuation even for an empty page, or zero on exhaustion or error.
 * @return VAULT_OK for a valid page, otherwise an access, input or index error.
 */
VaultResult vault_search(Vault *v, const Principal *p, uint32_t cursor, const char *query,
                         const char *category, VaultEntry out[VAULT_PAGE_ENTRIES], size_t *count,
                         uint32_t *next);

/** @brief Move a published file between managed categories.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] id Persistent file ID.
 * @param[in] category Virtual destination path, empty for the root.
 * @return VAULT_OK on change or authorized repeat. A NULL destination is invalid.
 */
VaultResult vault_category(Vault *v, const Principal *p, uint32_t id, const char *category);

/** @brief Count visible files by category, suppressing previously encountered names.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] cursor File ID to resume at, or zero to start.
 * @param[out] out Caller array of VAULT_PAGE_ENTRIES rows.
 * @param[out] count Number of rows copied. Zero on failure.
 * @param[out] next Continuation even for an empty page, or zero on exhaustion or error.
 * @return VAULT_OK for a valid page, otherwise an access, input or index error.
 */
VaultResult vault_categories(Vault *v, const Principal *p, uint32_t cursor,
                             VaultCategory out[VAULT_PAGE_ENTRIES], size_t *count, uint32_t *next);

/** @brief Read the audit trail with global management authority.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] cursor One-based event position to resume at, or zero to start.
 * @param[out] out Caller array of VAULT_AUDIT_PAGE_ENTRIES rows.
 * @param[out] count Number of rows copied. Zero on failure.
 * @param[out] next Continuation even for an empty page, or zero on exhaustion or error.
 * @return VAULT_OK for a valid page, otherwise an access, input or index error.
 */
VaultResult vault_audit(Vault *v, const Principal *p, uint32_t cursor,
                        VaultEvent out[VAULT_AUDIT_PAGE_ENTRIES], size_t *count, uint32_t *next);

/** @brief Inspect an upload as the owner or a global manager.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] id Upload reservation ID.
 * @param[out] out Status copy. Ignore partial fields if measuring the active payload fails.
 * @return VAULT_OK when state and progress are available, otherwise a lookup or storage error.
 */
VaultResult vault_upload_status(Vault *v, const Principal *p, uint32_t id, VaultUpload *out);

/** @brief Write sequentially as the owner, allowing identical overlap on retry.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] id Upload reservation ID.
 * @param[in] offset Starting byte offset without a gap.
 * @param[in] bytes Borrowed input through this call.
 * @param[in] count Input length from one through VAULT_CHUNK.
 * @param[out] out Total received length on success, zero on failure.
 * @return VAULT_OK after synchronization. Recheck status after interrupted writes.
 */
VaultResult vault_upload_write(Vault *v, const Principal *p, uint32_t id, uint32_t offset,
                               const unsigned char *bytes, size_t count, uint32_t *out);

/** @brief Write sequentially as the owner, allowing identical overlap on retry.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] id Upload reservation ID.
 * @param[in] offset Starting byte offset without a gap.
 * @param[in] bytes Borrowed input through this call.
 * @param[in] count Input length from one through VAULT_BLOCK.
 * @param[out] out Total received length on success, zero on failure.
 * @return VAULT_OK after synchronization. Recheck status after interrupted writes.
 */
VaultResult vault_upload_write_block(Vault *v, const Principal *p, uint32_t id, uint32_t offset,
                                     const unsigned char *bytes, size_t count, uint32_t *out);

/** @brief Verify and publish an upload as its authorized owner.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] id Upload reservation ID.
 * @param[out] out Published entry copy on success.
 * @return VAULT_OK on publication or a permitted retry of a committed upload.
 */
VaultResult vault_upload_finish(Vault *v, const Principal *p, uint32_t id, VaultEntry *out);

/** @brief Cancel as owner or global manager after removing staged data.
 * @param[in,out] v Borrowed vault handle for this operation.
 * @param[in] p Current authenticated principal.
 * @param[in] id Upload reservation ID.
 * @return VAULT_OK on cancellation or authorized repeat. VAULT_INVALID for committed uploads.
 * Cleanup can fail before recording cancellation. Check status before retrying.
 */
VaultResult vault_upload_cancel(Vault *v, const Principal *p, uint32_t id);

/** @brief Map a vault result to a stable protocol label.
 * @param[in] r Vault result code.
 * @return Borrowed static string. Do not modify or free.
 */
const char *vault_result_name(VaultResult r);

#endif
