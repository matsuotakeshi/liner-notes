#ifndef LINER_DISPLAY_TEMPLATE_H
#define LINER_DISPLAY_TEMPLATE_H

#include <stddef.h>
#include <stdint.h>

enum { DISPLAY_SOURCE_MAX = 16384, DISPLAY_OUTPUT_MAX = 32768, DISPLAY_CONDITION_DEPTH = 8 };

typedef enum { DISPLAY_TEXT, DISPLAY_NUMBER, DISPLAY_FLAG } DisplayValueType;

typedef struct {
    const char *name;
    DisplayValueType type;
    union {
        const char *text;
        uint64_t number;
        int flag;
    } value;
} DisplayValue;

typedef enum {
    DISPLAY_STYLE_TITLE,
    DISPLAY_STYLE_ACCENT,
    DISPLAY_STYLE_WARNING,
    DISPLAY_STYLE_COUNT
} DisplayStyle;
typedef struct {
    unsigned char foreground[DISPLAY_STYLE_COUNT];
    int monochrome;
} DisplayPalette;

enum { DISPLAY_ANSI_OFF, DISPLAY_ANSI_FULL, DISPLAY_ANSI_BOLD_ONLY };
typedef struct {
    int ansi, bell;
    unsigned width; /* zero keeps the template's line breaks */
    const DisplayPalette *palette;
} DisplayCapabilities;

int display_style_role(const char *name, size_t size);

typedef struct {
    unsigned line;
    const char *message;
} DisplayError;

/* Values are borrowed for this call. Text values are single-line, untrusted data.
 * Validation uses the names and types in the schema, ignoring their values.
 * Render either produces a complete string (including any attribute reset) or
 * clears the output and reports the first error. */
int display_template_validate(const char *, size_t, const DisplayValue *, size_t, DisplayError *);
/* Require an unconditional, unabridged field in critical notices. */
int display_template_validate_required(const char *, size_t, const DisplayValue *, size_t,
                                       const char *, DisplayError *);
int display_template_render(const char *, size_t, const DisplayValue *, size_t, DisplayCapabilities,
                            char *, size_t, DisplayError *);

#endif
