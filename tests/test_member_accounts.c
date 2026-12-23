/* Exercise the same account state immediately after creation and after journal replay. */
#include "members.h"
#include <assert.h>
#include <string.h>

static const char owner[] = "0123456789abcdefghij_klmnopqr-st";

static void register_accounts(void) {
    assert(members_count() == 0);
    assert(members_first_id(owner));
    assert(members_id_format("ln", 5));
    members_id_mode(1);
    members_registration(2);
    assert(!members_auth("ignored", "first-account", 1));
    assert(members_count() == 0);

    members_registration(0);
    assert(members_auth("ignored", "first-account", 1) == 1);
    members_id_mode(0);
    assert(members_auth("ln00003", "second-account", 1) == 2);
    assert(members_remove(2, 1, 3) == 1);
    assert(!members_auth("ln00003", "second-account", 1));

    members_id_mode(1);
    members_registration(1);
    assert(members_auth("ignored", "third-account", 1) == 3);
}

static void check_accounts(void) {
    assert(members_count() == 3 && members_find("ignored") == 0);
    assert(strlen(owner) == 32 && members_find(owner) == 1);
    assert(!strcmp(members_name(1), owner));
    assert(members_level(1) == 2 && !members_pending(1));
    assert(members_auth(owner, "first-account", 0) == 1);
    assert(members_find("ln00003") == 2 && members_deleted(2));
    assert(members_find("ln00004") == 3 && members_pending(3));
    assert(members_level(3) == 2 && members_groups(3) == 0);
    assert(!members_auth("ln00004", "third-account", 0));
}

int main(int argc, char **argv) {
    assert(argc == 3 && members_open(argv[1]));
    if (!strcmp(argv[2], "create")) {
        register_accounts();
        check_accounts();
    } else {
        assert(!strcmp(argv[2], "replay"));
        check_accounts();
        assert(members_approve(3, 1) == 1);
        assert(members_auth("ln00004", "third-account", 0) == 3);
    }
    members_close();
    return 0;
}
