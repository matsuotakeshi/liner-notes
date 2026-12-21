#define _POSIX_C_SOURCE 200809L
#include "board_conference.h"
#include "chat_core.h"
#include "identity_legacy.h"
#include "members.h"
#include "moderation.h"
#include "member_display_name.h"
#include <stdio.h>
#include <string.h>

/* Match the reserved login in ASCII, independently of the display name and locale. */
static int conference_guest(const char *login) {
    const char guest[] = "guest";
    if (strlen(login) != sizeof(guest) - 1) {
        return 0;
    }
    for (size_t i = 0; i < sizeof(guest) - 1; i++) {
        unsigned char ch = (unsigned char)login[i];
        if (ch >= 'A' && ch <= 'Z') {
            ch = (unsigned char)(ch + 'a' - 'A');
        }
        if (ch != (unsigned char)guest[i]) {
            return 0;
        }
    }
    return 1;
}

static ConferenceStatus conference_identity(void *unused, const ConferenceActor *actor,
                                            ConferenceIdentity *who) {
    (void)unused;
    if (!board_conference_current(actor)) {
        return CONFERENCE_EXPIRED;
    }

    IdentityProvider auth = identity_legacy_provider();
    Principal principal;
    if (!auth.resolve(auth.context, actor->user, actor->epoch, &principal) ||
        !members_active(actor->user) || members_pending(actor->user)) {
        return CONFERENCE_EXPIRED;
    }
    MemberDisplayName name = member_display_name(actor->user);
    const char *display = name.handle;
    if (name.truncated || !chat_core_text_valid(display)) {
        display = name.login;
    }
    snprintf(who->name, sizeof(who->name), "%s", display);
    who->guest = conference_guest(name.login);
    who->administrator = moderation_admin(actor->user);
    return CONFERENCE_OK;
}

void board_conference_execute(sqlite3 *db, const BoardRequest *q, BoardResult *r) {
    ConferenceActor actor = {q->session, q->slot, q->user, q->user_epoch};
    r->page.kind = OPERATION_PAGE_CONFERENCE;
    ConferenceStatus status = conference_run(db, conference_identity, NULL, &actor, &q->conference,
                                             &r->page.data.conference);
    if (status != CONFERENCE_OK) {
        r->feedback.failed = 1;
    }
}
