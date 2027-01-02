/* Use the real journal and SQLite indexes. Intercept only mailbox cursor
 * queries, leaving checkpoint hashing and body reads on the normal path. */
#define _POSIX_C_SOURCE 200809L
#include "db_index.h"
#include "mailbox.h"
#include "members.h"
#include <assert.h>

uint32_t limit_mail;

const char *members_name(uint32_t id) {
    return id >= 1 && id <= 3 ? "member" : NULL;
}

#ifdef _WIN32
/* Ordinary files have no SQLite stream revision. */
int storage_signature(int handle, unsigned char digest[32]) {
    (void)handle;
    (void)digest;
    return 0;
}
#endif

static unsigned until_failure;
static int seek_origin;
static DbSourceOffset bad_position;

static DbSourceOffset test_position(int handle, DbSourceOffset offset, int origin) {
    if (origin == seek_origin && until_failure && !--until_failure) {
        return bad_position;
    }
    return db_source_seek(handle, offset, origin);
}

#ifdef _WIN32
#define _lseeki64 test_position
#else
#define storage_seek test_position
#endif
#undef _POSIX_C_SOURCE
#include "../src/mailbox.c"
#ifdef _WIN32
#undef _lseeki64
#else
#undef storage_seek
#endif

static void seed_mail(void) {
    uint32_t revision = 0, id = 0;
    MailAttachments files = {.count = 2, .ids = {4, 7}};
    assert(mailbox_open("local"));
    assert(mailbox_send(1, 2, 0, "legacy", "first\r\n", NULL, 0, &id) && id == 1);
    assert(mailbox_save_draft(2, 1, id, "reply", "", &files, 0, &revision) && revision);
    assert(mailbox_draft(2) && !mailbox_draft(1));
    assert(mailbox_attachment_referenced(7) && !mailbox_attachment_readable(7, 1));
    assert(!mailbox_send(2, 1, 1, "reply", "second\r\n", &files, revision + 1, &id));
    assert(mailbox_send(2, 1, 1, "reply", "second\r\n", &files, revision, &id) && id == 2);
    assert(!mailbox_draft(2) && mailbox_attachment_last() == 7);
    assert(!mailbox_mark(2, 3) && mailbox_mark(2, 2) && mailbox_unread(1) == 1);

    /* A failed append prevents checkpointing, so opening must replay both formats. */
    seek_origin = SEEK_END;
    until_failure = 1;
    bad_position = -1;
    assert(!mailbox_remove(2, 1) && !until_failure && mailbox_broken());
    assert(!mailbox_get(2, 1) && !mailbox_attachment_readable(7, 1));
    mailbox_close();
}

static void failed_replay(unsigned at, DbSourceOffset position) {
    seek_origin = SEEK_CUR;
    until_failure = at;
    bad_position = position;
    assert(!mailbox_open("local"));
    assert(!until_failure && mailbox_broken());
    assert(!mailbox_count() && !mailbox_attachment_last() && !mailbox_get(1, 2));
    mailbox_close();
}

static void check_recovery(void) {
    assert(mailbox_open("local") && !mailbox_broken());
    assert(mailbox_count() == 2 && !mailbox_draft(2));
    assert(!strcmp(mailbox_body(mailbox_get(1, 2)), "first\r\n"));
    const MailMessage *reply = mailbox_get(2, 1);
    assert(reply && reply->parent == 1 && mail_has(&reply->attachments, 7));
    assert(!strcmp(mailbox_body(reply), "second\r\n"));
    assert(mailbox_search_next(1, "second") == 2);
    assert(mailbox_attachment_readable(7, 1) && mailbox_attachment_readable(4, 2));
    assert(!mailbox_attachment_readable(7, 3) && !mailbox_get(2, 3));
    assert(mailbox_unread(1) == 1 && mailbox_mark(2, 1) && !mailbox_unread(1));
    assert(mailbox_remove(2, 1));
    mailbox_close();
    assert(mailbox_open("local"));
    assert(mailbox_count() == 2 && !mailbox_get(2, 2));
    assert(mailbox_attachment_used(7) && !mailbox_attachment_referenced(7));
    assert(!mailbox_attachment_readable(7, 2));
    mailbox_close();
}

int main(int argc, char **argv) {
    if (argc != 2 || strcmp(argv[1], "--temporary-directory")) {
        return 1;
    }
    seed_mail();
    failed_replay(1, -1);
    failed_replay(2, 0);
    failed_replay(3, MAIL_ROW_BASE + 8);
    check_recovery();
    puts("PASS: mailbox cursor failures, recovery, draft consumption and attachment visibility");
    return 0;
}
