#ifndef AUTHENTICATION_REPOSITORY_H
#define AUTHENTICATION_REPOSITORY_H
#include <stdint.h>

/**
 * @file
 * @brief Read-only board worker support for the authentication snapshot.
 */

/**
 * @brief Count unread entries using the worker's current visibility and grant context.
 * This scan does not mark articles as read or authorize subsequent UI operations.
 * @param[in] user Member ID established by the authentication worker.
 * @param[out] articles Required destination for the number of available unread articles.
 * @param[out] boards Separate required destination for the number of distinct boards
 *             containing those articles.
 */
void authentication_repository_unread(uint32_t user, uint32_t *articles, uint32_t *boards);
#endif
