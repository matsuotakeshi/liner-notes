#ifndef LINER_MEMBER_FIELDS_H
#define LINER_MEMBER_FIELDS_H
#include <stdint.h>
/* Values, field names and input validation shared by forms and the account service. */
#define PROFILE_FIELDS 13
#define PROFILE_BUFFER 13
/** Borrow the stable field name. Non-form indices map to BUFFER. */
const char *profile_key(unsigned field);
/** Return the exact form key's index, or -1 for unknown keys including BUFFER. */
int profile_field(const char *key);
/** Check a NUL-terminated profile or buffer value. Empty values clear valid fields. */
int profile_text_valid(unsigned field, const char *text);
typedef enum { APPLICATION_FROM_BBS, APPLICATION_SYSOP_NOTE } ApplicationNoteField;
typedef struct {
    unsigned char present[2];
    char values[2][321];
} ApplicationNotes;
#endif
