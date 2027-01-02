/**
 * @file doors.h
 * @brief Startup configuration and session-loop ownership of running Doors.
 */
#ifndef LINER_DOORS_H
#define LINER_DOORS_H
#include <stdint.h>
#include <stddef.h>
#include "door_core.h"

/** @brief Opaque launch handle owned by one session until door_stop(). */
typedef struct Door Door;

/** @brief Require the isolation service for ordinary launches, without local fallback.
 * @param[in] path Borrowed absolute socket name distinct from the AREA-PC88 socket.
 * @return Nonzero after copying the name, zero for invalid input or unsupported builds.
 */
int doors_isolation_config(const char *path);

/** @brief Configure the dedicated FreeBSD AREA-PC88 route.
 * @param[in] path Borrowed absolute socket name distinct from the ordinary service.
 * @return Nonzero after copying the name, zero for invalid input or unsupported builds.
 */
int doors_areapc88_config(const char *path);

/** @brief Replace the startup catalog, clearing it on failure.
 * @param[in] path Borrowed configuration path, or NULL to clear the catalog.
 * @return Nonzero on success. Windows accepts only NULL.
 */
int doors_config(const char *path);

/** @brief Copy visible entries in registration order without reserving a slot.
 * @param[in] level Current member level.
 * @param[out] listing Caller-owned snapshot, empty on Windows.
 */
void doors_listing(unsigned level, DoorListing *listing);

/** @brief Check the catalog entry and start it on its configured route.
 * @param[in] id Registered game number.
 * @param[in] level Current member level.
 * @param[in] user Authenticated member number.
 * @param[in] name Borrowed session login name.
 * @param[in] columns Effective terminal width.
 * @param[in] rows Effective terminal height.
 * @param[in] now Session clock in milliseconds for the launch deadline.
 * @param[in] session BBS connection identifier for the isolation service.
 * @param[in] epoch Current member generation for the isolation service.
 * @param[in] terminal_select Request automatic terminal selection for AREA-PC88.
 * @param[out] error Required failure reason, meaningful only on NULL return.
 * @return Owned handle to stop once, or NULL on refusal or failure, including Windows.
 */
Door *door_start(unsigned id, unsigned level, uint32_t user, const char *name, unsigned columns,
                 unsigned rows, uint64_t now, unsigned long session, uint32_t epoch,
                 int terminal_select, DoorRequestError *error);

/** @brief Queue one byte, consuming LF or NUL following CR without queuing it.
 * @param[in,out] d Live session handle.
 * @param[in] c Input byte.
 * @return Nonzero if consumed, zero if unavailable or the queue is full.
 */
int door_input(Door *d, unsigned char c);

/** @brief Check input capacity before reading from the session.
 * @param[in] d Live session handle.
 * @return Nonzero if a byte can be queued.
 */
int door_room(Door *d);

/** @brief Advance PTY input and output without transferring handle ownership.
 * @param[in,out] d Live session handle. Call door_stop() after a terminal result.
 * @param[in] write_bytes Consumer returning nonzero on success. Bytes are borrowed for the call.
 * @param[in] context Caller context passed to the consumer.
 * @param[in] now Current time in milliseconds on the launch clock.
 * @return Zero to continue, one on completion, negative on timeout or failure.
 */
int door_pump(Door *d, int (*write_bytes)(void *, const unsigned char *, size_t), void *context,
              uint64_t now);

/** @brief Apply the effective session size to a running PTY.
 * @param[in,out] d Borrowed handle, NULL fails.
 * @param[in] columns Effective terminal width.
 * @param[in] rows Effective terminal height.
 * @return Nonzero if applied or unchanged, zero on invalid size or PTY failure.
 */
int door_resize(Door *d, unsigned columns, unsigned rows);

/** @brief Relinquish the handle and start cleanup, which can finish in doors_reap().
 * @param[in] d Owned handle, invalid after this call. NULL is harmless.
 */
void door_stop(Door *d);

/** @brief Poll deferred cleanup and release finished launches from the session loop. */
void doors_reap(void);

/** @brief Inspect the deferred launch cleanup list.
 * @return Nonzero while stopped handles await cleanup.
 */
int doors_pending(void);
#endif
