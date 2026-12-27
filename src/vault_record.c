/**
 * @file vault_record.c
 * @brief Canonical byte layout shared by live vault writes, replay and compaction.
 */
#include "vault_record.h"
#include "utf8_scalar.h"
#include "decimal_input.h"
#include "record_bytes.h"
#include "vault_policy.h"
#include "vault_checksum.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(sizeof(((VaultEntry *)0)->sha256) == VAULT_FILE_HASH_BYTES, "file digest size");

int vault_index_size_valid(int64_t bytes) {
    if (bytes < VAULT_HEADER_BYTES) {
        return 0;
    }
    int64_t payload = bytes - VAULT_HEADER_BYTES;
    return payload <= (int64_t)VAULT_ID_MAX * VAULT_RECORD_BYTES &&
           payload % VAULT_RECORD_BYTES == 0;
}

/** Peek at the ID before decoding. Only a validated record may change the index. */
static uint32_t vault_record_id(const unsigned char row[VAULT_RECORD_BYTES]) {
    return record_get32(row + VAULT_ID_OFFSET);
}

int vault_record_seal(unsigned char row[VAULT_RECORD_BYTES]) {
    return vault_frame_checksum(row, row + VAULT_PAYLOAD_BYTES);
}

unsigned char vault_record_action(const unsigned char row[VAULT_RECORD_BYTES]) {
    if (row[0] == 'r') {
        return 'R';
    }
    if (row[0] == 'a') {
        return 'A';
    }
    return row[0];
}

size_t vault_record_slots(const unsigned char row[VAULT_RECORD_BYTES], unsigned active) {
    unsigned char action = vault_record_action(row);
    if (active && (action == 'P' || action == 'X')) {
        return 0;
    }
    return action == 'R' ? VAULT_UPLOAD_EVENTS : VAULT_SINGLE_EVENT;
}

size_t vault_metadata_slots(char kind, const char *value) {
    if (kind != 'i') {
        return 1;
    }
    /* Reserve length and commit plus one slot per historical 236-byte chunk.
     * The live writer may consume fewer slots. */
    return 2 + (strlen(value) + VAULT_GUIDE_COPY_BYTES - 1) / VAULT_GUIDE_COPY_BYTES;
}

/** Native writers and replay use terminated strings. SQL supplies counted bytes. */
static void encode_text(unsigned char *row, VaultField index, const char *text) {
    vault_frame_put_text(row, &vault_text_fields[index], text, strlen(text));
}

/* Canonical validation must preserve the tag read from disk, including D and
 * lowercase records with an empty path. Only new records choose a tag. */
static void encode_entry(unsigned char row[VAULT_RECORD_BYTES], const VaultEntry *e,
                         unsigned char tag) {
    memset(row, 0, VAULT_RECORD_BYTES);
    row[0] = tag;
    record_put32(row + VAULT_ID_OFFSET, e->id);
    record_put32(row + VAULT_SIZE_OFFSET, e->size);
    record_put64(row + VAULT_FILE_TIME_OFFSET, e->created);
    memcpy(row + VAULT_FILE_HASH_OFFSET, e->sha256, VAULT_FILE_HASH_BYTES);
    encode_text(row, VAULT_FIELD_NAME, e->name);
    encode_text(row, VAULT_FIELD_DESCRIPTION, e->description);
    encode_text(row, VAULT_FIELD_PUBLISHER, e->publisher);
    if (vault_frame_has_category(tag)) {
        encode_text(row, VAULT_FIELD_CATEGORY, e->category);
    }
}

void vault_record_entry(unsigned char row[VAULT_RECORD_BYTES], const VaultEntry *e,
                        VaultEntryKind kind) {
    unsigned char tag;
    if (kind == VAULT_RESERVATION) {
        tag = *e->category ? 'r' : 'R';
    } else {
        tag = *e->category ? 'a' : 'A';
    }
    encode_entry(row, e, tag);
}

int vault_record_read_entry(const unsigned char row[VAULT_RECORD_BYTES], VaultEntry *e) {
    unsigned char canonical[VAULT_RECORD_BYTES];
    uint32_t n = vault_frame_length(row, VAULT_FIELD_NAME);
    uint32_t d = vault_frame_length(row, VAULT_FIELD_DESCRIPTION);
    uint32_t p = vault_frame_length(row, VAULT_FIELD_PUBLISHER);
    if (n > VAULT_NAME_BYTES || d > VAULT_DESCRIPTION_BYTES || p > VAULT_PUBLISHER_BYTES ||
        !vault_frame_checksum_valid(row)) {
        return 0;
    }
    memset(e, 0, sizeof(*e));
    e->id = vault_record_id(row);
    e->size = record_get32(row + VAULT_SIZE_OFFSET);
    e->created = record_get64(row + VAULT_FILE_TIME_OFFSET);
    memcpy(e->sha256, row + VAULT_FILE_HASH_OFFSET, VAULT_FILE_HASH_BYTES);
    memcpy(e->name, vault_frame_text(row, VAULT_FIELD_NAME), n);
    memcpy(e->description, vault_frame_text(row, VAULT_FIELD_DESCRIPTION), d);
    memcpy(e->publisher, vault_frame_text(row, VAULT_FIELD_PUBLISHER), p);
    if (vault_frame_has_category(row[0])) {
        uint32_t c = vault_frame_length(row, VAULT_FIELD_CATEGORY);
        if (c > VAULT_CATEGORY_BYTES) {
            return 0;
        }
        memcpy(e->category, vault_frame_text(row, VAULT_FIELD_CATEGORY), c);
        if (!vault_board_path_valid(e->category)) {
            return 0;
        }
    }
    if (!vault_file_id_valid(e->id) || e->size > VAULT_MAX_BYTES ||
        !vault_entry_text_valid(e->name, e->description, e->publisher)) {
        return 0;
    }
    encode_entry(canonical, e, row[0]);
    return !memcmp(row, canonical, VAULT_PAYLOAD_BYTES);
}

void vault_record_event(unsigned char row[VAULT_RECORD_BYTES], const VaultEvent *e) {
    memset(row, 0, VAULT_RECORD_BYTES);
    row[0] = (unsigned char)e->action;
    record_put32(row + VAULT_ID_OFFSET, e->file);
    record_put64(row + VAULT_EVENT_TIME_OFFSET, e->at);
    encode_text(row, VAULT_FIELD_ACTOR, e->actor);
    encode_text(row, VAULT_FIELD_TEXT, e->after);
}

/** Decode into a zero-initialized event. Re-encoding rejects embedded NULs and stray padding. */
static int read_event(const unsigned char row[VAULT_RECORD_BYTES], VaultEvent *event,
                      uint32_t limit) {
    unsigned char canonical[VAULT_RECORD_BYTES];
    uint32_t actor = vault_frame_length(row, VAULT_FIELD_ACTOR);
    uint32_t value = vault_frame_length(row, VAULT_FIELD_TEXT);
    if (actor > 79 || value > limit || value >= sizeof(event->after) ||
        !vault_frame_checksum_valid(row)) {
        return 0;
    }
    event->file = vault_record_id(row);
    event->at = record_get64(row + VAULT_EVENT_TIME_OFFSET);
    memcpy(event->actor, vault_frame_text(row, VAULT_FIELD_ACTOR), actor);
    memcpy(event->after, vault_frame_text(row, VAULT_FIELD_TEXT), value);
    if (!vault_text_valid(event->actor, 79, 0)) {
        return 0;
    }
    vault_record_event(canonical, event);
    return !memcmp(canonical, row, VAULT_PAYLOAD_BYTES);
}

int vault_record_read_file_event(const unsigned char row[VAULT_RECORD_BYTES], VaultEvent *event,
                                 uint32_t last) {
    uint32_t limit = VAULT_CATEGORY_BYTES;
    int property = 1;
    switch (event->action) {
    case VAULT_EDIT_DESCRIPTION:
        limit = VAULT_DESCRIPTION_BYTES;
        break;
    case VAULT_EDIT_OWNER:
        limit = VAULT_PUBLISHER_BYTES;
        break;
    case VAULT_EDIT_NAME:
        limit = VAULT_NAME_BYTES;
        break;
    case VAULT_EDIT_ASCII:
        /* The legacy envelope uses the category limit even for a single flag. */
        break;
    case 'C':
    case 'H':
    case 'P':
    case 'X':
    case 'S':
    case 'F':
    case 'Q':
        property = 0;
        break;
    default:
        return 0;
    }
    if (!read_event(row, event, limit) || !event->file || event->file > last) {
        return 0;
    }
    if (property) {
        return vault_property_valid((VaultProperty)event->action, event->after);
    }
    return vault_category_valid(event->after);
}

int vault_layout_format(char text[VAULT_LAYOUT_SIZE], const VaultBoardLayout *layout) {
    int n = snprintf(text, VAULT_LAYOUT_SIZE, "%s %" PRIu32 " %" PRIu32,
                     layout->menu ? "MENU" : "BOARD", layout->order, layout->keep);
    return n >= 0 && n < VAULT_LAYOUT_SIZE;
}

int vault_layout_parse(const char *text, VaultBoardLayout *layout) {
    enum { MAX_DOWNLOAD_HISTORY = 1000000 };
    VaultBoardLayout parsed = {0};
    const char *order;
    if (!strncmp(text, "MENU ", 5)) {
        parsed.menu = 1;
        order = text + 5;
    } else if (!strncmp(text, "BOARD ", 6)) {
        order = text + 6;
    } else {
        return 0;
    }
    const char *end = decimal_prefix(order, 0, UINT32_MAX, &parsed.order);
    if (!end || *end != ' ') {
        return 0;
    }
    end = decimal_prefix(end + 1, 0, MAX_DOWNLOAD_HISTORY, &parsed.keep);
    if (!end || *end) {
        return 0;
    }
    char canonical[VAULT_LAYOUT_SIZE];
    if (!vault_layout_format(canonical, &parsed) || strcmp(text, canonical)) {
        return 0;
    }
    *layout = parsed;
    return 1;
}

int vault_board_metadata_valid(char kind, const char *value, VaultBoardLayout *layout) {
    switch (kind) {
    case 'n':
        return vault_text_valid(value, VAULT_BOARD_DISPLAY_BYTES, 1);
    case 'o':
        return vault_text_valid(value, VAULT_BOARD_SIGOP_BYTES, 1);
    case 'v':
        return vault_layout_parse(value, layout) && vault_text_valid(value, 100, 1);
    case 'p':
        return vault_text_valid(value, VAULT_BOARD_PASSWORD_BYTES, 1);
    case 'i':
        return vault_guide_valid(value);
    default:
        return 0;
    }
}

int vault_record_read_catalog_event(const unsigned char row[VAULT_RECORD_BYTES], VaultEvent *event,
                                    unsigned boards, VaultBoardLayout *layout) {
    uint32_t id = vault_record_id(row);
    int valid_target = event->action == 'B' ? id == 0 : id && id <= boards;
    if (!valid_target || !read_event(row, event, VAULT_EVENT_TEXT_BYTES)) {
        return 0;
    }
    const char *value = event->after;
    switch (event->action) {
    case 'B':
        /* The catalog must resolve the policy name and its parent before insertion. */
        return 1;
    case 'i':
    case 'j':
    case 'k':
        /* An individual guide fragment need not be valid UTF-8. */
        return 1;
    case 'p':
        /* Replay preserves the legacy fixed-width pair or an empty reset. */
        return !*value || (strlen(value) == VAULT_BOARD_PASSWORD_BYTES && value[32] == ' ');
    default:
        return vault_board_metadata_valid(event->action, value, layout);
    }
}

_Static_assert(VAULT_GUIDE_LIVE_BYTES + 1 <= sizeof(((VaultEvent *)0)->after), "guide payload");
_Static_assert(VAULT_GUIDE_COPY_BYTES <= VAULT_GUIDE_LIVE_BYTES, "guide copy buffer");

int vault_guide_valid(const char *s) {
    size_t n = strlen(s);
    if (n > VAULT_GUIDE_BYTES) {
        return 0;
    }
    char copy[VAULT_GUIDE_BYTES + 1];
    memcpy(copy, s, n + 1);
    for (size_t i = 0; i < n; i++) {
        if (copy[i] == '\r' || copy[i] == '\n' || copy[i] == '\t') {
            copy[i] = ' ';
        }
    }
    return vault_text_valid(copy, VAULT_GUIDE_BYTES, 1);
}

static int guide_begin(VaultGuideReader *reader, const VaultEvent *event) {
    char *end;
    unsigned long size = strtoul(event->after, &end, 10);
    if (reader->board || !event->file || !*event->after || *end || size > VAULT_GUIDE_BYTES) {
        return 0;
    }
    reader->board = event->file;
    reader->expected = (size_t)size;
    reader->used = 0;
    reader->body[0] = 0;
    strcpy(reader->actor, event->actor);
    return 1;
}

static int guide_append(VaultGuideReader *reader, const char *value) {
    size_t n = strlen(value);
    if (!n || n > reader->expected - reader->used) {
        return 0;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)value[i];
        if ((c < 32 && !strchr("\r\n\t", c)) || c == 127) {
            return 0;
        }
    }
    memcpy(reader->body + reader->used, value, n + 1);
    reader->used += n;
    return 1;
}

int vault_guide_read(VaultGuideReader *reader, const VaultEvent *event,
                     char output[VAULT_GUIDE_BYTES + 1]) {
    if (event->action == 'i') {
        return guide_begin(reader, event);
    }
    if (!reader->board || event->file != reader->board || strcmp(reader->actor, event->actor)) {
        return 0;
    }
    if (event->action == 'j') {
        return guide_append(reader, event->after);
    }
    if (event->action != 'k' || *event->after || reader->used != reader->expected ||
        !vault_guide_valid(reader->body)) {
        return 0;
    }
    memcpy(output, reader->body, reader->used + 1);
    reader->board = 0;
    return 1;
}

/** Preserve the two historical fragment boundaries. Live edits avoid splitting
 * a UTF-8 character. Offline copies use fixed 236-byte fragments, validated
 * together on replay. The input is a previously validated complete guide.
 */
size_t vault_guide_fragment(const char *value, size_t remaining, VaultGuideFormat format) {
    if (format == VAULT_GUIDE_SNAPSHOT) {
        return remaining > VAULT_GUIDE_COPY_BYTES ? VAULT_GUIDE_COPY_BYTES : remaining;
    }
    return utf8_prefix_bytes(value, remaining, VAULT_GUIDE_LIVE_BYTES);
}
