#ifndef LINER_LINK_ADAPTER_H
#define LINER_LINK_ADAPTER_H

/** @file
 * @brief Local shared-board connector request and reply adapter.
 */
#include "operation.h"

/** Translate a borrowed request on the serialized board worker. The caller
 * supplies an initialized result. Core checks the actor and event. Scan scratch
 * is cleared before return and failed replies retain no partial page. */
void board_link_execute(const BoardRequest *q, BoardResult *r);

#endif
