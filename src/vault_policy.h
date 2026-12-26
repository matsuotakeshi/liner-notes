/**
 * @file vault_policy.h
 * @brief Vault limits and board rules without journal, catalog or authentication dependencies.
 */
#ifndef LINER_VAULT_POLICY_H
#define LINER_VAULT_POLICY_H

#include "vault_types.h"

typedef struct {
    uint32_t files;
    uint32_t events;
    uint64_t bytes;
} VaultQuota;

/**
 * @brief Apply one limits.conf setting. A zero value removes that quota.
 * @param line Borrowed NUL-terminated assignment without the line ending.
 * @param[in,out] quota Caller-owned limits initialized to the site defaults.
 * @param[in,out] seen Caller-owned field mask, initially zero for each file.
 * @return One on success. Unknown, repeated or invalid fields leave both outputs unchanged.
 */
int vault_quota_apply(const char *line, VaultQuota *quota, unsigned *seen);

/**
 * @brief Check journal capacity including one future outcome per active upload.
 * @param limit Configured maximum for new writes or VAULT_ID_MAX for replay.
 * @param recorded Number of rows already counted.
 * @param active Reservations that still need an outcome.
 * @param additional New rows not already covered by those reservations.
 * @return One if the entire operation fits, including an exact fit.
 */
int vault_quota_events(uint32_t limit, uint32_t recorded, unsigned active, size_t additional);

/** Check the persistent identifier range, independent of local quotas. */
int vault_file_id_valid(uint32_t id);

/* Initialize highest with the last journal ID and bytes with zero. */
typedef struct {
    uint32_t highest;
    uint64_t bytes;
} VaultUsage;

/** Count a measured file with a validated ID. Overflow leaves usage unchanged. */
int vault_usage_payload(VaultUsage *usage, uint32_t number, uint64_t bytes);

/** Add only the missing bytes of one reservation. Overflow leaves usage unchanged. */
int vault_usage_reservation(VaultUsage *usage, uint32_t reserved, uint64_t bin, uint64_t part);

/** Set id only if both the next number and the new payload fit the configured quotas. */
int vault_quota_next(const VaultQuota *quota, const VaultUsage *usage, uint32_t size, uint32_t *id);

typedef struct {
    int deny;
    unsigned level;
    uint32_t groups[4];
} VaultAcl;

/* Retain the spelling used for audit, display and idempotent updates. */
typedef struct {
    char name[VAULT_CATEGORY_BYTES + 1];
    char read[65];
    char upload[65];
    VaultAcl read_acl;
    VaultAcl upload_acl;
} VaultPolicy;

/** Check a NUL-terminated vault field for valid UTF-8, byte length and controls. */
int vault_text_valid(const char *text, size_t maximum, int allow_empty);

/** Byte limits on stored text, excluding the terminator. */
enum { VAULT_NAME_BYTES = 100, VAULT_DESCRIPTION_BYTES = 240, VAULT_PUBLISHER_BYTES = 79 };

/* Values are the existing single-byte journal actions. */
typedef enum {
    VAULT_EDIT_DESCRIPTION = 'E',
    VAULT_EDIT_NAME = 'N',
    VAULT_EDIT_OWNER = 'O',
    VAULT_EDIT_ASCII = 'T'
} VaultProperty;

/** Check a borrowed property value for both live edits and replay. NULL is invalid. */
int vault_property_valid(VaultProperty kind, const char *value);

/** Accept legacy category text, including the empty root but excluding the "-" sentinel. */
int vault_category_valid(const char *value);

/** Check a single vault filename, excluding directory components. */
int vault_file_name_valid(const char *name);

/** Apply the same text rules to new entries and journal replay. */
int vault_entry_text_valid(const char *name, const char *description, const char *publisher);

/** A board name is a relative path. Only the root is empty. */
int vault_board_path_valid(const char *name);

/**
 * @brief Decode a B event without looking up its parent or granting access.
 * @param text Borrowed, NUL-terminated event payload.
 * @param out Caller-owned value, unchanged on rejection.
 * @return One if the name and both independent rules are valid.
 */
int vault_policy_parse(const char *text, VaultPolicy *out);

/** Encode bounded fields (48/64/64 bytes) into a caller-owned event payload. */
void vault_policy_format(char text[VAULT_EVENT_TEXT_BYTES + 1], const char *name, const char *read,
                         const char *upload);

/** Match a single rule against provider claims. The caller checks ancestor rules and grants. */
int vault_acl_allows(const VaultAcl *acl, const Principal *principal);

#endif
