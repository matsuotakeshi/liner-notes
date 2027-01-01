/**
 * @file vault_record.h
 * @brief Private LNVLT001 entry and event records. No repository or file access.
 */
#ifndef LINER_VAULT_RECORD_H
#define LINER_VAULT_RECORD_H

#include "vault_frame.h"
#include "vault_types.h"

/**
 * @brief Check the journal length before reading its header and records.
 * @param bytes Total byte count including the header.
 * @return One for a header plus whole records within the sequence limit. Check magic separately.
 */
int vault_index_size_valid(int64_t bytes);

/** Choose a publication or reservation tag when creating a file entry. */
typedef enum { VAULT_PUBLICATION, VAULT_RESERVATION } VaultEntryKind;

/**
 * @brief Encode a new entry. Only a nonempty board path selects a lowercase tag.
 * @param[out] row Complete record buffer. Seal it before writing.
 * @param entry Validated entry with bounded NUL-terminated fields.
 * @param kind Publication or upload reservation.
 */
void vault_record_entry(unsigned char row[VAULT_RECORD_BYTES], const VaultEntry *entry,
                        VaultEntryKind kind);

/**
 * @brief Peek at the action for replay and capacity checks without validating the row.
 * @param row Borrowed record, left unchanged.
 * @return Uppercase A or R for a or r respectively. All other tags pass through.
 */
unsigned char vault_record_action(const unsigned char row[VAULT_RECORD_BYTES]);

/** Preflight costs, not on-disk tags. Uploads reserve their outcome.
 * A copy allows for the publication, COPY tag and optional ASCII flag.
 * Each actual write still checks only the slots needed by that record. */
typedef enum {
    VAULT_SINGLE_EVENT = 1,
    VAULT_UPLOAD_EVENTS = 2,
    VAULT_COPY_EVENTS = 3
} VaultEventBudget;

/**
 * @brief Count additional journal slots beyond reserved upload outcomes.
 * @param row Encoded record awaiting admission.
 * @param active Number of outstanding upload reservations.
 * @return Two for a reservation, zero for P or X with an active upload, otherwise one.
 * Replay must still match the reservation.
 */
size_t vault_record_slots(const unsigned char row[VAULT_RECORD_BYTES], unsigned active);

/**
 * @brief Preflight a validated metadata update including a complete guide.
 * @param kind Metadata selector.
 * @param value NUL-terminated value, including the entire guide for i.
 * @return One for ordinary metadata. Guides reserve start, commit and 236-byte fragments.
 */
size_t vault_metadata_slots(char kind, const char *value);

/**
 * @brief Encode an event without sealing it or changing the index.
 * @param[out] row Complete record buffer with checksum bytes cleared.
 * @param event Event with a validated actor and bounded, terminated payload.
 */
void vault_record_event(unsigned char row[VAULT_RECORD_BYTES], const VaultEvent *event);

/**
 * @brief Seal an encoded record after authorization and capacity checks.
 * @param[in,out] row Record whose trailing checksum is computed from the payload.
 * @return One on success. Discard the record on failure.
 */
int vault_record_seal(unsigned char row[VAULT_RECORD_BYTES]);

/**
 * @brief Decode a file entry after the caller has identified its stored tag.
 * @param row Complete sealed record. Replay preserves the original tag.
 * @param[out] entry Caller-owned destination. Ignore its contents on failure.
 * @return One for a valid checksum, fields and canonical payload.
 */
int vault_record_read_entry(const unsigned char row[VAULT_RECORD_BYTES], VaultEntry *entry);

/**
 * @brief Decode a file event, rejecting unknown tags before any entry lookup.
 * @param row Complete LNVLT001 record.
 * @param event Zeroed except for action and sequence. Ignore output on failure.
 * @param last Highest file ID in the current index.
 * @return One for valid fields and ID. The caller checks file state and transitions.
 */
int vault_record_read_file_event(const unsigned char row[VAULT_RECORD_BYTES], VaultEvent *event,
                                 uint32_t last);

/** Board layout carried by a v event. No principal or repository state. */
typedef struct {
    /** Nonzero denotes a menu. */
    unsigned menu;
    /** Display order. */
    uint32_t order;
    /** Download history retention count. */
    uint32_t keep;
} VaultBoardLayout;
enum { VAULT_LAYOUT_SIZE = sizeof("BOARD 4294967295 4294967295") };

enum { VAULT_BOARD_SIGOP_BYTES = 79, VAULT_BOARD_PASSWORD_BYTES = 97 };

/**
 * @brief Check a complete board metadata request before index lookup.
 * @param kind Metadata selector. Guide fragments are not valid requests.
 * @param value Complete NUL-terminated field, including the entire guide for i.
 * @param layout Receives a parsed layout only for an accepted v field.
 * @return One for valid syntax. The caller checks board state and authority.
 */
int vault_board_metadata_valid(char kind, const char *value, VaultBoardLayout *layout);

/**
 * @brief Decode a catalog event. Policies use ID zero and metadata uses an existing board ID.
 * @param row Complete LNVLT001 record.
 * @param event Zeroed except for action and sequence. Ignore output on failure.
 * @param boards Number of boards already in the index.
 * @param layout Receives a parsed layout only for a valid v record.
 * @return One for valid framing and ID. The catalog resolves policy text and assembles guides.
 */
int vault_record_read_catalog_event(const unsigned char row[VAULT_RECORD_BYTES], VaultEvent *event,
                                    unsigned boards, VaultBoardLayout *layout);

/**
 * @brief Decode a canonical layout including order and history retention.
 * @param text NUL-terminated MENU or BOARD value.
 * @param[out] layout Caller-owned layout, unchanged on failure.
 * @return One for a valid spelling that round-trips exactly.
 */
int vault_layout_parse(const char *text, VaultBoardLayout *layout);

/**
 * @brief Encode a validated layout for a snapshot or canonical comparison.
 * @param[out] text Caller-owned buffer. Ignore the contents on failure.
 * @param layout Board type, order and retention count.
 * @return One for complete NUL-terminated output.
 */
int vault_layout_format(char text[VAULT_LAYOUT_SIZE], const VaultBoardLayout *layout);

/** Multipart i/j/k records. Only the joined text must be valid UTF-8. */
enum { VAULT_GUIDE_LIVE_BYTES = 240, VAULT_GUIDE_COPY_BYTES = 236 };
/** Select the historical live or snapshot fragment boundary. */
typedef enum { VAULT_GUIDE_LIVE, VAULT_GUIDE_SNAPSHOT } VaultGuideFormat;

/** Initially zeroed. A nonzero board requires continuation or commit before EOF. */
typedef struct {
    /** Board ID while assembling a guide, zero between guides. */
    uint32_t board;
    /** Announced byte length. */
    size_t expected;
    /** Bytes assembled so far. */
    size_t used;
    /** Partial text that may end inside a UTF-8 character. */
    char body[VAULT_GUIDE_BYTES + 1];
    /** Actor from the start record. */
    char actor[80];
} VaultGuideReader;

/**
 * @brief Check a complete guide after joining its fragments.
 * @param text NUL-terminated guide. Tabs and line breaks are allowed.
 * @return One for bounded plain UTF-8, including an empty guide.
 */
int vault_guide_valid(const char *text);

/**
 * @brief Apply a decoded guide event for a checked board.
 * @param[in,out] reader Initially zeroed. A nonzero board at end of input is incomplete.
 * @param event Start, fragment or commit with a validated actor and board ID.
 * @param[out] output Receives the full text only on a successful commit.
 * @return One for an accepted step. Only a commit validates the joined UTF-8.
 */
int vault_guide_read(VaultGuideReader *reader, const VaultEvent *event,
                     char output[VAULT_GUIDE_BYTES + 1]);

/**
 * @brief Choose the next fragment of a previously validated guide.
 * @param value Borrowed pointer to the remaining text.
 * @param remaining Number of unconsumed bytes, excluding NUL.
 * @param format Live edits preserve UTF-8 boundaries. Snapshots may split a character.
 * @return Fragment size in bytes, at most 240 for live edits or 236 for snapshots.
 */
size_t vault_guide_fragment(const char *value, size_t remaining, VaultGuideFormat format);
#endif
