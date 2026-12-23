/**
 * @file vault_policy.c
 * @brief Vault quotas, text constraints, board policy grammar and per-rule decisions.
 */
#include "vault_policy.h"
#include "group_bits.h"
#include "utf8_plain.h"
#include <stdio.h>
#include <string.h>

int vault_quota_apply(const char *line, VaultQuota *quota, unsigned *seen) {
    enum { QUOTA_FILES = 1, QUOTA_BYTES = 2, QUOTA_EVENTS = 4 };
    unsigned field;
    const char *value = strchr(line, '=');
    if (!value || !value[1]) {
        return 0;
    }
    if (!strncmp(line, "max_files=", sizeof("max_files=") - 1)) {
        field = QUOTA_FILES;
    } else if (!strncmp(line, "max_bytes=", sizeof("max_bytes=") - 1)) {
        field = QUOTA_BYTES;
    } else if (!strncmp(line, "max_events=", sizeof("max_events=") - 1)) {
        field = QUOTA_EVENTS;
    } else {
        return 0;
    }
    if (*seen & field) {
        return 0;
    }
    uint64_t n = 0;
    uint64_t maximum = field == QUOTA_BYTES ? UINT64_MAX : VAULT_ID_MAX;
    for (const char *c = value + 1; *c; c++) {
        if (*c < '0' || *c > '9' || n > (maximum - (unsigned)(*c - '0')) / 10) {
            return 0;
        }
        n = n * 10 + (unsigned)(*c - '0');
    }
    *seen |= field;
    if (field == QUOTA_FILES) {
        quota->files = n ? (uint32_t)n : VAULT_ID_MAX;
    } else if (field == QUOTA_EVENTS) {
        quota->events = n ? (uint32_t)n : VAULT_ID_MAX;
    } else {
        quota->bytes = n ? n : UINT64_MAX;
    }
    return 1;
}

int vault_quota_events(uint32_t limit, uint32_t recorded, unsigned active, size_t additional) {
    uint64_t used = (uint64_t)recorded + active;
    return used <= limit && additional <= limit - used;
}

int vault_file_id_valid(uint32_t id) {
    return id && id <= VAULT_ID_MAX;
}

static int add_bytes(VaultUsage *usage, uint64_t bytes) {
    if (bytes > UINT64_MAX - usage->bytes) {
        return 0;
    }
    usage->bytes += bytes;
    return 1;
}

int vault_usage_payload(VaultUsage *usage, uint32_t number, uint64_t bytes) {
    if (!add_bytes(usage, bytes)) {
        return 0;
    }
    if (number > usage->highest) {
        usage->highest = number;
    }
    return 1;
}

int vault_usage_reservation(VaultUsage *usage, uint32_t reserved, uint64_t bin, uint64_t part) {
    if (bin >= reserved || part >= reserved - bin) {
        return 1;
    }
    return add_bytes(usage, reserved - bin - part);
}

int vault_quota_next(const VaultQuota *quota, const VaultUsage *usage, uint32_t size,
                     uint32_t *id) {
    if (usage->highest >= quota->files || usage->bytes > quota->bytes ||
        size > quota->bytes - usage->bytes) {
        return 0;
    }
    *id = usage->highest + 1;
    return 1;
}

int vault_text_valid(const char *text, size_t maximum, int allow_empty) {
    size_t size = strlen(text);
    return size <= maximum && (allow_empty || size) &&
           utf8_plain_valid(text, size, UTF8_SINGLE_LINE);
}

int vault_file_name_valid(const char *name) {
    return vault_text_valid(name, VAULT_NAME_BYTES, 0) && strcmp(name, ".") && strcmp(name, "..") &&
           !strpbrk(name, "/\\:");
}

int vault_property_valid(VaultProperty kind, const char *value) {
    if (!value) {
        return 0;
    }
    switch (kind) {
    case VAULT_EDIT_DESCRIPTION:
        return vault_text_valid(value, VAULT_DESCRIPTION_BYTES, 1);
    case VAULT_EDIT_NAME:
        return vault_file_name_valid(value);
    case VAULT_EDIT_OWNER:
        return vault_text_valid(value, VAULT_PUBLISHER_BYTES, 0);
    case VAULT_EDIT_ASCII:
        return !strcmp(value, "0") || !strcmp(value, "1");
    }
    return 0;
}

int vault_category_valid(const char *value) {
    return vault_text_valid(value, VAULT_CATEGORY_BYTES, 1) && strcmp(value, "-");
}

/* New entries do not have a file ID yet. Journal replay checks the stored
 * ID and size separately before accepting these same text fields. */
int vault_entry_text_valid(const char *name, const char *description, const char *publisher) {
    return vault_file_name_valid(name) &&
           vault_property_valid(VAULT_EDIT_DESCRIPTION, description) &&
           vault_property_valid(VAULT_EDIT_OWNER, publisher);
}

int vault_board_path_valid(const char *name) {
    if (!vault_text_valid(name, VAULT_CATEGORY_BYTES, 1) || !strcmp(name, "-") ||
        strpbrk(name, "|\\:\t")) {
        return 0;
    }
    if (!*name) {
        return 1;
    }
    const char *part = name;
    for (;;) {
        size_t length = strcspn(part, "/");
        if (!length || (length == 1 && *part == '.') || (length == 2 && !memcmp(part, "..", 2))) {
            return 0;
        }
        if (!part[length]) {
            return 1;
        }
        part += length + 1;
    }
}

/* A rule may contain padded numbers, but never more than three digits. */
static int parse_number(const char **cursor, unsigned *value) {
    const char *start = *cursor;
    const char *end = start;
    unsigned number = 0;
    while (*end >= '0' && *end <= '9') {
        if (end - start == 3) {
            return 0;
        }
        number = number * 10 + (unsigned)(*end++ - '0');
    }
    if (end == start || number > 100) {
        return 0;
    }
    *cursor = end;
    *value = number;
    return 1;
}

static int parse_acl(const char *text, VaultAcl *acl) {
    *acl = (VaultAcl){0};
    if (!strcmp(text, "all") || !strcmp(text, "member")) {
        return 1;
    }
    if (!strcmp(text, "none")) {
        acl->deny = 1;
        return 1;
    }
    int has_level = 0;
    const char *cursor = text;
    for (;;) {
        char kind = *cursor;
        if (kind != 'l' && kind != 'g') {
            return 0;
        }
        cursor++;
        unsigned number;
        if (!parse_number(&cursor, &number)) {
            return 0;
        }
        if (kind == 'l') {
            if (has_level || number > 5) {
                return 0;
            }
            has_level = 1;
            acl->level = number;
        } else if (!group_bits_insert(acl->groups, number)) {
            return 0;
        }
        if (!*cursor) {
            return 1;
        }
        if (*cursor++ != '+') {
            return 0;
        }
    }
}

int vault_policy_parse(const char *text, VaultPolicy *out) {
    char copy[VAULT_EVENT_TEXT_BYTES + 1];
    if (strlen(text) >= sizeof(copy)) {
        return 0;
    }
    strcpy(copy, text);
    char *read = strchr(copy, '|');
    if (!read) {
        return 0;
    }
    *read++ = 0;
    char *upload = strchr(read, '|');
    if (!upload) {
        return 0;
    }
    *upload++ = 0;
    const char *name = !strcmp(copy, "-") ? "" : copy;
    VaultPolicy policy = {0};
    if (!vault_board_path_valid(name) || strlen(read) >= sizeof(policy.read) ||
        strlen(upload) >= sizeof(policy.upload) || !parse_acl(read, &policy.read_acl) ||
        !parse_acl(upload, &policy.upload_acl)) {
        return 0;
    }
    strcpy(policy.name, name);
    strcpy(policy.read, read);
    strcpy(policy.upload, upload);
    *out = policy;
    return 1;
}

void vault_policy_format(char text[VAULT_EVENT_TEXT_BYTES + 1], const char *name, const char *read,
                         const char *upload) {
    snprintf(text, VAULT_EVENT_TEXT_BYTES + 1, "%s|%s|%s", *name ? name : "-", read, upload);
}

int vault_acl_allows(const VaultAcl *acl, const Principal *principal) {
    if (acl->deny || principal->level > 5 || principal->level < acl->level) {
        return 0;
    }
    for (unsigned i = 0; i < 4; i++) {
        uint32_t word = i ? principal->group_high[i - 1] : principal->groups;
        if ((word & acl->groups[i]) != acl->groups[i]) {
            return 0;
        }
    }
    return 1;
}
