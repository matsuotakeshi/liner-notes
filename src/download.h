#ifndef DOWNLOAD_H
#define DOWNLOAD_H
#include "vault.h"

/** @file
 * @brief Public vault receipts, ticket commands and line-v1 reports.
 *
 * The vault worker serializes access. Commands and reports borrow inputs
 * for one call. Supply separate output buffers and non-null result pointers.
 * No account database or private mail is accessed here.
 */

/** @brief Read a cumulative total including receipts removed by retention.
 * @param[in] id File number already authorized by the caller.
 * @return Recorded count or zero for an untracked file.
 */
uint64_t downloads_count(uint32_t id);

/** @brief Drop live tickets and reopen the receipt journal.
 * @param[in] directory Borrowed, NUL-terminated vault directory.
 * @return Nonzero after complete replay. Failure leaves no loaded receipts.
 */
int downloads_open(const char *directory);

/** @brief Close the receipt journal and clear live tickets and cached totals. */
void downloads_close(void);

/** @brief Enforce per-board retention while preserving cumulative counts.
 * @param[in] v Borrowed vault for policy lookups.
 * @return Nonzero on success, including no changes. Zero on an unavailable
 * journal or a policy, allocation or storage failure. A prior append stands.
 */
int downloads_prune(Vault *v);

/** @brief Set the worker's authorization check for live ticket completion.
 * @param[in] guard Callback returning nonzero to allow recording, or NULL to clear.
 * @param[in] context Borrowed until replaced or cleared. Unregister the callback
 * before releasing this context, independently of journal open and close.
 */
void downloads_guard(int (*guard)(void *), void *context);

/** @brief Dispatch a download line without collecting typed completion data.
 * @param[in] v Worker's public vault.
 * @param[in] p Resolved identity.
 * @param[in] line NUL-terminated command without line ending.
 * @param[in] protocol Case-sensitive receipt label used for FILEOPEN.
 * @param[out] out Reply buffer, unchanged on an unhandled line.
 * @param[in] size Capacity including terminator. Zero suppresses text only.
 * @return Nonzero if handled, including errors. See downloads_command_result().
 */
int downloads_command(Vault *v, const Principal *p, const char *line, const char *protocol,
                      char *out, size_t size);

/** @brief Format a report without collecting the typed cursor.
 * @param[in] v Worker's public vault.
 * @param[in] p Resolved identity.
 * @param[in] history Nonzero for receipt history, zero for counts.
 * @param[in] file File number or zero for all files.
 * @param[in] cursor Query position as in downloads_report_page().
 * @param[out] out Page, diagnostic or empty string if the page did not fit.
 * @param[in] size Capacity including terminator. Zero leaves out untouched.
 */
void downloads_report(Vault *v, const Principal *p, int history, uint32_t file, uint32_t cursor,
                      char *out, size_t size);

/** @brief Publish a continuation only with a complete RAW page.
 * @param[in] v Worker's public vault for visibility checks on counts.
 * @param[in] p Resolved identity. History requires CAP_VAULT_MANAGE.
 * @param[in] history Nonzero for receipt history, zero for counts.
 * @param[in] file File number or zero for all files.
 * @param[in] cursor Zero to start or the preceding continuation for this query.
 * @param[out] out Complete page, possibly truncated Core diagnostic, or empty
 * string if a successful page did not fit.
 * @param[in] size Capacity including terminator. Zero leaves out untouched.
 * @param[out] next Continuation, zero on failure or at the end.
 * @return One for a complete page, zero on Core error or insufficient space.
 */
int downloads_report_page(Vault *v, const Principal *p, int history, uint32_t file, uint32_t cursor,
                          char *out, size_t size, uint32_t *next);

/** @brief Dispatch a ticket command and report completion independently of text length.
 * @param[in] v Worker's public vault.
 * @param[in] p Resolved identity checked before argument parsing.
 * @param[in] line NUL-terminated command without line ending.
 * @param[in] protocol Case-sensitive receipt label used for FILEOPEN.
 * @param[out] out Terminated reply prefix if handled and size permits, otherwise unchanged.
 * @param[in] size Capacity including terminator. Truncation never cancels an operation.
 * @param[out] failed Nonzero only for a handled command that failed.
 * @param[out] downloaded_file File ID for successful FILEDONE, including replay, else zero.
 * @return One for a recognized verb with a space separator, zero otherwise.
 * @note A receipt can already be durable when retention fails. Keep the same ticket on retry.
 */
int downloads_command_result(Vault *v, const Principal *p, const char *line, const char *protocol,
                             char *out, size_t size, int *failed, uint32_t *downloaded_file);
#endif
