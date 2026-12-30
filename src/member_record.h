#ifndef LINER_MEMBER_RECORD_H
#define LINER_MEMBER_RECORD_H

/** @file
 * @brief RTMEMB01 rows shared by the live journal and offline compaction.
 *
 * Fixed rows require 128 writable bytes. Drafts have their own capacity contract.
 * Each encoder clears reserved bytes and leaves the last four bytes for the writer's checksum.
 * Buffers and output pointers are caller-owned and non-null unless stated otherwise.
 * Keep input spans separate from the output row. Decoders leave outputs unchanged on failure.
 * No account lookup, clock access, authorization or index updates occur here.
 */
#include "member_frame.h"
#include "preference_record.h"
#include <stddef.h>
#include <stdint.h>

/** @brief Write the checksum over all bytes preceding the final four.
 * @param[in,out] row Complete writable row.
 * @param[in] size Complete row size in bytes, including the checksum.
 * @return 1 on success, 0 without writing if size is below MEMBER_ROW_BYTES.
 * @note The caller establishes the exact row size before sealing.
 */
int member_record_seal(unsigned char *row, size_t size);

/** @brief Verify a complete row before extracting its key.
 * @param[in] row Borrowed row with size readable bytes.
 * @param[in] size Complete row size in bytes, including the checksum.
 * @param[out] key Source group for a group move, member ID otherwise.
 * @return 1 on success, 0 for a short row or checksum mismatch.
 * @note The caller still checks the tag, payload and key against journal state.
 */
int member_record_checked_key(const unsigned char *row, size_t size, uint32_t *key);

/** Credential fields shared by account, pending, self-change and reset records. */
enum {
    /** Salt offset in bytes. */
    MEMBER_SALT_OFFSET = 40,
    /** Number of salt bytes. */
    MEMBER_SALT_BYTES = 16,
    /** Password hash offset in bytes. */
    MEMBER_HASH_OFFSET = 56,
    /** Number of hash bytes. */
    MEMBER_HASH_BYTES = 32,
    /** Iteration count offset in bytes. */
    MEMBER_ITERATIONS_OFFSET = 88,
    /** Iteration count required by the journal format. */
    MEMBER_PASSWORD_ITERATIONS = 600000
};

/** Account metadata only. Credential bytes stay in the caller's journal row. */
typedef struct {
    char name[33]; /**< Terminated copy of the login field. */
    int pending;   /**< One for an application awaiting approval. */
} MemberAccountRecord;

/** @brief Decode an account (A) or application (J), allowing legacy padding.
 * @param[in] row Fixed row with verified checksum and next member ID.
 * @param[out] out Copied metadata. The caller validates login syntax and uniqueness.
 * @return 1 for valid fields, 0 on a format error.
 */
int member_record_read_account(const unsigned char *row, MemberAccountRecord *out);

/** @brief Decode a self-change (P) or operator reset (Q).
 * @param[in] row Borrowed fixed row after checksum and key checks.
 * @param[out] actor Zero for a self-change, otherwise a reset actor ID to check.
 * @return 1 for valid fields, 0 on a format error.
 */
int member_record_read_password_actor(const unsigned char *row, uint32_t *actor);

/** @brief Initialize a password change before filling in the salt and hash.
 * @param[out] row Buffer for one unsealed 128-byte row.
 * @param[in] id Numeric member ID.
 * @param[in] actor Zero for a self-change, otherwise the reset actor ID.
 * @param[in] when Ignored for a self-change. A reset needs 1 through MEMBER_TIME_MAX.
 * @note Fill both credential fields before sealing and clear the row on every exit.
 */
void member_record_password_init(unsigned char *row, uint32_t id, uint32_t actor, uint64_t when);

/** @brief Encode an account with previously computed credentials.
 * @param[out] row Buffer for one unsealed 128-byte row.
 * @param[in] id Numeric member ID.
 * @param[in] pending Zero for an active account, one for a pending application.
 * @param[in] name Validated NUL-terminated login of at most 32 bytes.
 * @param[in] salt MEMBER_SALT_BYTES bytes to copy.
 * @param[in] hash MEMBER_HASH_BYTES bytes to copy.
 */
void member_record_account(unsigned char *row, uint32_t id, int pending, const char *name,
                           const unsigned char salt[MEMBER_SALT_BYTES],
                           const unsigned char hash[MEMBER_HASH_BYTES]);

/** Removal event metadata. */
typedef struct {
    unsigned kind;  /**< Validated X action code. */
    uint32_t actor; /**< Actor ID to check against allocated members. */
    uint64_t when;  /**< Recorded time in seconds. */
} MemberRemovalRecord;

/** Read marker for one article. */
typedef struct {
    uint32_t article; /**< Article ID from 1 through CONTENT_ID_MAX. */
    int seen;         /**< One to mark read, zero to clear the flag. */
} MemberSeenRecord;

/** @brief Decode a removal event (X).
 * @param[in] row Borrowed fixed row after checksum and key checks.
 * @param[out] out Removal code, actor and timestamp.
 * @return 1 for valid fields, 0 on a format error.
 * @note Replay checks the actor allocation and the target's pending or active state.
 */
int member_record_read_removal(const unsigned char *row, MemberRemovalRecord *out);

/** @brief Decode an article read marker (R), ignoring legacy padding.
 * @param[in] row Borrowed fixed row after checksum and key checks.
 * @param[out] out Article number and read flag.
 * @return 1 for valid fields, 0 on a format error.
 */
int member_record_read_seen(const unsigned char *row, MemberSeenRecord *out);

/** @brief Check the profile store marker (p) and its reserved bytes.
 * @param[in] row Borrowed fixed row after checksum and key checks.
 * @return 1 for valid fields, 0 on a format error.
 */
int member_record_profile_valid(const unsigned char *row);

/** @brief Mark the profile store as required during replay.
 * @param[out] row Buffer for one unsealed 128-byte row.
 * @param[in] id Numeric member ID.
 */
void member_record_profile(unsigned char *row, uint32_t id);

/** @brief Encode a previously authorized removal.
 * @param[out] row Buffer for one unsealed 128-byte row.
 * @param[in] id Numeric member ID.
 * @param[in] kind Action checked with member_removal_valid() before narrowing.
 * @param[in] actor ID of the member performing the action.
 * @param[in] when Journal timestamp in seconds, at most MEMBER_TIME_MAX.
 */
void member_record_removal(unsigned char *row, uint32_t id, unsigned kind, uint32_t actor,
                           uint64_t when);

/** @brief Encode a read marker.
 * @param[out] row Buffer for one unsealed 128-byte row.
 * @param[in] id Numeric member ID.
 * @param[in] article Article number from 1 through CONTENT_ID_MAX.
 * @param[in] seen One to set, zero to clear.
 */
void member_record_seen(unsigned char *row, uint32_t id, uint32_t article, int seen);

/** @brief Validate preferences before converting fields to their stored widths.
 * @param[in] value Borrowed unpacked settings.
 * @param[in] full Nonzero for f with dimensions. Legacy F requires both dimensions to be zero.
 * @return 1 if the fields fit the selected format, 0 otherwise.
 */
int member_record_preferences_valid(const PreferenceRecord *value, int full);

/** @brief Read legacy F or full f settings.
 * @param[in] row Borrowed fixed row after checksum and key checks.
 * @param[out] out Unpacked fields. Legacy records zero the dimensions, editor and auxiliary flags.
 * @return 1 for valid fields, 0 on a format error.
 */
int member_record_read_preferences(const unsigned char *row, PreferenceRecord *out);

/** @brief Encode full preferences when columns are set, legacy preferences otherwise.
 * @param[out] row Buffer for one unsealed 128-byte row.
 * @param[in] id Numeric member ID.
 * @param[in] value Settings validated for the corresponding format.
 */
void member_record_preferences(unsigned char *row, uint32_t id, const PreferenceRecord *value);

/** Per-account notification or mute setting. */
typedef struct {
    unsigned char tag; /**< C for chat, N for mail notification, M for mute. */
    int enabled;       /**< One sets the deny or mute flag, zero clears it. */
    uint32_t target;   /**< Member ID for M, zero for C and N. */
} NotificationRecord;

/** @brief Decode a C, N or M setting.
 * @param[in] row Borrowed fixed row after checksum and key checks.
 * @param[out] out Flag and target with tag.
 * @return 1 for valid fields, 0 on a format error.
 * @note Replay checks the mute target and available slots.
 */
int member_record_read_notification(const unsigned char *row, NotificationRecord *out);

/** @brief Encode a validated notification or mute change.
 * @param[out] row Buffer for one unsealed 128-byte row.
 * @param[in] id Numeric member ID.
 * @param[in] event Setting with a target only for an M event.
 */
void member_record_notification(unsigned char *row, uint32_t id, NotificationRecord event);

/** Inclusive journal timestamp bound (last second of year 9999), also on i386. */
#define MEMBER_TIME_MAX UINT64_C(253402300799)

/** Legacy L stores only groups 1..32. Both fields must be zero for approval (V). */
typedef struct {
    uint32_t actor;  /**< Actor ID to check against allocated members. */
    int level;       /**< Level 0 through 5, zero for approval. */
    uint32_t groups; /**< Mask for groups 1 through 32, zero for approval. */
} MemberRightsRecord;

/** G replaces all memberships, in ascending group order. */
typedef struct {
    uint32_t actor;                     /**< Actor ID to check against allocated members. */
    uint32_t words[MEMBER_GROUP_WORDS]; /**< Four words covering groups 1 through 100. */
} MemberGroupsRecord;

/** A g key is a group number rather than a member ID. */
typedef struct {
    uint32_t actor; /**< Actor ID to check against allocated members. */
    unsigned from;  /**< Source group. */
    unsigned to;    /**< Destination group. */
} MemberGroupMoveRecord;

/** @brief Decode a level change (L) or approval (V).
 * @param[in] row Borrowed fixed row after checksum and key checks.
 * @param[out] out Actor, level and group mask.
 * @return 1 for valid fields, 0 on a format error.
 * @note Check actor allocation and the pending state for V before applying the event.
 */
int member_record_read_rights(const unsigned char *row, MemberRightsRecord *out);

/** @brief Decode all four group words (G).
 * @param[in] row Borrowed fixed row after checksum and key checks.
 * @param[out] out Actor and copied group words.
 * @return 1 for valid fields, 0 on a format error.
 * @note The caller checks the actor allocation.
 */
int member_record_read_groups(const unsigned char *row, MemberGroupsRecord *out);

/** @brief Decode a group move (g).
 * @param[in] row Fixed row with verified checksum. Its key is the source group.
 * @param[out] out Actor and endpoints. Check actor allocation, group ranges and distinctness.
 * @return 1 for valid fields, 0 on a format error.
 */
int member_record_read_group_move(const unsigned char *row, MemberGroupMoveRecord *out);

/** @brief Encode a move between two different groups.
 * @param[out] row Buffer for one unsealed 128-byte row.
 * @param[in] from Source group from 1 through 100.
 * @param[in] to Different destination from 1 through 100.
 * @param[in] actor ID of the member performing the action.
 * @param[in] when Journal timestamp in seconds, at most MEMBER_TIME_MAX.
 */
void member_record_group_move(unsigned char *row, unsigned from, unsigned to, uint32_t actor,
                              uint64_t when);

/** @brief Encode approval without granting additional groups or a new level.
 * @param[out] row Buffer for one unsealed 128-byte row.
 * @param[in] id Pending member ID.
 * @param[in] actor ID of the member performing the action.
 * @param[in] when Journal timestamp in seconds, at most MEMBER_TIME_MAX.
 */
void member_record_approval(unsigned char *row, uint32_t id, uint32_t actor, uint64_t when);

/** @brief Encode an L event without replacing the upper group words.
 * @param[out] row Buffer for one unsealed 128-byte row.
 * @param[in] id Numeric member ID.
 * @param[in] actor ID of the member performing the action.
 * @param[in] level Validated level from 0 through 5.
 * @param[in] groups Bit mask for groups 1 through 32.
 * @param[in] when Journal timestamp in seconds, at most MEMBER_TIME_MAX.
 */
void member_record_level(unsigned char *row, uint32_t id, uint32_t actor, int level,
                         uint32_t groups, uint64_t when);

/** @brief Encode the full group membership (G).
 * @param[out] row Buffer for one unsealed 128-byte row.
 * @param[in] id Numeric member ID.
 * @param[in] actor ID of the member performing the action.
 * @param[in] words Four words in group order. Only four low bits of the last may be set.
 * @param[in] when Journal timestamp in seconds, at most MEMBER_TIME_MAX.
 */
void member_record_groups(unsigned char *row, uint32_t id, uint32_t actor,
                          const uint32_t words[MEMBER_GROUP_WORDS], uint64_t when);

/** Borrowed byte spans, without terminators. Keep the source alive until the
 * index has copied the title. A decoded removal has all lengths and IDs zero.
 */
typedef struct {
    uint32_t board,             /**< Destination board number. */
        parent;                 /**< Parent article ID or zero for a new topic. */
    const unsigned char *title, /**< Borrowed title bytes. */
        *body;                  /**< Borrowed body bytes. */
    size_t title_len,           /**< Title length in bytes. */
        body_len;               /**< Body length in bytes. */
} MemberDraftRecord;

/** Storage policy for an encoded draft. */
typedef enum {
    MEMBER_DRAFT_LIVE,    /**< Use D for bodies up to 1024 bytes, d for longer bodies. */
    MEMBER_DRAFT_SNAPSHOT /**< Use d even for an empty body or a removal. */
} MemberDraftFormat;

/** @brief Measure the complete draft before reading beyond the first fixed row.
 * @param[in] row Borrowed initial MEMBER_ROW_BYTES bytes.
 * @return Total bytes including the checksum, or zero for a bad tag or body length.
 * @note Read any remaining bytes before checking the row checksum.
 * @see member_record_checked_key()
 */
size_t member_record_draft_size(const unsigned char *row);

/** @brief Check draft flags before looking up the previous revision.
 * @param[in] row Complete draft after size, checksum and member checks.
 * @param[out] revision Recorded revision. The caller verifies its sequence.
 * @return 1 for valid fields, 0 on a format error.
 */
int member_record_draft_header(const unsigned char *row, uint32_t *revision);

/** @brief Decode the payload after validating the header and revision.
 * @param[in] row Complete draft. Keep it alive while using the returned spans.
 * @param[in] size Complete row size in bytes, including the checksum.
 * @param[out] out Draft borrowing title and body bytes. Zero lengths and IDs indicate removal.
 * @return 1 for valid fields, 0 on a format error.
 * @see member_record_draft_header()
 */
int member_record_read_draft(const unsigned char *row, size_t size, MemberDraftRecord *out);

/** @brief Validate a draft before writing or indexing it.
 * @param[in] value Non-null draft with readable title and body spans.
 * @return 1 for valid IDs, lengths, title and complete CRLF lines, 0 otherwise.
 * @note An empty body is allowed. This check does not authorize the board or parent.
 */
int member_record_draft_valid(const MemberDraftRecord *value);

/** @brief Encode a draft or removal without changing the journal.
 * @param[out] row Buffer with CONTENT_BODY + 128 writable bytes.
 * @param[in] id Numeric member ID.
 * @param[in] revision Revision selected by the caller.
 * @param[in] value Validated draft with non-null byte spans, or NULL for removal.
 * @param[in] format Live journal or compact snapshot policy.
 * @return Number of bytes to seal, including the four checksum bytes.
 * @see member_record_seal()
 */
size_t member_record_draft(unsigned char *row, uint32_t id, uint32_t revision,
                           const MemberDraftRecord *value, MemberDraftFormat format);

#endif
