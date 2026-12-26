#ifndef LINER_MEMBER_RECORD_H
#define LINER_MEMBER_RECORD_H

/** @file
 * @brief RTMEMB01 rows shared by the live journal and offline compaction.
 *
 * Fixed rows require 128 writable bytes. Drafts have their own capacity contract. Each encoder clears
 * reserved bytes and leaves the last four bytes for the writer's checksum.
 * No account lookup, clock access, authorization or index updates occur here.
 */
#include "preference_record.h"
#include <stddef.h>
#include <stdint.h>

enum { MEMBER_ROW_BYTES = 128 };

/** Seal a complete fixed or draft row. Reject a short prefix without writing. */
int member_record_seal(unsigned char *row, size_t size);

/** Verify the complete row checksum before returning its key. The key denotes a
 * source group for group moves and a member ID otherwise. On failure leave key
 * unchanged. The caller checks the tag, payload and key against journal state.
 */
int member_record_checked_key(const unsigned char *row, size_t size, uint32_t *key);

/** Credential fields shared by account, pending, self-change and reset records. */
enum {
    MEMBER_SALT_OFFSET = 40,
    MEMBER_SALT_BYTES = 16,
    MEMBER_HASH_OFFSET = 56,
    MEMBER_HASH_BYTES = 32,
    MEMBER_ITERATIONS_OFFSET = 88,
    MEMBER_PASSWORD_ITERATIONS = 600000
};

/** Account metadata only. Credential bytes stay in the caller's journal row. */
typedef struct {
    char name[33];
    int pending;
} MemberAccountRecord;

/** Read an A/J header from a checked 128-byte row. On success the caller must
 * validate the terminated login, its uniqueness and the next member ID.
 * Return zero without modifying out for malformed headers.
 */
int member_record_read_account(const unsigned char *row, MemberAccountRecord *out);

/** Read a checked 128-byte P/Q row. Return a zero actor for a self-change or
 * a nonzero reset actor whose allocation the caller must verify.
 * Return zero without modifying actor on format errors.
 */
int member_record_read_password_actor(const unsigned char *row, uint32_t *actor);

/** Initialize a P or Q header. A zero actor omits the timestamp. The caller fills the
 * salt and hash in place before sealing and clears the row on every exit.
 */
void member_record_password_init(unsigned char *row, uint32_t id, uint32_t actor, uint64_t when);

/** Name is a validated login (at most 32 bytes). Salt and hash are already computed. */
void member_record_account(unsigned char *row, uint32_t id, int pending, const char *name,
                           const unsigned char salt[MEMBER_SALT_BYTES],
                           const unsigned char hash[MEMBER_HASH_BYTES]);
typedef struct {
    unsigned kind;
    uint32_t actor;
    uint64_t when;
} MemberRemovalRecord;

typedef struct {
    uint32_t article;
    int seen;
} MemberSeenRecord;

/** Decode fixed X/R/p events. The caller verifies checksum and owner first.
 * Format errors leave out unchanged. Check actor allocation and account state at replay. */
int member_record_read_removal(const unsigned char *row, MemberRemovalRecord *out);
int member_record_read_seen(const unsigned char *row, MemberSeenRecord *out);
int member_record_profile_valid(const unsigned char *row);
void member_record_profile(unsigned char *row, uint32_t id);
void member_record_removal(unsigned char *row, uint32_t id, unsigned kind, uint32_t actor,
                           uint64_t when);
void member_record_seen(unsigned char *row, uint32_t id, uint32_t article, int seen);
/** Validate the supplied fields for a full (f) or legacy (F) write before narrowing. */
int member_record_preferences_valid(const PreferenceRecord *value, int full);
/** Decode one 128-byte F/f row. The caller checks checksum and member ID.
 * Leave out untouched on failure. Legacy rows return zero dimensions. */
int member_record_read_preferences(const unsigned char *row, PreferenceRecord *out);
void member_record_preferences(unsigned char *row, uint32_t id, const PreferenceRecord *value);
typedef struct {
    unsigned char tag;
    int enabled;
    uint32_t target;
} NotificationRecord;

/** Read one 128-byte C/N/M row. Leave out unchanged on format errors.
 * The caller checks checksum, owner, mute target and available slots. */
int member_record_read_notification(const unsigned char *row, NotificationRecord *out);
/** C and N store the deny flag with target zero. M stores a mute flag and its target ID. */
void member_record_notification(unsigned char *row, uint32_t id, NotificationRecord event);
/** Inclusive journal timestamp bound (last second of year 9999), also on i386. */
#define MEMBER_TIME_MAX UINT64_C(253402300799)

/** Legacy L stores only groups 1..32. Both fields must be zero for approval (V). */
typedef struct {
    uint32_t actor;
    int level;
    uint32_t groups;
} MemberRightsRecord;

/** G replaces all memberships, in ascending group order. */
typedef struct {
    uint32_t actor;
    uint32_t words[4];
} MemberGroupsRecord;

/** A g key is a group number rather than a member ID. */
typedef struct {
    uint32_t actor;
    unsigned from;
    unsigned to;
} MemberGroupMoveRecord;

/** Decode a 128-byte L/V record. Return zero without changing out on format errors.
 * Caller verifies checksum, owner, actor allocation and pending state for V. */
int member_record_read_rights(const unsigned char *row, MemberRightsRecord *out);
/** Decode a 128-byte G record. Return zero without changing out on format errors.
 * Caller verifies checksum, owner and actor allocation. */
int member_record_read_groups(const unsigned char *row, MemberGroupsRecord *out);
/** Decode a 128-byte g record. Return zero without changing out on format errors.
 * Caller verifies checksum, group range, distinct endpoints and actor allocation. */
int member_record_read_group_move(const unsigned char *row, MemberGroupMoveRecord *out);
/** Lowercase g moves membership between two distinct group numbers in 1..100. */
void member_record_group_move(unsigned char *row, unsigned from, unsigned to, uint32_t actor,
                              uint64_t when);
void member_record_approval(unsigned char *row, uint32_t id, uint32_t actor, uint64_t when);
/** L replaces only the low word. G records all four words. */
void member_record_level(unsigned char *row, uint32_t id, uint32_t actor, int level,
                         uint32_t groups, uint64_t when);
void member_record_groups(unsigned char *row, uint32_t id, uint32_t actor, const uint32_t words[4],
                          uint64_t when);

/** Borrowed byte spans, without terminators. Keep the source alive until the
 * index has copied the title. A decoded removal has all lengths and IDs zero.
 */
typedef struct {
    uint32_t board, parent;
    const unsigned char *title, *body;
    size_t title_len, body_len;
} MemberDraftRecord;

enum { MEMBER_DRAFT_BODY_OFFSET = 112 };
typedef enum { MEMBER_DRAFT_LIVE, MEMBER_DRAFT_SNAPSHOT } MemberDraftFormat;

/** Read the first 128 bytes. Zero rejects the tag or length before any continuation. */
size_t member_record_draft_size(const unsigned char *row);
/** After checksum and owner verification, reject malformed flags before index lookup. */
int member_record_draft_header(const unsigned char *row, uint32_t *revision);
/** Decode the complete row after member_record_draft_header and the caller's revision check.
 * Errors leave out unchanged. */
int member_record_read_draft(const unsigned char *row, size_t size, MemberDraftRecord *out);
/** Validate a non-removal before appending it. */
int member_record_draft_valid(const MemberDraftRecord *value);
/** Encode validated fields in CONTENT_BODY + 128 writable bytes. A NULL value
 * removes a draft. Snapshots always use the compact encoding. Return bytes to seal.
 */
size_t member_record_draft(unsigned char *row, uint32_t id, uint32_t revision,
                           const MemberDraftRecord *value, MemberDraftFormat format);

#endif
