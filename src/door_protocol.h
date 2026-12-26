#ifndef LINER_DOOR_PROTOCOL_H
#define LINER_DOOR_PROTOCOL_H
#include "door_core.h"
/* Legacy RAW/menu/Web connector protocol. Returns 0 and an empty result if
 * output does not fit; never emit an incomplete success frame. */
int door_protocol_list(const DoorListing *, char *, size_t);

/** Return a static RAW error line. Only slot exhaustion has a distinct reply. */
const char *door_protocol_launch_error(DoorRequestError error);

/* Start with *matched = 0. Return -1 for a mismatch, 0 for an incomplete
 * AREA selector prefix, or 1 for a complete prefix. */
int door_protocol_area_selector(const unsigned char *, size_t, size_t *matched);
#endif
