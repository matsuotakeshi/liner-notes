#ifndef TRAVERSAL_PROTOCOL_H
#define TRAVERSAL_PROTOCOL_H
#include "traversal_core.h"
/* Existing CHECK argument and trusted worker marker grammar only; no ACL. */
/**
 * @brief Apply an exact CHECKMODE value to this traversal.
 * @param check Session-owned traversal. Only the automatic flag may change.
 * @param mode Borrowed uppercase mode token without surrounding spaces.
 * @return One for AUTO or MANUAL, zero without changes for any other value.
 */
int check_traversal_mode(CheckTraversal *check, const char *mode);
unsigned check_traversal_select(CheckTraversal *, const char *kind, uint32_t board);
void check_traversal_response(CheckTraversal *, const char *text);
#endif
