/**
 * @file vault_record.h
 * @brief Private LNVLT001 entry and event records. No repository or file access.
 */
#ifndef LINER_VAULT_RECORD_H
#define LINER_VAULT_RECORD_H

#include "vault_types.h"

/* The journal starts with these bytes, without the string terminator. */
#define VAULT_INDEX_MAGIC "LNVLT001"
enum { VAULT_HEADER_BYTES = sizeof(VAULT_INDEX_MAGIC) - 1, VAULT_RECORD_BYTES = 640 };

/** Accept a header and zero or more whole records within the on-disk sequence range.
 * This checks the length only. The caller verifies the magic and replays each record.
 */
int vault_index_size_valid(int64_t bytes);

/** Peek at the stored ID for routing only. This does not validate the row. */
uint32_t vault_record_id(const unsigned char row[VAULT_RECORD_BYTES]);

typedef enum { VAULT_PUBLICATION, VAULT_RESERVATION } VaultEntryKind;

/** Encode a new entry. Only nonempty board paths select the lowercase variant. */
void vault_record_entry(unsigned char row[VAULT_RECORD_BYTES], const VaultEntry *entry,
                        VaultEntryKind kind);

/** Peek at the audit action for replay and event accounting. Only a/r become
 * A/R. The stored tag is unchanged and the decoder must still validate the row. */
unsigned char vault_record_action(const unsigned char row[VAULT_RECORD_BYTES]);

/** Preflight costs, not on-disk tags. Uploads reserve their outcome.
 * A copy allows for the publication, COPY tag and optional ASCII flag.
 * Each actual write still checks only the slots needed by that record. */
typedef enum {
    VAULT_SINGLE_EVENT = 1,
    VAULT_UPLOAD_EVENTS = 2,
    VAULT_COPY_EVENTS = 3
} VaultEventBudget;

/** Additional journal slots beyond the outcomes already budgeted for active uploads.
 * This only accounts for the record. Replay verifies the matching reservation.
 */
size_t vault_record_slots(const unsigned char row[VAULT_RECORD_BYTES], unsigned active);

/** Preflight a validated board metadata update, including the entire guide if present. */
size_t vault_metadata_slots(char kind, const char *value);

/** Encode an event with a validated actor and payload, leaving the checksum unset. */
void vault_record_event(unsigned char row[VAULT_RECORD_BYTES], const VaultEvent *event);

/** Compute the checksum after the caller has authorized the write and checked capacity. */
int vault_record_seal(unsigned char row[VAULT_RECORD_BYTES]);

/** Decode an entry after the caller has identified its tag. Ignore output on failure. */
int vault_record_read_entry(const unsigned char row[VAULT_RECORD_BYTES], VaultEntry *entry);

/**
 * @brief Validate and decode an event for replay. Ignore output on failure.
 * @param row A complete LNVLT001 record.
 * @param event Zeroed by the caller except for the action and sequence.
 * @param limit Maximum payload bytes allowed by this event type.
 * @return One for a canonical record with a valid actor. The caller validates the payload.
 */
int vault_record_read_event(const unsigned char row[VAULT_RECORD_BYTES], VaultEvent *event,
                            uint32_t limit);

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
    unsigned menu;
    uint32_t order, keep;
} VaultBoardLayout;
enum { VAULT_LAYOUT_SIZE = sizeof("BOARD 4294967295 4294967295") };

enum {
    VAULT_BOARD_DISPLAY_BYTES = 80,
    VAULT_BOARD_SIGOP_BYTES = 79,
    VAULT_BOARD_PASSWORD_BYTES = 97
};

/**
 * @brief Check a complete board metadata request before index lookup.
 * @param kind Metadata selector. Guide fragments are not valid requests.
 * @param value Complete NUL-terminated field, including the entire guide for i.
 * @param layout Receives a parsed layout only for an accepted v field.
 * @return One for valid syntax. The caller checks board state and authority.
 */
int vault_board_metadata_valid(char kind, const char *value, VaultBoardLayout *layout);

/**
 * @brief Decode a board event referencing a previously defined board.
 * @param row Complete LNVLT001 record.
 * @param event Zeroed except for action and sequence. Ignore output on failure.
 * @param boards Number of boards already in the index.
 * @param layout Receives a parsed layout only for a valid v record.
 * @return One for a valid record. The caller must still assemble and validate guides.
 */
int vault_record_read_board_event(const unsigned char row[VAULT_RECORD_BYTES], VaultEvent *event,
                                  unsigned boards, VaultBoardLayout *layout);

/** Decode a canonical layout. Leave the destination unchanged on failure. */
int vault_layout_parse(const char *text, VaultBoardLayout *layout);

/** Encode a validated layout for a snapshot or canonical comparison.
 * Return 1 for complete output. Ignore the buffer on failure.
 */
int vault_layout_format(char text[VAULT_LAYOUT_SIZE], const VaultBoardLayout *layout);

/** Multipart i/j/k records. Only the joined text must be valid UTF-8. */
enum { VAULT_GUIDE_BYTES = 8192, VAULT_GUIDE_LIVE_BYTES = 240, VAULT_GUIDE_COPY_BYTES = 236 };
typedef enum { VAULT_GUIDE_LIVE, VAULT_GUIDE_SNAPSHOT } VaultGuideFormat;

/** Initially zeroed. A nonzero board requires continuation or commit before EOF. */
typedef struct {
    uint32_t board;
    size_t expected, used;
    char body[VAULT_GUIDE_BYTES + 1], actor[80];
} VaultGuideReader;

/** Validate a complete NUL-terminated guide, including embedded tabs and line breaks. */
int vault_guide_valid(const char *text);

/** Consume a decoded guide event for a checked board. Update output only at commit. */
int vault_guide_read(VaultGuideReader *reader, const VaultEvent *event,
                     char output[VAULT_GUIDE_BYTES + 1]);

/** Next record size for a nonempty suffix of an already validated guide. */
size_t vault_guide_fragment(const char *value, size_t remaining, VaultGuideFormat format);
#endif
