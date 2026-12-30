/** @file
 * @brief Station registration settings written at startup and retained across journal changes.
 * Account status, login reservations and durable updates belong to the journal worker.
 */
#include "member_startup.h"
#include "member_id_format.h"
#include <string.h>

int members_rtbbs_policy;

static int registration;
static int automatic_ids, detailed_form;
static MemberIdFormat format = {
    .prefix = MEMBER_ID_DEFAULT_PREFIX,
    .digits = MEMBER_ID_DEFAULT_DIGITS,
};

const MemberIdFormat *member_startup_id_format(void) {
    return &format;
}

int members_id_format(const char *prefix, unsigned digits) {
    if (strlen(prefix) > MEMBER_ID_PREFIX_MAX || !member_id_digits_valid(digits) ||
        !member_login_characters(prefix)) {
        return 0;
    }
    strcpy(format.prefix, prefix);
    format.digits = digits;
    return 1;
}

void members_registration_form(int enabled) {
    detailed_form = enabled;
}

int members_detailed_form(void) {
    return detailed_form;
}

void members_id_mode(int automatic) {
    automatic_ids = automatic;
}

int members_auto_ids(void) {
    return automatic_ids;
}

int members_registration_mode(void) {
    return registration;
}

void members_registration(int mode) {
    registration = mode;
}

int members_first_id(const char *name) {
    if (*name && !member_login_valid(name)) {
        return 0;
    }
    strcpy(format.first, name);
    return 1;
}
