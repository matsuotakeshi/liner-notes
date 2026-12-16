#ifndef APPLICATION_REPOSITORY_H
#define APPLICATION_REPOSITORY_H
#include "member_fields.h"

/* Internal single-owner board store, not a UI/transport API. Core authorizes
 * application review; registration persists notes only after account creation.
 * No connection or input pointer is retained. Missing and present-empty notes
 * are distinct. load clears its owned output on any failed/partial read.
 * Existing applications table and its transaction/sync behavior are retained. */
int application_repository_load(uint32_t user, ApplicationNotes *out);
int application_repository_save(uint32_t user, ApplicationNoteField field, const char *value);
#endif
