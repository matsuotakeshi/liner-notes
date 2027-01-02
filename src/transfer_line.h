#ifndef TRANSFER_LINE_H
#define TRANSFER_LINE_H
#include "transfer.h"
#include "vault_commands.h"
/** @file
 * @brief Synchronous line-v1 connector. Encoding belongs here, outside storage.
 */

/** @brief Bytes before encoding, leaving room for IDs and offsets in a 1024-byte line. */
#define TRANSFER_LINE_CHUNK 672

/** @brief Parse a file number for helper and mail metadata.
 * @param[in] argument Borrowed suffix after FILE and its separating space.
 * @return ID in 1..VAULT_ID_MAX or zero on invalid input. Retains strtoul
 *         whitespace and sign handling, with no trailing characters allowed.
 */
uint32_t transfer_line_file_id(const char *argument);

/** @brief Execute a command for a caller needing only the line reply.
 * @param[in] backend Synchronous backend with borrowed context.
 * @param[in] p Borrowed principal resolved for this request.
 * @param[in] line Borrowed NUL-terminated command without its line ending.
 * @param[out] out Caller-owned reply buffer, separate from the command.
 * @param[in] capacity Buffer bytes including the terminator. Zero suppresses output.
 */
void transfer_line_execute(TransferBackend backend, const Principal *p, const char *line, char *out,
                           size_t capacity);

/** @brief Parse once, dispatch a valid request and format its reply.
 * @param[in] backend Synchronous backend. Its callback must not retain request
 *                    or reply pointers beyond the call.
 * @param[in] p Borrowed principal resolved afresh for this request.
 * @param[in] line Borrowed NUL-terminated command without its line ending.
 * @param[out] out Separate caller-owned buffer. Receives a terminated prefix
 *                 when capacity is nonzero, including on backend errors.
 * @param[in] capacity Buffer bytes including the terminator. Zero suppresses output.
 * @param[out] started Optional upload ID, zero except on a successful start.
 * @return Backend result, VAULT_INVALID for a malformed command or missing
 *         callback, or VAULT_STORAGE for an oversized read reply. Truncating
 *         output does not reverse an operation or change its result.
 */
VaultResult transfer_line_result(TransferBackend backend, const Principal *p, const char *line,
                                 char *out, size_t capacity, uint32_t *started);
#endif
