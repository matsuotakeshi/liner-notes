/**
 * @file vault_record.c
 * @brief Canonical byte layout shared by live vault writes, replay and compaction.
 */
#include "vault_record.h"
#include "record_bytes.h"
#include "vault_policy.h"
#include <openssl/evp.h>
#include <string.h>

enum { PAYLOAD_BYTES = 608, CHECKSUM_BYTES = 32 };
_Static_assert(PAYLOAD_BYTES + CHECKSUM_BYTES == VAULT_RECORD_BYTES, "LNVLT001 record size");

uint32_t vault_record_id(const unsigned char row[VAULT_RECORD_BYTES]) {
    return record_get32(row + 4);
}

static int checksum(const unsigned char *row, unsigned char out[CHECKSUM_BYTES]) {
    unsigned length = 0;
    return EVP_Digest(row, PAYLOAD_BYTES, out, &length, EVP_sha256(), NULL) == 1 &&
           length == CHECKSUM_BYTES;
}

int vault_record_seal(unsigned char row[VAULT_RECORD_BYTES]) {
    return checksum(row, row + PAYLOAD_BYTES);
}

static int valid_checksum(const unsigned char row[VAULT_RECORD_BYTES]) {
    unsigned char sum[CHECKSUM_BYTES];
    return checksum(row, sum) && !memcmp(sum, row + PAYLOAD_BYTES, CHECKSUM_BYTES);
}

void vault_record_entry(unsigned char row[VAULT_RECORD_BYTES], const VaultEntry *e, char kind) {
    memset(row, 0, VAULT_RECORD_BYTES);
    row[0] = (unsigned char)kind;
    record_put32(row + 4, e->id);
    record_put32(row + 8, e->size);
    record_put64(row + 12, e->created);
    memcpy(row + 20, e->sha256, 32);
    record_put32(row + 52, (uint32_t)strlen(e->name));
    record_put32(row + 56, (uint32_t)strlen(e->description));
    memcpy(row + 60, e->name, strlen(e->name));
    memcpy(row + 188, e->description, strlen(e->description));
    memcpy(row + 444, e->publisher, strlen(e->publisher));
    record_put32(row + 524, (uint32_t)strlen(e->publisher));
    if (kind == 'a' || kind == 'r') {
        record_put32(row + 528, (uint32_t)strlen(e->category));
        memcpy(row + 532, e->category, strlen(e->category));
    }
}

int vault_record_read_entry(const unsigned char row[VAULT_RECORD_BYTES], VaultEntry *e) {
    unsigned char canonical[VAULT_RECORD_BYTES];
    uint32_t n = record_get32(row + 52), d = record_get32(row + 56), p = record_get32(row + 524);
    if (n > 100 || d > 240 || p > 79 || !valid_checksum(row)) {
        return 0;
    }
    memset(e, 0, sizeof(*e));
    e->id = vault_record_id(row);
    e->size = record_get32(row + 8);
    e->created = record_get64(row + 12);
    memcpy(e->sha256, row + 20, 32);
    memcpy(e->name, row + 60, n);
    memcpy(e->description, row + 188, d);
    memcpy(e->publisher, row + 444, p);
    if (row[0] == 'a' || row[0] == 'r') {
        uint32_t c = record_get32(row + 528);
        if (c > VAULT_CATEGORY_BYTES) {
            return 0;
        }
        memcpy(e->category, row + 532, c);
        if (!vault_board_path_valid(e->category)) {
            return 0;
        }
    }
    if (!e->id || e->id > VAULT_ID_MAX || e->size > VAULT_MAX_BYTES ||
        !vault_entry_text_valid(e->name, e->description, e->publisher)) {
        return 0;
    }
    vault_record_entry(canonical, e, (char)row[0]);
    return !memcmp(row, canonical, PAYLOAD_BYTES);
}

void vault_record_event(unsigned char row[VAULT_RECORD_BYTES], const VaultEvent *e) {
    memset(row, 0, VAULT_RECORD_BYTES);
    row[0] = (unsigned char)e->action;
    record_put32(row + 4, e->file);
    record_put64(row + 8, e->at);
    record_put32(row + 16, (uint32_t)strlen(e->actor));
    record_put32(row + 20, (uint32_t)strlen(e->after));
    memcpy(row + 24, e->actor, strlen(e->actor));
    memcpy(row + 104, e->after, strlen(e->after));
}

/** Decode into a zero-initialized event. Re-encoding rejects embedded NULs and stray padding. */
int vault_record_read_event(const unsigned char row[VAULT_RECORD_BYTES], VaultEvent *event,
                            uint32_t limit) {
    unsigned char canonical[VAULT_RECORD_BYTES];
    uint32_t actor = record_get32(row + 16), value = record_get32(row + 20);
    if (actor > 79 || value > limit || value >= sizeof(event->after) || !valid_checksum(row)) {
        return 0;
    }
    event->file = vault_record_id(row);
    event->at = record_get64(row + 8);
    memcpy(event->actor, row + 24, actor);
    memcpy(event->after, row + 104, value);
    if (!vault_text_valid(event->actor, 79, 0)) {
        return 0;
    }
    vault_record_event(canonical, event);
    return !memcmp(canonical, row, PAYLOAD_BYTES);
}
