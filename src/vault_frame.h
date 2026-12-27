#ifndef LINER_VAULT_FRAME_H
#define LINER_VAULT_FRAME_H

/** @file
 * @brief LNVLT001 byte layout shared by native journals and SQLite streams.
 * A file entry embeds its content hash. Every record also has a trailing checksum.
 */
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

#endif
