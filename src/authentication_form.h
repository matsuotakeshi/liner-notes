#ifndef AUTHENTICATION_FORM_H
#define AUTHENTICATION_FORM_H
#include "authentication_core.h"

/**
 * @file
 * @brief Adapt the legacy registration body to ordered worker inputs.
 */

/**
 * @brief Storage for a decoded form and all references within it.
 * Keep this object at the same address through the Core call. Each valid
 * legacy entry uses at least five bytes, so the field array covers the byte
 * limit without discarding repeated keys.
 */
typedef struct {
    AuthenticationForm form;                      /**< View referring to this object's fields. */
    AuthenticationField fields[AUTH_FORM_FIELDS]; /**< Entries whose values point into text. */
    char text[AUTH_FORM_BYTES + 1]; /**< Private copy split at separators and newlines. */
} AuthenticationDecodedForm;

/**
 * @brief Decode newline-terminated entries, splitting each on its first vertical bar.
 * @param[in] body Borrowed NUL-terminated text. The empty string is a valid empty form.
 * @param[out] out Required separate storage. A missing or malformed body leaves
 *             form.valid zero even if some fields were decoded. Pass that status
 *             to Core for policy checks and clear the storage after use.
 */
void authentication_form_decode(const char *body, AuthenticationDecodedForm *out);
#endif
