#ifndef LINER_DISPLAY_FIELDS_H
#define LINER_DISPLAY_FIELDS_H

#include "display_resources.h"

/* Internal schema shared by template validation and rendering. */
enum { DISPLAY_FIELD_COUNT = 279 };

/* Fill every entry, including absent values. The caller owns the array and
 * keeps the view and its borrowed strings alive until rendering finishes. */
void display_fields(const DisplayContext *view, DisplayValue values[DISPLAY_FIELD_COUNT]);

#endif
