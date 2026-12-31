#ifndef LINER_DISPLAY_TEMPLATE_H
#define LINER_DISPLAY_TEMPLATE_H

/** @file
 * @brief Validate UTF-8 templates and render borrowed, typed fields into caller storage.
 */
#include <stddef.h>
#include <stdint.h>

/** Source bytes, output bytes including NUL, and maximum conditional nesting. */
enum { DISPLAY_SOURCE_MAX = 16384, DISPLAY_OUTPUT_MAX = 32768, DISPLAY_CONDITION_DEPTH = 8 };

/** Select the active value member. Only flags are valid as conditions. */
typedef enum { DISPLAY_TEXT, DISPLAY_NUMBER, DISPLAY_FLAG } DisplayValueType;

/** Field names and text are borrowed for a single call. */
typedef struct {
    const char *name;      /**< NUL-terminated field name, matched exactly. */
    DisplayValueType type; /**< Determines how the template can use the field. */
    union {
        const char *text; /**< Untrusted single-line text, or NULL for empty. */
        uint64_t number;  /**< Unsigned decimal field. */
        int flag;         /**< Nonzero selects the true branch. */
    } value;              /**< Ignored during schema validation. */
} DisplayValue;

/** Palette indices for named styles. */
typedef enum {
    DISPLAY_STYLE_TITLE,
    DISPLAY_STYLE_ACCENT,
    DISPLAY_STYLE_WARNING,
    DISPLAY_STYLE_COUNT
} DisplayStyle;

/** Foreground choices for one rendering operation. */
typedef struct {
    unsigned char foreground[DISPLAY_STYLE_COUNT]; /**< SGR codes, zero to omit. */
    int monochrome; /**< Suppress foreground and background colors. */
} DisplayPalette;

/** Terminal attribute modes. The bell is independent of the ANSI mode. */
enum { DISPLAY_ANSI_OFF, DISPLAY_ANSI_FULL, DISPLAY_ANSI_BOLD_ONLY };

/** Capabilities of the receiving terminal. */
typedef struct {
    int ansi;       /**< Terminal attribute mode. */
    int bell;       /**< Nonzero permits the bell directive. */
    unsigned width; /**< Cells per line. Zero keeps template breaks, one becomes two. */
    const DisplayPalette *palette; /**< Borrowed palette, or NULL to omit named colors. */
} DisplayCapabilities;

/** @brief Resolve a case-sensitive style name.
 * @param[in] name Borrowed byte span, no terminator required.
 * @param[in] size Length of the name in bytes.
 * @return A DisplayStyle index or -1 for an unknown name.
 */
int display_style_role(const char *name, size_t size);

/** First failure in the source. A successful call clears both fields. */
typedef struct {
    unsigned line;       /**< One-based source line, excluding soft wraps. */
    const char *message; /**< Borrowed static diagnostic or NULL on success. */
} DisplayError;

/** @brief Check syntax, field types and both branches without rendering.
 * @param[in] text Source bytes, including any UTF-8 BOM.
 * @param[in] length Source length in bytes, excluding any terminator.
 * @param[in] schema Field names and types, or NULL for zero fields.
 * @param[in] count Number of schema entries.
 * @param[out] error Optional diagnostic.
 * @return One if valid, zero on failure. Output size is checked during rendering.
 */
int display_template_validate(const char *text, size_t length, const DisplayValue *schema,
                              size_t count, DisplayError *error);

/** @brief Validate a notice that must include an unabridged field.
 * @param[in] text Source bytes.
 * @param[in] length Source length in bytes, excluding any terminator.
 * @param[in] schema Field names and types, or NULL for zero fields.
 * @param[in] count Number of schema entries.
 * @param[in] required NUL-terminated field name or NULL for ordinary validation.
 * @param[out] error Optional diagnostic.
 * @return One if valid and any required field occurs outside all conditions
 * without a format specifier, zero otherwise.
 */
int display_template_validate_required(const char *text, size_t length, const DisplayValue *schema,
                                       size_t count, const char *required, DisplayError *error);

/** @brief Render a complete string including any final attribute reset.
 * @param[in] text Source bytes.
 * @param[in] length Source length in bytes, excluding any terminator.
 * @param[in] values Borrowed fields or NULL for zero fields. Text is never parsed as a template.
 * @param[in] count Number of supplied fields.
 * @param[in] caps Terminal capabilities.
 * @param[out] output Destination separate from the input data.
 * @param[in] capacity Writable bytes including NUL, capped at DISPLAY_OUTPUT_MAX.
 * @param[out] error Optional diagnostic.
 * @return One on success or zero on failure. Failure clears the first byte
 * if output is non-NULL and capacity is positive.
 */
int display_template_render(const char *text, size_t length, const DisplayValue *values,
                            size_t count, DisplayCapabilities caps, char *output, size_t capacity,
                            DisplayError *error);

#endif
