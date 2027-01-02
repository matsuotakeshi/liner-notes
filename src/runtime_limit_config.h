#ifndef LINER_RUNTIME_LIMIT_CONFIG_H
#define LINER_RUNTIME_LIMIT_CONFIG_H

/** @file
 * @brief Startup-only configuration for the read-only runtime quota accessors.
 */

/** @brief Apply a quota file to the process environment in input order.
 * @param[in] path Borrowed text file path, only needed during the call.
 * @return Nonzero after successful parsing, publication and close. Zero on
 *         invalid, duplicate or out-of-range entries, I/O or environment errors.
 * @warning Earlier settings remain in effect on failure. Abort startup.
 *          Never call once worker threads or sessions have started.
 */
int ln_limits_load(const char *path);

#endif
