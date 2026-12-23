#ifndef LINER_RUNTIME_USERLOG_H
#define LINER_RUNTIME_USERLOG_H
#include "operation.h"

/**
 * Complete one history request authorized by Activity Core on the runtime thread.
 * @param result Borrowed, non-null worker result. A structured error sets failed
 * and text without publishing a page. RAW replies update only text.
 * @param now Monotonic milliseconds shared by every row of this snapshot.
 */
void runtime_userlog_result(BoardResult *result, uint64_t now);

#endif
