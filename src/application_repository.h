#ifndef APPLICATION_REPOSITORY_H
#define APPLICATION_REPOSITORY_H

/** @file
 * @brief Private application notes on the single board worker.
 * Member Core authorizes review. Registration saves notes after creating
 * the account. No connection or input pointer is retained.
 */
#include "member_fields.h"

/** Copy all notes for one applicant, distinguishing absent from empty.
 * Return 1 on success. Clear the entire output on any failed or partial read. */
int application_repository_load(uint32_t user, ApplicationNotes *out);

/** Save one field on the worker's settings connection. Return 1 on success.
 * Each write keeps its existing transaction boundary. */
int application_repository_save(uint32_t user, ApplicationNoteField field, const char *value);
#endif
