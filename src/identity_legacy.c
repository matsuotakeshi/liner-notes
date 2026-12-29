#include "identity_legacy.h"
#include "members.h"
#include "moderation.h"
#include <stdio.h>
#include <string.h>
static int resolve(void *context, uint32_t user, uint32_t epoch, Principal *out) {
    (void)context;
    memset(out, 0, sizeof(*out));
    if (members_broken() || moderation_broken() || !members_name(user) ||
        moderation_session_revoked(user, epoch)) {
        return 0;
    }
    snprintf(out->subject, sizeof(out->subject), "legacy-member:%u", user);
    out->capabilities = CAP_VAULT_READ | CAP_VAULT_UPLOAD;
    MemberAccess access = members_access(user);
    out->level = (unsigned)access.level;
    out->groups = access.groups[0];
    memcpy(out->group_high, access.groups + 1, sizeof(out->group_high));
    if (moderation_admin(user)) {
        out->capabilities |= CAP_VAULT_MANAGE;
    }
    return 1;
}
IdentityProvider identity_legacy_provider(void) {
    IdentityProvider p = {NULL, resolve};
    return p;
}
