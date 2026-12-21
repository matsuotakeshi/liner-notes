/**
 * @file vault_record.h
 * @brief Private LNVLT001 entry and event records. No repository or file access.
 */
#ifndef LINER_VAULT_RECORD_H
#define LINER_VAULT_RECORD_H

#include "vault_types.h"

enum { VAULT_RECORD_BYTES = 640 };

/** Peek at the stored ID for routing only. This does not validate the row. */
uint32_t vault_record_id(const unsigned char row[VAULT_RECORD_BYTES]);

/** Encode validated NUL-terminated fields. Only a/r records store the board path. */
void vault_record_entry(unsigned char row[VAULT_RECORD_BYTES], const VaultEntry *entry, char kind);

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
#endif
