#include "member_display_name.h"
#include "members.h"
#include "profile_store.h"
#include <stdio.h>

MemberDisplayName member_display_name(uint32_t user) {
    MemberDisplayName name = {0};
    snprintf(name.login, sizeof(name.login), "%s", members_name(user));
    const char *handle = profile_value(user, 0);
    int size = snprintf(name.handle, sizeof(name.handle), "%s", *handle ? handle : name.login);
    name.truncated = size < 0 || (size_t)size >= sizeof(name.handle);
    return name;
}
