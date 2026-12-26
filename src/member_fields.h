#ifndef LINER_MEMBER_FIELDS_H
#define LINER_MEMBER_FIELDS_H
#include <stdint.h>
/* Values, field names and input validation shared by forms and the account service. */
#define PROFILE_FIELDS 13
#define PROFILE_BUFFER 13
/* Indices in the persistent profile field table (member_fields.c). */
enum {
    PROFILE_FIELD_HANDLE = 0,
    PROFILE_FIELD_BIO = 1,
    PROFILE_FIELD_CONTACT = 6,
    PROFILE_FIELD_BIRTHDAY = 8,
    PROFILE_FIELD_REAL_NAME = 9,
    PROFILE_FIELD_ADDRESS = 11
};

/** Borrow the stable field name. Non-form indices map to BUFFER. */
const char *profile_key(unsigned field);
/** Return the exact form key's index, or -1 for unknown keys including BUFFER. */
int profile_field(const char *key);
/** Check a NUL-terminated profile or buffer value. Empty values clear valid fields. */
int profile_text_valid(unsigned field, const char *text);
typedef enum { PROFILE_UPPER, PROFILE_LOWER } ProfileSpelling;

/**
 * @brief Parse a visibility keyword without deciding who may set or see a field.
 * @param text Borrowed, NUL-terminated keyword with no surrounding whitespace.
 * @param spelling Exact ASCII case required by the caller.
 * @param[out] mode Receives the stored value on success only.
 * @return 1 for an exact match, 0 otherwise. Field restrictions are checked separately.
 */
int profile_visibility_parse(const char *text, ProfileSpelling spelling, uint32_t *mode);
/** Check the field/mode pair only. The caller must still authorize the change. */
int profile_visibility_valid(unsigned field, unsigned mode);
typedef enum { APPLICATION_FROM_BBS, APPLICATION_SYSOP_NOTE } ApplicationNoteField;
typedef struct {
    unsigned char present[2];
    char values[2][321];
} ApplicationNotes;
#endif
