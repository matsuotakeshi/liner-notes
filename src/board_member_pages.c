#include "board_member_pages.h"
#include "board_request.h"
#include "member_fields.h"
#include <stdio.h>
#include <string.h>

typedef enum { PROFILE_FIELDS_NORMAL, MATCH_FIELDS, APPLICATION_FIELDS } ProfileFormat;

/* Keep all original seven fields on direct lookup. A single search match
 * includes only populated fields. Review includes every field, even if empty. */
static size_t profile_fields(BoardResult *r, const MemberProfile *profile, ProfileFormat format) {
    const char *heading = format == APPLICATION_FIELDS ? "APPLICATION" : "PROFILE";
    size_t used = (size_t)snprintf(r->text, sizeof(r->text), "%s %u %s\r\n", heading, profile->user,
                                   profile->name);
    int block = format == PROFILE_FIELDS_NORMAL && strchr(profile->bio, '\n');
    for (unsigned field = 0; field < PROFILE_FIELDS; field++) {
        const char *value = member_profile_value(profile, field);
        if (!*value &&
            (format == MATCH_FIELDS || (format == PROFILE_FIELDS_NORMAL && field >= 7))) {
            continue;
        }
        if (block && field == 1) {
            value = "";
        }
        used += (size_t)snprintf(r->text + used, sizeof(r->text) - used, "%s %s\r\n",
                                 profile_key(field), value);
    }
    if (block) {
        used += (size_t)snprintf(r->text + used, sizeof(r->text) - used, "PROFILEBODY %zu\r\n%s",
                                 strlen(profile->bio), profile->bio);
    }
    return used;
}

void board_reply_profile(BoardResult *r, const MemberProfile *profile) {
    OPERATION_PAGE(r, PROFILE, profile, *profile);
    size_t used = profile_fields(r, profile, PROFILE_FIELDS_NORMAL);
    snprintf(r->text + used, sizeof(r->text) - used, "END PROFILE\r\n");
}

void board_reply_profile_match(BoardResult *r, const MemberProfile *profile, uint32_t next) {
    OPERATION_PAGE(r, PROFILE, profile, *profile);
    size_t used = profile_fields(r, profile, MATCH_FIELDS);
    board_end_listing(r, used, next);
}

void board_reply_profiles(BoardResult *r, const MemberProfilePage *page, const char *query) {
    OPERATION_PAGE(r, PROFILES, profiles, *page);
    size_t used = (size_t)snprintf(r->text, sizeof(r->text), "PROFILES %s\r\n", query);
    for (unsigned i = 0; i < page->count; i++) {
        const MemberProfileRow *row = &page->rows[i];
        used += (size_t)snprintf(r->text + used, sizeof(r->text) - used, "%u %s %s\r\n", row->user,
                                 row->name, row->handle);
    }
    board_end_listing(r, used, page->next);
}

void board_reply_application(BoardResult *r, const MemberApplication *data) {
    OPERATION_PAGE(r, APPLICATION, application, *data);
    size_t n = profile_fields(r, &data->profile, APPLICATION_FIELDS);
    const char *keys[] = {"FROMBBS", "SYSOPNOTE"};
    for (unsigned f = 0; f < 2; f++) {
        if (data->notes.present[f]) {
            n += (size_t)snprintf(r->text + n, sizeof(r->text) - n, "%s %s\r\n", keys[f],
                                  data->notes.values[f]);
        }
    }
    snprintf(r->text + n, sizeof(r->text) - n, "END APPLICATION\r\n");
}

static const char *member_state_text(MemberState state) {
    return state == MEMBER_STATE_PENDING     ? "pending"
           : state == MEMBER_STATE_SUSPENDED ? "suspended"
                                             : "active";
}

void board_reply_rights(BoardResult *r, const MemberRights *rights) {
    r->member_display = MEMBER_DISPLAY_RIGHTS;
    r->member_rights = *rights;
    char groups[401] = "";
    size_t used = 0;
    for (unsigned i = 0; i < sizeof(rights->groups); i++) {
        if (rights->groups[i]) {
            used += (size_t)snprintf(groups + used, sizeof(groups) - used, "%s%u", used ? "," : "",
                                     i + 1);
        }
    }
    snprintf(r->text, sizeof(r->text), "RIGHTS %u LEVEL %d GROUPS %s STATUS %s\r\n", rights->user,
             rights->level, *groups ? groups : "-", member_state_text(rights->state));
}

static size_t member_line(BoardResult *r, size_t used, const MemberSummary *member) {
    return (size_t)snprintf(r->text + used, sizeof(r->text) - used, "MEMBER %u %s %s\r\n",
                            member->id, member->name, member_state_text(member->state));
}

void board_reply_member(BoardResult *r, const MemberSummary *member) {
    OPERATION_PAGE(r, MEMBER_DETAIL, member, *member);
    member_line(r, 0, member);
}

void board_reply_members(BoardResult *r, const MemberPage *page) {
    OPERATION_PAGE(r, MEMBERS, members, *page);
    size_t used = (size_t)snprintf(r->text, sizeof(r->text), "MEMBERS\r\n");
    for (unsigned i = 0; i < page->count; i++) {
        used += member_line(r, used, &page->rows[i]);
    }
    board_end_listing(r, used, page->next);
}

void board_reply_applications(BoardResult *r, const MemberPage *page) {
    OPERATION_PAGE(r, MEMBERS, members, *page);
    r->member_display = MEMBER_DISPLAY_APPLICATIONS;
    size_t used = (size_t)snprintf(r->text, sizeof(r->text), "APPLICATIONS\r\n");
    for (unsigned i = 0; i < page->count; i++) {
        used += (size_t)snprintf(r->text + used, sizeof(r->text) - used, "APPLICATION %u %s\r\n",
                                 page->rows[i].id, page->rows[i].name);
    }
    board_end_listing(r, used, page->next);
}
