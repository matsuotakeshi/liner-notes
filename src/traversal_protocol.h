#ifndef TRAVERSAL_PROTOCOL_H
#define TRAVERSAL_PROTOCOL_H
#include "traversal_core.h"
/** @file
 * @brief Parse CHECK arguments and trusted worker markers without checking permissions.
 */
/**
 * @brief Apply an exact CHECKMODE value to this traversal.
 * @param check Session-owned traversal. Only the automatic flag may change.
 * @param mode Borrowed uppercase mode token without surrounding spaces.
 * @return One for AUTO or MANUAL, zero without changes for any other value.
 */
int check_traversal_mode(CheckTraversal *check, const char *mode);
/**
 * @brief Select the checkpoint key without opening or committing a window.
 * @param[in,out] c Session-owned destination. Even invalid input resets key, scope and board.
 * @param kind Borrowed CHECK argument. Only the command words are uppercase.
 * @param board Current board for HERE and SUBTREE.
 * @return Zero-based service number or CHECK_TARGET_INVALID.
 */
unsigned check_traversal_select(CheckTraversal *c, const char *kind, uint32_t board);

/**
 * @brief Apply a legacy END NEXT marker from a trusted response.
 * @param[in,out] c Session window. A missing marker leaves the window unfinished.
 * @param[in] text Borrowed NUL-terminated worker text. The first marker is used.
 *     A marker without a readable number behaves like a zero cursor.
 *
 * This compatibility decoder does not validate external input. Current session
 * handlers pass structured page metadata directly to the traversal core.
 */
void check_traversal_response(CheckTraversal *c, const char *text);
#endif
