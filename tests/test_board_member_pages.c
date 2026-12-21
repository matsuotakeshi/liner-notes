/* Only immutable, authorized snapshots are supplied to these reply functions. */
#include "board_member_pages.h"
#include "mmm_notes.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static BoardResult result;

ArticleOutcome mmm_signature_get(const ArticleActor *actor, MmmSignature *out) {
    (void)actor;
    (void)out;
    abort();
}

/* Link against field accessors only, without a running profile store. */
const char *profile_key(unsigned field) {
    static const char *keys[PROFILE_FIELDS] = {
        "HANDLE",  "BIO",      "LOCATION", "OCCUPATION", "INTERESTS", "WEBSITE", "CONTACT",
        "MACHINE", "BIRTHDAY", "REALNAME", "KANA",       "ADDRESS",   "PHONE"};
    assert(field < PROFILE_FIELDS);
    return keys[field];
}

const char *member_profile_value(const MemberProfile *profile, unsigned field) {
    assert(field < PROFILE_FIELDS);
    if (field == 0) {
        return profile->handle;
    }
    return field == 1 ? profile->bio : profile->fields[field - 2];
}

static void reset_result(int structured) {
    memset(&result, 0, sizeof(result));
    result.structured = structured;
}

static void check_profile(void) {
    MemberProfile profile = {.user = 5, .name = "test", .handle = "Alias", .bio = "one\ntwo"};
    reset_result(1);
    board_reply_profile(&result, &profile);
    assert(!result.feedback.page_found && result.page.kind == OPERATION_PAGE_PROFILE);
    assert(!strcmp(result.text, "PROFILE 5 test\r\nHANDLE Alias\r\nBIO \r\nLOCATION \r\n"
                                "OCCUPATION \r\nINTERESTS \r\nWEBSITE \r\nCONTACT \r\n"
                                "PROFILEBODY 7\r\none\ntwoEND PROFILE\r\n"));
    strcpy(profile.bio, "other");
    assert(!strcmp(result.page.data.profile.bio, "one\ntwo"));

    reset_result(0);
    strcpy(profile.bio, "one\ntwo");
    board_reply_profile_match(&result, &profile, 23);
    assert(
        !strcmp(result.text, "PROFILE 5 test\r\nHANDLE Alias\r\nBIO one\ntwo\r\nEND NEXT 23\r\n"));
    assert(result.page.kind == OPERATION_PAGE_NONE);
    assert(result.feedback.page_found && result.feedback.page_next == 23);

    reset_result(1);
    MemberProfilePage page = {.next = 52};
    board_reply_profiles(&result, &page, "needle");
    assert(result.page.kind == OPERATION_PAGE_PROFILES && !result.page.data.profiles.count);
    assert(!strcmp(result.text, "PROFILES needle\r\nEND NEXT 52\r\n"));
    assert(result.feedback.page_found && result.feedback.page_next == 52);
}

static void check_review(void) {
    MemberApplication application = {.profile = {.user = 42, .name = "join"}};
    application.notes.present[APPLICATION_SYSOP_NOTE] = 1;
    strcpy(application.notes.values[APPLICATION_SYSOP_NOTE], "review");
    reset_result(1);
    board_reply_application(&result, &application);
    assert(result.page.kind == OPERATION_PAGE_APPLICATION && !result.feedback.page_found);
    assert(strstr(result.text, "APPLICATION 42 join\r\nHANDLE \r\nBIO \r\n"));
    assert(strstr(result.text, "PHONE \r\nSYSOPNOTE review\r\nEND APPLICATION\r\n"));
    assert(!strstr(result.text, "FROMBBS"));
    assert(!strcmp(result.page.data.application.notes.values[APPLICATION_SYSOP_NOTE], "review"));
}

static void check_directory(void) {
    MemberPage page = {.next = 18,
                       .count = 2,
                       .rows = {{7, "a", MEMBER_STATE_ACTIVE}, {9, "b", MEMBER_STATE_SUSPENDED}}};
    reset_result(1);
    board_reply_members(&result, &page);
    assert(!strcmp(result.text,
                   "MEMBERS\r\nMEMBER 7 a active\r\nMEMBER 9 b suspended\r\nEND NEXT 18\r\n"));
    assert(result.page.kind == OPERATION_PAGE_MEMBERS && result.feedback.page_next == 18);
    page.count = 1;
    page.rows[0].state = MEMBER_STATE_PENDING;
    assert(result.page.data.members.count == 2 &&
           result.page.data.members.rows[0].state == MEMBER_STATE_ACTIVE);

    reset_result(1);
    board_reply_member(&result, &page.rows[0]);
    assert(result.page.kind == OPERATION_PAGE_MEMBER_DETAIL && !result.feedback.page_found);
    assert(!strcmp(result.text, "MEMBER 7 a pending\r\n"));

    reset_result(0);
    board_reply_applications(&result, &page);
    assert(result.member_display == MEMBER_DISPLAY_APPLICATIONS);
    assert(result.page.kind == OPERATION_PAGE_NONE && result.feedback.page_next == 18);
    assert(!strcmp(result.text, "APPLICATIONS\r\nAPPLICATION 7 a\r\nEND NEXT 18\r\n"));
}

static void check_rights(void) {
    MemberRights rights = {.user = 8, .level = 3, .state = MEMBER_STATE_ACTIVE};
    reset_result(0);
    board_reply_rights(&result, &rights);
    assert(!strcmp(result.text, "RIGHTS 8 LEVEL 3 GROUPS - STATUS active\r\n"));
    rights.groups[0] = rights.groups[99] = 1;
    board_reply_rights(&result, &rights);
    assert(!strcmp(result.text, "RIGHTS 8 LEVEL 3 GROUPS 1,100 STATUS active\r\n"));
    assert(result.member_display == MEMBER_DISPLAY_RIGHTS && result.member_rights.groups[99]);
}

int main(void) {
    check_profile();
    check_review();
    check_directory();
    check_rights();
    puts("PASS: member directory, profile, application and rights replies");
    return 0;
}
