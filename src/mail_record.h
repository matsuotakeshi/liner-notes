#ifndef LINER_MAIL_RECORD_H
#define LINER_MAIL_RECORD_H

#include "record_bytes.h"
#include <string.h>

/* LNMAIL01 record sizes belong to the journal, independent of host ABI and
 * station settings. Uppercase tags reserve the full legacy body area. */
enum {
    MAIL_TITLE_OFFSET = 44,
    MAIL_TITLE_BYTES = 80,
    MAIL_BODY_OFFSET = MAIL_TITLE_OFFSET + MAIL_TITLE_BYTES,
    MAIL_ROW_BASE = MAIL_BODY_OFFSET + 4,
    MAIL_LEGACY_BODY = 1024,
    MAIL_LEGACY_ROW = MAIL_ROW_BASE + MAIL_LEGACY_BODY,
    MAIL_RECORD_BODY_MAX = 262144,
    MAIL_RECORD_FILES_MAX = 16,
    MAIL_MAX_ROW = MAIL_ROW_BASE + MAIL_RECORD_BODY_MAX + 4 * MAIL_RECORD_FILES_MAX
};

static inline int mail_record_has_count(unsigned char tag) {
    return tag == 'u' || tag == 'x';
}

/* Only the first three bytes are needed, also present in stored attributes. */
static inline unsigned mail_record_attachment_count(const unsigned char *row) {
    if (mail_record_has_count(row[0])) {
        return row[2];
    }
    return row[0] == 't' || row[0] == 'v';
}

static inline int mail_record_compact(unsigned char tag) {
    return tag && strchr("swrdctvagux", tag) != NULL;
}

/** Measure a compact frame without interpreting its command.
 * @param row Borrowed journal header with at least 36 bytes.
 * @return Total bytes including the checksum, or zero for an excessive length or count.
 */
static inline size_t mail_record_compact_size(const unsigned char *row) {
    uint32_t body = record_get32(row + 32);
    unsigned files = mail_record_attachment_count(row);
    if (body > MAIL_RECORD_BODY_MAX || files > MAIL_RECORD_FILES_MAX) {
        return 0;
    }
    return MAIL_ROW_BASE + body + 4 * files;
}

#endif
