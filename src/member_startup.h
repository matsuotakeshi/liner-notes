#ifndef LINER_MEMBER_STARTUP_H
#define LINER_MEMBER_STARTUP_H

/** @file
 * @brief Process-wide member settings applied before starting the worker.
 * This interface does not grant access to member records or authentication.
 */
#include "registration_policy.h"

extern int members_rtbbs_policy;
void members_registration(int mode); /* MEMBER_REGISTRATION_* */
void members_registration_form(int enabled);
void members_id_mode(int automatic);

/** Validate and copy the ID format or first login. Return zero on rejection. */
int members_id_format(const char *prefix, unsigned digits);
int members_first_id(const char *name);

/** Borrow the administrator's allowlist path for the worker lifetime.
 * NULL disables public key login. Keys refer to immutable numeric member IDs.
 */
void members_keys_path(const char *path);

#endif
