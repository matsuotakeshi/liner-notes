#include "group_epoch_internal.h"
#include "members.h"
#include "moderation.h"

uint32_t group_epoch_next(const GroupEpochChange *change, uint32_t previous) {
    while (previous < change->through) {
        previous++;
        if (change->scope == GROUP_EPOCH_ALL || members_name(previous)) {
            return previous;
        }
    }
    return 0;
}

GroupEpochChange group_epoch_advance(GroupEpochScope scope, uint32_t through, uint32_t actor) {
    GroupEpochChange change = {.through = through, .scope = scope};
    for (uint32_t user = group_epoch_next(&change, 0); user;
         user = group_epoch_next(&change, user)) {
        moderation_credentials_changed(user);
    }
    change.actor_epoch = moderation_epoch(actor);
    return change;
}
