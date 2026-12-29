/** @file
 * @brief Rebuild a new RTMEMB01 journal while the offline caller holds the source lock.
 * Write all accounts before emitting references. Never checkpoint or replace the source.
 */
#define _POSIX_C_SOURCE 200809L
#include "member_journal.h"
#include "group_bits.h"
#include "journal_retention.h"
#include <openssl/crypto.h>
#ifdef _WIN32
#include <io.h>
#define WRITE _write
#define SYNC _commit
#define CLOSE _close
#else
#include "storage_sqlite.h"
#define WRITE storage_write
#define SYNC storage_sync
#define CLOSE storage_close
#endif

/* Offline snapshot; source stays locked and untouched. Internal setting/draft
 * revisions restart because no live sessions may retain them across this copy. */
static int snapshot_account(int out, unsigned char *row, uint32_t id, const User *user) {
    member_record_account(row, id, user->pending, user->name, user->salt, user->hash);
    return member_journal_write_row(out, row, MEMBER_ROW_BYTES);
}

static int snapshot_rights(int out, unsigned char *row, uint32_t id, const User *user) {
    member_record_level(row, id, id, user->level, user->groups, 0);
    if (!member_journal_write_row(out, row, MEMBER_ROW_BYTES)) {
        return 0;
    }
    if (!user->group_high[0] && !user->group_high[1] && !user->group_high[2]) {
        return 1;
    }
    uint32_t words[4];
    group_bits_copy(words, user->groups, user->group_high);
    member_record_groups(row, id, id, words, 0);
    return member_journal_write_row(out, row, MEMBER_ROW_BYTES);
}

static int snapshot_preferences(int out, unsigned char *row, uint32_t id, const User *user) {
    if (!user->preferences) {
        return 1;
    }
    PreferenceRecord value = member_journal_preferences(user);
    member_record_preferences(row, id, &value);
    return member_journal_write_row(out, row, MEMBER_ROW_BYTES);
}

static int snapshot_notification(int out, unsigned char *row, uint32_t id, unsigned char tag,
                                 uint32_t target) {
    const NotificationRecord event = {.tag = tag, .enabled = 1, .target = target};
    member_record_notification(row, id, event);
    return member_journal_write_row(out, row, MEMBER_ROW_BYTES);
}

static int snapshot_notifications(int out, unsigned char *row, uint32_t id, const User *user) {
    if (user->chat_deny && !snapshot_notification(out, row, id, 'C', 0)) {
        return 0;
    }
    for (unsigned i = 0; i < CHAT_MUTE_CAPACITY; i++) {
        if (user->muted[i] && !snapshot_notification(out, row, id, 'M', user->muted[i])) {
            return 0;
        }
    }
    return !user->mail_notify_deny || snapshot_notification(out, row, id, 'N', 0);
}

static int snapshot_seen_byte(int out, unsigned char *row, uint32_t id, uint32_t start,
                              unsigned char bits) {
    for (unsigned bit = 0; bit < 8; bit++) {
        if (bits & (1u << bit)) {
            member_record_seen(row, id, start + bit, 1);
            if (!member_journal_write_row(out, row, MEMBER_ROW_BYTES)) {
                return 0;
            }
        }
    }
    return 1;
}

/** Visit each 4096-article bitmap once and emit set bits in article order.
 * The borrowed page is used only until the next read page lookup.
 */
static int snapshot_seen(int out, unsigned char *row, uint32_t id, uint32_t last_seen) {
    size_t bytes = (size_t)last_seen / 8 + 1;
    for (size_t offset = 0; offset < bytes; offset += SEEN_PAGE_BYTES) {
        const unsigned char *page = member_index_page(id, (uint32_t)(offset * 8));
        for (size_t i = 0; i < SEEN_PAGE_BYTES && offset + i < bytes; i++) {
            if (page[i] &&
                !snapshot_seen_byte(out, row, id, (uint32_t)((offset + i) * 8), page[i])) {
                return 0;
            }
        }
    }
    return 1;
}

static int snapshot_draft(int out, unsigned char *row, uint32_t id, const DraftIndex *index) {
    MemberDraft draft;
    int ok = member_journal_read_draft(index, &draft);
    if (ok) {
        /* Snapshots always restart at revision one, even for short drafts. */
        MemberDraftRecord value = member_journal_draft_fields(&draft);
        size_t size = member_record_draft(row, id, 1, &value, MEMBER_DRAFT_SNAPSHOT);
        ok = member_journal_write_row(out, row, size);
    }
    OPENSSL_cleanse(&draft, sizeof(draft));
    return ok;
}

static int snapshot_member_state(int out, unsigned char *row, uint32_t id) {
    const User *user = member_index_user(id - 1);
    if (user->deleted) {
        member_record_removal(row, id, user->deleted, user->removed_actor, user->removed_time);
        return member_journal_write_row(out, row, MEMBER_ROW_BYTES);
    }
    return snapshot_rights(out, row, id, user) && snapshot_preferences(out, row, id, user) &&
           snapshot_notifications(out, row, id, user) &&
           snapshot_seen(out, row, id, user->last_seen) &&
           (!user->draft.board || snapshot_draft(out, row, id, &user->draft));
}

int members_compact(const char *output) {
    if (!members_enabled() || members_broken()) {
        return 0;
    }
    int out = journal_snapshot_create(output);
    if (out < 0) {
        return 0;
    }
    const uint32_t count = members_count();
    int ok = WRITE(out, "RTMEMB01", 8) == 8;
    unsigned char row[CONTENT_BODY + MEMBER_ROW_BYTES];
    /* Actors and muted targets may have larger IDs than the member referring to them. */
    for (uint32_t id = 1; ok && id <= count; id++) {
        ok = snapshot_account(out, row, id, member_index_user(id - 1));
    }
    for (uint32_t id = 1; ok && id <= count; id++) {
        ok = snapshot_member_state(out, row, id);
    }
    if (ok && members_profile_marker(0)) {
        member_record_profile(row, 1);
        ok = member_journal_write_row(out, row, MEMBER_ROW_BYTES);
    }
    if (ok) {
        ok = SYNC(out) == 0;
    }
    CLOSE(out);
    OPENSSL_cleanse(row, sizeof(row));
    return ok;
}
