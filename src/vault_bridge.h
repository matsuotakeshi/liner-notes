#ifndef VAULT_BRIDGE_H
#define VAULT_BRIDGE_H
#include "principal.h"
#include "board.h"
#include <stddef.h>
#include "vault_commands.h"

/** @file
 * @brief Synchronous adapter between the vault worker and vault services.
 *
 * One worker serializes access to the active vault. Pass a freshly cleared,
 * caller-owned BoardResult with structured set as requested by the client.
 * Requests and identity contexts are borrowed for the call. Each entry point
 * resolves the current principal before dispatch. The services enforce ACLs.
 * On error check feedback.failed before using any output. The text field
 * carries the legacy error line, not a decision for the UI to parse.
 */

/** @brief Open the vault and its receipts before serving requests.
 * @param[in] directory Borrowed storage directory.
 * @return Nonzero on success. A receipt failure closes both stores.
 */
int vault_bridge_open(const char *directory);

/** @brief Close both stores after the worker has stopped processing requests. */
void vault_bridge_close(void);

/** @brief Execute one VAULT_CMD_* operation with a file ID or listing cursor.
 * @param[in] identity Trusted provider for the current job.
 * @param[in] user Session user number.
 * @param[in] epoch Expected authentication generation.
 * @param[in] operation Worker command from vault_commands.h.
 * @param[in] id File number or cursor, depending on the command.
 * @param[in] argument NUL-terminated, non-aliasing command data.
 * @param[in,out] response Owned results, including a typed page when requested.
 * @note Failed log retention can follow a committed change. Do not retry implicitly.
 */
void vault_bridge_execute(IdentityProvider identity, uint32_t user, uint32_t epoch, int operation,
                          uint32_t id, const char *argument, BoardResult *response);

/** @brief Handle a single transfer line after rechecking user and epoch.
 * @param[in] identity Trusted provider for the current job.
 * @param[in] user Session user number.
 * @param[in] epoch Expected authentication generation.
 * @param[in] line Borrowed, NUL-terminated protocol line.
 * @param[in] protocol Protocol index. Out-of-range values use LINE.
 * @param[in,out] response Worker-owned result. A logging error after reservation
 * can leave a live upload. Preserve the reported reservation ID.
 */
void vault_bridge_transfer(IdentityProvider identity, uint32_t user, uint32_t epoch,
                           const char *line, unsigned protocol, BoardResult *response);

/** @brief Bind both stores to the same serialized worker job.
 * @param[in] guard Live authorization callback or NULL to clear it in both stores.
 * @param[in] context Borrowed callback state. Keep it alive until the worker
 * calls vault_bridge_guard(NULL, NULL) after dispatch, including failure paths.
 */
void vault_bridge_guard(int (*guard)(void *), void *context);

/** @brief Handle one binary transfer request with a freshly resolved principal.
 * @param[in] identity Trusted provider for the current job.
 * @param[in] input Borrowed request. scope is the byte count, at most VAULT_CHUNK.
 * @param[in,out] response Non-aliasing worker result. On successful reads,
 * binary_size includes the nine-byte frame header. Never use strlen on the frame.
 */
void vault_bridge_binary(IdentityProvider identity, const BoardRequest *input,
                         BoardResult *response);
#endif
