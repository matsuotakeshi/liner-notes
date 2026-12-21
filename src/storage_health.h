#ifndef LINER_STORAGE_HEALTH_H
#define LINER_STORAGE_HEALTH_H

/** @file
 * @brief Storage admission shared by worker requests, authentication and links.
 */

/** First unavailable group of stores, in worker admission order. */
typedef enum {
    STORAGE_READY,
    STORAGE_BOARD_FAILURE,
    STORAGE_EXTRAS_FAILURE,
    STORAGE_MEMBER_FAILURE
} StorageHealth;

/**
 * @brief Inspect the current stores on the serialized board worker.
 * @return STORAGE_READY or the first failure. Later stores are not probed.
 * @note Never cache the result across operations. No handles escape. Feature
 * switches, moderation health and authorization remain caller-specific.
 */
StorageHealth storage_health(void);

#endif
