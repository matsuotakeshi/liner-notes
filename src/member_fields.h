#ifndef LINER_MEMBER_FIELDS_H
#define LINER_MEMBER_FIELDS_H
#include <stdint.h>
/** @file
 * @brief Stable profile fields shared by registration, account updates and replay.
 * String parameters are borrowed for one call. Validation does not authorize access.
 */
#define PROFILE_FIELDS 13 /**< Number of keys selectable by name. */
#define PROFILE_BUFFER 13 /**< Private buffer index immediately after the form fields. */

/** Selected indices in the persistent field table. */
enum {
    PROFILE_FIELD_HANDLE = 0,    /**< Public handle. */
    PROFILE_FIELD_BIO = 1,       /**< Multiline biography. */
    PROFILE_FIELD_CONTACT = 6,   /**< Contact text. */
    PROFILE_FIELD_BIRTHDAY = 8,  /**< Calendar date, eligible for month/day visibility. */
    PROFILE_FIELD_REAL_NAME = 9, /**< Real name. */
    PROFILE_FIELD_ADDRESS = 11   /**< Postal address. */
};

/**
 * @brief Look up a persistent field name.
 * @param field Stored field index.
 * @return Borrowed static key, or BUFFER for any index outside the form.
 * @see profile_field
 */
const char *profile_key(unsigned field);

/**
 * @brief Look up a field selectable by name.
 * @param key Exact, NUL-terminated uppercase form key.
 * @return Zero-based index, or -1 for unknown keys including BUFFER.
 */
int profile_field(const char *key);

/**
 * @brief Check the field's UTF-8 byte limit, line rules and date syntax.
 * @param field Form index or PROFILE_BUFFER.
 * @param text NUL-terminated value. Empty text clears any valid field.
 * @return Nonzero for a valid value. Nonempty birthdays require a Gregorian date
 *         in YYYY-MM-DD form with a year from 1900 through 9999.
 */
int profile_text_valid(unsigned field, const char *text);

/** Exact ASCII keyword spelling expected by a form or protocol. */
typedef enum {
    PROFILE_UPPER, /**< Uppercase. */
    PROFILE_LOWER  /**< Lowercase. */
} ProfileSpelling;

/**
 * @brief Parse a visibility keyword without deciding who may set or see a field.
 * @param text Borrowed, NUL-terminated keyword with no surrounding whitespace.
 * @param spelling Exact ASCII case required by the caller.
 * @param[out] mode Receives the stored value on success only.
 * @return 1 for an exact match, 0 otherwise. Field restrictions are checked separately.
 */
int profile_visibility_parse(const char *text, ProfileSpelling spelling, uint32_t *mode);

/**
 * @brief Check a visibility value against the persistent field table.
 * @param field Form index. The private buffer has no visibility setting.
 * @param mode Stored value from profile_visibility_parse().
 * @return Nonzero if the pair is valid. Handles require MEMBERS and only
 *         birthdays accept MONTHDAY. The caller must authorize the change.
 * @see profile_visibility_parse
 */
int profile_visibility_valid(unsigned field, unsigned mode);

/** Application note slots in storage order. */
typedef enum {
    APPLICATION_FROM_BBS,  /**< FROMBBS field. */
    APPLICATION_SYSOP_NOTE /**< Note for the operator. */
} ApplicationNoteField;

/** Owned application fields. Use the slot's presence flag before reading its value. */
typedef struct {
    unsigned char present[2]; /**< Per-slot presence flags. */
    char values[2][321];      /**< Space for 320 bytes and a terminating NUL per slot. */
} ApplicationNotes;
#endif
