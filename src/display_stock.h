#ifndef LINER_DISPLAY_STOCK_H
#define LINER_DISPLAY_STOCK_H

#include "display_resources.h"

typedef enum { DISPLAY_STOCK_SKIP, DISPLAY_STOCK_DIRECT, DISPLAY_STOCK_SHARED } DisplayStock;

/** Copy borrowed names in stock loading order. Insufficient capacity leaves names untouched. */
size_t display_stock_uis(const char **names, size_t capacity);

/** Select stock files for a catalog scope. Shared files fill missing UI slots only. */
DisplayStock display_stock(const char *ui, int common, DisplayScreen screen);

/** Panel templates use stricter validation and a separate rendering path. */
int display_panel_definition(DisplayScreen screen);
#endif
