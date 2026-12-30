#ifndef APPLICATION_REPOSITORY_H
#define APPLICATION_REPOSITORY_H

/** @file
 * @brief Private application notes on the single board worker.
 * Member Core authorizes review. Registration saves notes after creating
 * the account. No connection or input pointer is retained.
 */
#include "member_fields.h"

/**
 * @brief Copy the applicant's private notes after the caller has authorized access.
 * @param[in] user Stored account number in the inclusive range 1..MEMBER_MAX.
 * @param[out] out Caller-owned copy. Presence flags distinguish absent from empty.
 * @return One on a complete read, even with no rows. Zero on invalid input,
 *         invalid rows or storage failure. A supplied output is cleared on failure.
 */
int application_repository_load(uint32_t user, ApplicationNotes *out);

/**
 * @brief Insert or replace one application field on the worker's settings connection.
 * @param[in] user Stored account number in the inclusive range 1..MEMBER_MAX.
 * @param[in] field Origin BBS or private note to the system operator.
 * @param[in] value Borrowed NUL-terminated text of at most 320 bytes, valid until return.
 * @return One if the statement completed, zero for invalid input or storage failure.
 * @note This statement does not roll back an earlier account creation or note.
 */
int application_repository_save(uint32_t user, ApplicationNoteField field, const char *value);
#endif
