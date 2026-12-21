#define _POSIX_C_SOURCE 200809L
#include "storage_health.h"
#include "board_store.h"
#include "board_policy.h"
#include "board_policy_repository.h"
#include "extras.h"
#include "profile_store.h"
#include "members.h"

StorageHealth storage_health(void) {
    if (!board_settings_healthy() || policy_broken() || board_policy_repository_broken()) {
        return STORAGE_BOARD_FAILURE;
    }
    if (extras_broken() || profile_store_broken()) {
        return STORAGE_EXTRAS_FAILURE;
    }
    if (members_broken()) {
        return STORAGE_MEMBER_FAILURE;
    }
    return STORAGE_READY;
}
