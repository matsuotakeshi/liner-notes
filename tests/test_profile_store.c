/* Real profile journal and SQLite index. Only the member directory, legacy
 * fields and authority provider are fixtures. Run in an empty directory. */
#define _POSIX_C_SOURCE 200809L
#include "profile_store.h"
#include "members.h"
#include "extras.h"
#include "moderation.h"
#include "storage_sqlite.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static int marked;
static int admin_active = 1;
static int admin_granted = 1;

int members_profile_marker(uint32_t user) {
    if (user) {
        assert(user == 1);
        marked = 1;
    }
    return marked;
}

const char *members_name(uint32_t id) {
    return id >= 1 && id <= 3 ? "member" : NULL;
}

int members_active(uint32_t id) {
    return members_name(id) && (id != 3 || admin_active);
}

int moderation_admin(uint32_t user) {
    return user == 3 && admin_granted;
}

const char *extras_handle(uint32_t user) {
    assert(user == 1);
    return "legacy";
}

const char *extras_bio(uint32_t user) {
    assert(user == 1);
    return "initial";
}

const char *extras_field(uint32_t user, unsigned field) {
    assert(user == 1 && field <= PROFILE_FIELD_CONTACT - 2);
    return "";
}

#ifdef _WIN32
int storage_stat(const char *path, struct stat *st) {
    return stat(path, st);
}
#endif

static void check_privacy(void) {
    char scratch[16];
    unsigned birthday = PROFILE_FIELD_BIRTHDAY;
    assert(!strcmp(profile_visible(1, 2, birthday, scratch), "02-29"));
    assert(profile_match(1, 2, birthday, "02-29"));
    assert(!profile_match(1, 2, -1, "2000"));
    assert(!strcmp(profile_visible(1, 1, birthday, scratch), "2000-02-29"));
    assert(!strcmp(profile_visible(1, 3, birthday, scratch), "2000-02-29"));
    assert(!*profile_visible(1, 2, PROFILE_FIELD_BIO, scratch));
    assert(!profile_match(1, 2, -1, "private"));
    assert(profile_match(1, 3, -1, "private"));
    assert(!strcmp(profile_value(1, PROFILE_BUFFER), "draft"));
    assert(!*profile_visible(1, 3, PROFILE_BUFFER, scratch));
    assert(!profile_match(1, 1, -1, "draft"));

    admin_granted = 0;
    assert(!profile_match(1, 3, -1, "private"));
    assert(profile_admin_set(3, 1, PROFILE_FIELD_BIO, "other") == -1);
    admin_granted = 1;
    admin_active = 0;
    assert(!*profile_visible(1, 3, birthday, scratch));
    assert(!profile_match(1, 3, -1, "private"));
    admin_active = 1;
    assert(!strcmp(profile_value(1, PROFILE_FIELD_BIO), "private"));
}

int main(int argc, char **argv) {
    if (argc != 2 || strcmp(argv[1], "--temporary-directory")) {
        return 1;
    }
    assert(profile_store_open("local"));
    char scratch[16];
    assert(!strcmp(profile_visible(1, 2, PROFILE_FIELD_HANDLE, scratch), "legacy"));
    assert(!strcmp(profile_visible(1, 2, PROFILE_FIELD_BIO, scratch), "initial"));
    assert(profile_visibility(1, PROFILE_FIELD_BIO, 0) == 1);
    assert(!*profile_visible(1, 2, PROFILE_FIELD_BIO, scratch));
    assert(profile_admin_set(3, 1, PROFILE_FIELD_BIO, "private") == 1);
    assert(profile_set(1, PROFILE_FIELD_BIRTHDAY, "2000-02-29") == 1);
    assert(profile_visibility(1, PROFILE_FIELD_BIRTHDAY, 2) == 1);
    assert(profile_set(1, PROFILE_BUFFER, "draft") == 1);
    assert(profile_admin_set(3, 1, PROFILE_BUFFER, "other") == -1);
    check_privacy();
    profile_store_close();
    assert(profile_store_open("local"));
    check_privacy();
    assert(profile_set(1, PROFILE_FIELD_BIO, "") == 1);
    assert(!*profile_value(1, PROFILE_FIELD_BIO));
    profile_store_close();
    assert(profile_store_open("local"));
    assert(!*profile_value(1, PROFILE_FIELD_BIO));
    assert(!profile_store_broken());
    profile_store_close();
    puts("PASS: profile visibility, role changes, masked search and replay");
    return 0;
}
