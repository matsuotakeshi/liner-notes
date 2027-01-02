#ifndef LINER_RUNTIME_USERLOG_H
#define LINER_RUNTIME_USERLOG_H

/** @file
 * @brief Complete authorized activity reports on the runtime thread.
 */
#include "operation.h"

/**
 * @brief Complete the userlog request authorized by Activity Core.
 * @param result Borrowed worker result with target, scope and cursor in userlog_request.
 *        On structured failure set failed and text, leaving the previous page and
 *        cursor untouched. Check failed before using the page. Statistics have no
 *        continuation. RAW replies update only text.
 * @param now Monotonic milliseconds shared by every row of this snapshot.
 */
void runtime_userlog_result(BoardResult *result, uint64_t now);

#endif
