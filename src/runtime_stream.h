#ifndef LINER_RUNTIME_STREAM_H
#define LINER_RUNTIME_STREAM_H

/** @file
 * @brief Terminal size changes and binary exchange with a Door or transfer helper.
 */
#include "runtime_peers.h"

/** Destination whose available space limits input decoding. */
typedef enum { RUNTIME_STREAM_TRANSFER, RUNTIME_STREAM_DOOR } RuntimeStreamTarget;
/** Next action for the event loop after processing binary input. */
typedef enum {
    RUNTIME_STREAM_CONTINUE,
    RUNTIME_STREAM_RETURN_TO_BBS,
    RUNTIME_STREAM_DISCONNECT
} RuntimeStreamResult;

/**
 * @brief Apply session policy before resizing a Door from SSH or Telnet.
 * @param[in,out] session Session that normalizes and records the dimensions.
 * @param[in,out] door Live Door to resize, or NULL. A missing PTY is left to the pump.
 * @param[in] columns Reported terminal width in cells.
 * @param[in] rows Reported terminal height in lines.
 */
void runtime_stream_dimensions(Session *session, Door *door, unsigned columns, unsigned rows);

/**
 * @brief Apply a changed Telnet window, preserving preferences when unchanged.
 * @param[in,out] connection Connection after input decoding.
 * @param[in,out] door Live Door to resize, or NULL when returning to the BBS.
 * @param[in] before Raw terminal dimensions captured before processing input.
 */
void runtime_stream_naws(Connection *connection, Door *door, TerminalWindow before);

/**
 * @brief Drop queued input and any partial line without altering output or negotiation.
 * @param[in,out] connection Connection whose input and decoder state are cleared.
 */
void runtime_stream_discard_typeahead(Connection *connection);

/**
 * @brief Enter binary mode only for a live session.
 * @param[in,out] connection Connection with an initialized terminal.
 * @return Zero for a session that is not live. Success does not imply destination space.
 */
int runtime_stream_prepare(Connection *connection);

/**
 * @brief Pass binary pump output to the terminal without character conversion.
 * @param[in,out] context Connection borrowed for this callback.
 * @param[in] bytes Borrowed output from the Door or transfer helper.
 * @param[in] size Number of bytes to write.
 * @return Nonzero on success, zero if the terminal is not ready or the write fails.
 */
int runtime_stream_write(void *context, const unsigned char *bytes, size_t size);

/**
 * @brief Decode input only while permitted and the selected destination has space.
 * @param[in,out] connection Binary connection with a live destination.
 * @param[in] target Select the Door or transfer helper for this pass.
 * @param[in] now Monotonic milliseconds for activity on decoded Door input.
 * @param[in] allow_input Zero leaves queued bytes untouched.
 * @return CONTINUE retains the unconsumed suffix. RETURN_TO_BBS asks the caller
 *     to finish the Door after Ctrl-] or a rejected byte. On DISCONNECT teardown
 *     owns the entire buffer and the caller must not replay it.
 */
RuntimeStreamResult runtime_stream_forward(Connection *connection, RuntimeStreamTarget target,
                                           uint64_t now, int allow_input);

#endif
