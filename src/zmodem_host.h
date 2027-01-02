#ifndef ZMODEM_HOST_H
#define ZMODEM_HOST_H

/** @file
 * @brief Event-loop interface to the transfer helper's byte and control channels.
 *
 * Pass a live host unless a function explicitly accepts NULL. Stop every
 * started host once and keep reaping retired children. Times use the same
 * monotonic millisecond clock. Windows reports no helper support.
 */
#include <stddef.h>
#include <stdint.h>
#include "transfer_mode.h"

/** Maximum personal snapshot length in bytes, excluding any terminator. */
enum { ZHOST_PERSONAL_MAX = 10240 };
typedef struct ZHost ZHost; /**< Opaque, single-owner helper state. */

/** @brief Check for occupied transfer slots, including children awaiting reap.
 * @return Nonzero while any slot is occupied.
 */
int zhost_pending(void);

/** @brief Select a control descriptor for a read wakeup. Only the pump performs I/O.
 * @param h Borrowed host or NULL. Query again after each state change.
 * @return Borrowed descriptor or -1 when no control wakeup is needed.
 */
int zhost_control_fd(const ZHost *h);

/** @brief Check whether the configured absolute path passes the executable access test.
 * @param helper Borrowed path or NULL.
 * @return Nonzero if eligible for a launch attempt. Execution can still fail.
 */
int zhost_supported(const char *helper);

/** @brief Reserve a slot and start a helper with a separate control channel.
 * @param helper Absolute path to the configured executable.
 * @param receive TransferMode value for the requested operation.
 * @param id Operation identifier or personal transfer generation.
 * @param user Authenticated username borrowed for launch.
 * @param text Mode-specific argument borrowed for launch.
 * @param port Service port passed to the helper.
 * @param now Current time in milliseconds.
 * @param protocol Transfer protocol selector, zero for the default.
 * @return Owned host or NULL on setup failure. Child execution errors can
 * arrive later through zhost_pump. Retired children may still require reaping.
 */
ZHost *zhost_start(const char *helper, int receive, unsigned id, const char *user, const char *text,
                   unsigned port, uint64_t now, unsigned protocol);

/** @brief Check the input buffer before consuming another terminal byte.
 * @param h Borrowed host.
 * @return Nonzero when at least one byte fits.
 */
int zhost_room(ZHost *h);

/** @brief Queue one byte for the helper.
 * @param h Borrowed host.
 * @param byte Raw terminal input, including binary data.
 * @return One when copied, zero when full without consuming the byte.
 */
int zhost_input(ZHost *h, unsigned char byte);

/** @brief Advance the helper, processing wire and control traffic separately.
 * @param h Borrowed host. Stop pumping on a nonzero result.
 * @param write_bytes Synchronous sink. Consume or copy the borrowed span
 * before returning nonzero. Zero aborts the transfer.
 * @param context Opaque sink argument borrowed only during this call.
 * @param now Current time in milliseconds for the inactivity watchdog.
 * @return Zero to continue, one on helper success, or -1 on failure.
 * The caller retains the host for receipt capture and any payload delivery.
 */
int zhost_pump(ZHost *h, int (*write_bytes)(void *, const unsigned char *, size_t), void *context,
               uint64_t now);

/** @brief Inspect the pending control line without consuming it.
 * @param h Borrowed host.
 * @return NULL or a borrowed line to copy before submission or stopping.
 */
const char *zhost_request(ZHost *h);

/** @brief Mark the outstanding request queued. Leave it pending if the worker is busy.
 * @param h Borrowed host with a request just accepted by the worker queue.
 */
void zhost_submitted(ZHost *h);

/** @brief Queue a reply after the caller checks the transfer generation.
 * @param h Borrowed host awaiting an answer.
 * @param text NUL-terminated reply copied on acceptance.
 * @return Nonzero on acceptance, zero on a state conflict or oversized reply.
 */
int zhost_answer(ZHost *h, const char *text);

/** Metadata only. The pump result determines helper success. */
typedef struct {
    uint64_t size; /**< Reported byte count. */
    unsigned id;   /**< Reported identifier, zero for a personal receipt. */
    int recovery;  /**< Transfer recovery reason, zero if none was recorded. */
} ZHostReceipt;

/** @brief Take a snapshot before stopping the helper.
 * @param host Borrowed host or NULL after a failed launch.
 * @return Independent metadata by value, all zero for NULL.
 */
ZHostReceipt zhost_receipt(const ZHost *host);

/** @brief Supply a personal binary send snapshot once.
 * @param h Borrowed send host or NULL.
 * @param data Non-NULL source copied on success, including embedded zeros.
 * @param size Byte count up to ZHOST_PERSONAL_MAX.
 * @return Nonzero on acceptance, zero without replacing any previous snapshot.
 */
int zhost_personal_source(ZHost *h, const char *data, size_t size);

/** @brief Borrow a successfully received personal file before stopping the helper.
 * @param h Borrowed host.
 * @param size Required output for the buffered length. Use only with a non-NULL result.
 * @return Binary-safe span valid until zhost_stop, or NULL without a successful receive.
 */
const char *zhost_personal_payload(ZHost *h, size_t *size);

/** @brief Consume the latest progress report after wire output drains.
 * @param h Borrowed host or NULL.
 * @param bytes Required completed byte count output, written only on success.
 * @param total Required total byte count output, written only on success.
 * @return Nonzero for a fresh report, zero if absent or deferred.
 */
int zhost_progress(ZHost *h, uint64_t *bytes, uint64_t *total);

/** @brief Release channels and buffers and retire any child still awaiting reap.
 * @param h Owned host consumed here, or NULL. All borrowed spans expire.
 */
void zhost_stop(ZHost *h);

/** @brief Poll retired children without blocking and release reaped slots.
 * @param now Current time in milliseconds. Also sets the retirement clock.
 */
void zhost_reap(uint64_t now);
#endif
