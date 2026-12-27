#ifndef LINER_VAULT_FRAME_H
#define LINER_VAULT_FRAME_H

/** @file
 * @brief LNVLT001 byte layout shared by native journals and SQLite streams.
 * A file entry embeds its content hash. Every record also has a trailing checksum.
 */
#include "record_bytes.h"
#include <string.h>

#define VAULT_INDEX_MAGIC "LNVLT001"
enum {
    VAULT_HEADER_BYTES = sizeof(VAULT_INDEX_MAGIC) - 1,
    VAULT_RECORD_BYTES = 640,
    VAULT_PAYLOAD_BYTES = 608,
    VAULT_CHECKSUM_BYTES = 32,
    VAULT_ID_OFFSET = 4,
    VAULT_SIZE_OFFSET = 8,
    VAULT_FILE_TIME_OFFSET = 12,
    VAULT_FILE_HASH_OFFSET = 20,
    VAULT_FILE_HASH_BYTES = 32,
    VAULT_EVENT_TIME_OFFSET = 8
};

_Static_assert(VAULT_PAYLOAD_BYTES + VAULT_CHECKSUM_BYTES == VAULT_RECORD_BYTES,
               "LNVLT001 record size");

/** Only the lowercase entry tags carry a category, including an empty path. */
static inline int vault_frame_has_category(unsigned char tag) {
    return tag == 'a' || tag == 'r';
}

/** Legacy D hides an existing entry but carries the complete file layout. */
static inline int vault_frame_is_entry(unsigned char tag) {
    return tag == 'A' || tag == 'D' || tag == 'R' || vault_frame_has_category(tag);
}

/* File entries and other events use overlapping parts of the same record.
 * Only lowercase entries carry a category. The field indices follow the six SQL text columns. */
typedef struct {
    unsigned length_at;
    unsigned text_at;
    unsigned limit;
    enum { VAULT_FILE_TEXT, VAULT_PATH_TEXT, VAULT_EVENT_TEXT } use;
} VaultTextField;

typedef enum {
    VAULT_FIELD_NAME,
    VAULT_FIELD_DESCRIPTION,
    VAULT_FIELD_PUBLISHER,
    VAULT_FIELD_CATEGORY,
    VAULT_FIELD_ACTOR,
    VAULT_FIELD_TEXT,
} VaultField;

static const VaultTextField vault_text_fields[] = {
    [VAULT_FIELD_NAME] = {52, 60, 100, VAULT_FILE_TEXT},
    [VAULT_FIELD_DESCRIPTION] = {56, 188, 240, VAULT_FILE_TEXT},
    [VAULT_FIELD_PUBLISHER] = {524, 444, 79, VAULT_FILE_TEXT},
    [VAULT_FIELD_CATEGORY] = {528, 532, 48, VAULT_PATH_TEXT},
    [VAULT_FIELD_ACTOR] = {16, 24, 79, VAULT_EVENT_TEXT},
    [VAULT_FIELD_TEXT] = {20, 104, 240, VAULT_EVENT_TEXT},
};

/** Copy a validated field into a zeroed record. Lengths count bytes without the NUL. */
static inline void vault_frame_put_text(unsigned char *row, const VaultTextField *field,
                                        const void *text, size_t bytes) {
    record_put32(row + field->length_at, (uint32_t)bytes);
    memcpy(row + field->text_at, text, bytes);
}

static inline uint32_t vault_frame_length(const unsigned char *row, VaultField index) {
    return record_get32(row + vault_text_fields[index].length_at);
}

/** Borrow the field start. Validate the recorded length before reading any bytes. */
static inline const unsigned char *vault_frame_text(const unsigned char *row, VaultField index) {
    return row + vault_text_fields[index].text_at;
}

#endif
