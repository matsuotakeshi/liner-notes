/**
 * @file vault_policy.h
 * @brief Vault limits and board rules without journal, catalog or authentication dependencies.
 */
#ifndef LINER_VAULT_POLICY_H
#define LINER_VAULT_POLICY_H

#include "vault_types.h"

/** Effective file, journal and byte limits after parsing the site configuration. */
typedef struct {
    /** Highest allocatable file number. */
    uint32_t files;
    /** Maximum records including outstanding outcomes. */
    uint32_t events;
    /** Maximum stored and reserved bytes. */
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

/**
 * @brief Check the persistent ID range independently of site quotas.
 * @param id Candidate journal identifier.
 * @return One for IDs from 1 through VAULT_ID_MAX.
 */
int vault_file_id_valid(uint32_t id);

/** Initialize highest with the last journal ID and bytes with zero. */
typedef struct {
    /** Largest file number encountered so far. */
    uint32_t highest;
    /** Measured bytes plus unsatisfied reservations. */
    uint64_t bytes;
} VaultUsage;

/**
 * @brief Count a measured payload and track the highest file ID.
 * @param[in,out] usage Accumulator initially seeded with the last journal ID and zero bytes.
 * @param number Previously validated file ID.
 * @param bytes Measured length, including bytes already covered by a reservation.
 * @return One on success. Overflow leaves both fields unchanged.
 */
int vault_usage_payload(VaultUsage *usage, uint32_t number, uint64_t bytes);

/**
 * @brief Count only the part of an upload reservation still missing on disk.
 * @param[in,out] usage Accumulator including the measured payloads.
 * @param reserved Total promised bytes.
 * @param bin Bytes already counted for the published file.
 * @param part Bytes already counted for the partial file.
 * @return One if covered or charged successfully. Overflow leaves usage unchanged.
 */
int vault_usage_reservation(VaultUsage *usage, uint32_t reserved, uint64_t bin, uint64_t part);

/**
 * @brief Check file number and payload capacity without reserving either.
 * @param quota Validated limits with zero settings expanded to their maxima.
 * @param usage Highest ID and total bytes including outstanding reservations.
 * @param size Requested payload bytes.
 * @param[out] id Receives the next ID on success only.
 * @return One if both limits permit the request. Check journal capacity separately.
 */
int vault_quota_next(const VaultQuota *quota, const VaultUsage *usage, uint32_t size, uint32_t *id);

/** One board rule with an explicit refusal, minimum level and required groups. */
typedef struct {
    /** Nonzero rejects the request regardless of claims. */
    int deny;
    /** Minimum allowed level. */
    unsigned level;
    /** All required group bits. */
    uint32_t groups[4];
} VaultAcl;

/** Retain the spelling used for audit, display and idempotent updates. */
typedef struct {
    /** Relative path or an empty root. */
    char name[VAULT_CATEGORY_BYTES + 1];
    /** Original read rule. */
    char read[65];
    /** Original upload rule. */
    char upload[65];
    /** Decoded read rule. */
    VaultAcl read_acl;
    /** Decoded upload rule. */
    VaultAcl upload_acl;
} VaultPolicy;

/**
 * @brief Validate plain single-line UTF-8 without changing the field.
 * @param text Borrowed NUL-terminated field.
 * @param maximum Byte limit excluding the terminator.
 * @param allow_empty Nonzero to accept an empty field.
 * @return One for allowed text within the bound. Missing text is invalid.
 */
int vault_text_valid(const char *text, size_t maximum, int allow_empty);

/** Publisher label in stored records, excluding the terminator. */
enum { VAULT_PUBLISHER_BYTES = 79 };

/** Values are the existing single-byte journal actions. */
typedef enum {
    VAULT_EDIT_DESCRIPTION = 'E',
    VAULT_EDIT_NAME = 'N',
    VAULT_EDIT_OWNER = 'O',
    VAULT_EDIT_ASCII = 'T'
} VaultProperty;

/**
 * @brief Check a file edit using the same rules for live writes and replay.
 * @param kind Journal property selector.
 * @param value Borrowed NUL-terminated replacement. NULL is invalid.
 * @return One for a recognized property and an admissible value.
 */
int vault_property_valid(VaultProperty kind, const char *value);

/**
 * @brief Check legacy category text without interpreting it as a board path.
 * @param value Borrowed NUL-terminated field. Empty denotes the root.
 * @return One for bounded single-line text other than the reserved dash.
 */
int vault_category_valid(const char *value);

/**
 * @brief Check one filename component.
 * @param name Borrowed NUL-terminated name.
 * @return One for a valid component excluding dot entries, path separators and colons.
 */
int vault_file_name_valid(const char *name);

/**
 * @brief Apply the shared text rules for new and replayed entries.
 * @param name Single filename component.
 * @param description Plain description, possibly empty.
 * @param publisher Nonempty publisher label.
 * @return One if all three fields pass. The caller checks the ID, size and board.
 */
int vault_entry_text_valid(const char *name, const char *description, const char *publisher);

/**
 * @brief Validate a relative vault board path without consulting the catalog.
 * @param name Borrowed NUL-terminated path. Only the root has an empty name.
 * @return One for the root or a valid sequence of slash-separated components.
 */
int vault_board_path_valid(const char *name);

/**
 * @brief Decode a B event without looking up its parent or granting access.
 * @param text Borrowed, NUL-terminated event payload.
 * @param out Caller-owned value, unchanged on rejection.
 * @return One if the name and both independent rules are valid.
 */
int vault_policy_parse(const char *text, VaultPolicy *out);

/**
 * @brief Encode a validated board policy using the original rule spellings.
 * @param[out] text Caller-owned event payload buffer.
 * @param name Board path up to 48 bytes. The empty root is encoded as a dash.
 * @param read Read rule up to 64 bytes.
 * @param upload Upload rule up to 64 bytes.
 */
void vault_policy_format(char text[VAULT_EVENT_TEXT_BYTES + 1], const char *name, const char *read,
                         const char *upload);

/**
 * @brief Match one rule. The caller checks ancestor policies and capabilities.
 * @param acl Parsed read or upload rule.
 * @param principal Borrowed level and group claims from the provider.
 * @return One if the rule permits the level and all required groups are present.
 */
int vault_acl_allows(const VaultAcl *acl, const Principal *principal);

#endif
