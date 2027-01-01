#ifndef LINER_DOOR_CONFIG_H
#define LINER_DOOR_CONFIG_H
#include "door_core.h"
#include <stdio.h>

/**
 * @file
 * @brief Load the station Door catalog at startup with exclusive access.
 * Never reload concurrently with catalog consumers.
 */

/**
 * @brief Parse configuration text starting at the stream's current position.
 * @param[out] catalog Replaced from scratch, empty on failure.
 * @param[in,out] file Borrowed input stream. The caller retains responsibility for closing it.
 * @param[in] check Platform validator for each candidate game.
 * @param[in,out] context Opaque callback context, possibly NULL.
 * @retval 1 The stream was accepted, including a final line without a newline.
 * @retval 0 Missing stream, read error, overlong line or rejected entry.
 */
int door_config_read(DoorCatalog *catalog, FILE *file, DoorPathCheck check, void *context);

/**
 * @brief Open, read and close the configured file if one was specified.
 * @param[out] catalog Replaced from scratch, empty if disabled or on failure.
 * @param[in] path Station configuration path, or NULL to disable all games.
 * @param[in] check Platform validator for each candidate game.
 * @param[in,out] context Opaque callback context, possibly NULL.
 * @retval 1 Configuration accepted or disabled by a NULL path.
 * @retval 0 Could not open the file or load the complete catalog.
 */
int door_config_load(DoorCatalog *catalog, const char *path, DoorPathCheck check, void *context);
#endif
