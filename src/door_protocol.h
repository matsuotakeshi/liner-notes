#ifndef LINER_DOOR_PROTOCOL_H
#define LINER_DOOR_PROTOCOL_H
#include "door_core.h"

/**
 * @file
 * @brief Legacy RAW, menu and Web connector replies and AREA terminal selection.
 */

/**
 * @brief Serialize an already filtered listing as one complete GAMES frame.
 * @param[in] listing Snapshot with NUL-terminated titles from Door Core.
 * @param[out] out Output buffer. On failure a writable buffer of nonzero size
 *                 holds an empty string, never a partial success response.
 * @param[in] size Buffer capacity in bytes including the terminating NUL.
 * @retval 1 The complete frame fits, including the final END GAMES line.
 * @retval 0 Invalid count, absent buffer, insufficient capacity or formatting error.
 */
int door_protocol_list(const DoorListing *listing, char *out, size_t size);

/**
 * @brief Map internal launch errors to public RAW replies.
 * @param[in] error Launch outcome. Only slot exhaustion has a distinct reply.
 * @return Borrowed static CRLF-terminated error line.
 */
const char *door_protocol_launch_error(DoorRequestError error);

/**
 * @brief Compare the start of the Door output with the AREA selector prefix.
 * Text following the prefix in the same read is outside the comparison.
 * @param[in] bytes Current output fragment.
 * @param[in] length Number of readable bytes.
 * @param[in,out] matched Start at zero and reuse the count only after an incomplete match.
 * @retval -1 Mismatch. Stop checking this stream. The count is unchanged.
 * @retval 0 Incomplete match. Supply the next fragment with the updated count.
 * @retval 1 Complete match. Stop checking this stream.
 */
int door_protocol_area_selector(const unsigned char *bytes, size_t length, size_t *matched);
#endif
