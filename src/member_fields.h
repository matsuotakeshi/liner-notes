#ifndef LINER_MEMBER_FIELDS_H
#define LINER_MEMBER_FIELDS_H
#include <stdint.h>
/* Values, field names and input validation shared by forms and the account service. */
#define PROFILE_FIELDS 13
#define PROFILE_BUFFER 13
const char *profile_key(unsigned);
int profile_field(const char *);
int profile_text_valid(unsigned, const char *);
typedef enum { APPLICATION_FROM_BBS, APPLICATION_SYSOP_NOTE } ApplicationNoteField;
typedef struct {
    unsigned char present[2];
    char values[2][321];
} ApplicationNotes;
#endif
