#ifndef LINER_DISPLAY_TEMPLATE_H
#define LINER_DISPLAY_TEMPLATE_H

#include <stddef.h>
#include <stdint.h>

enum { DISPLAY_SOURCE_MAX=16384, DISPLAY_OUTPUT_MAX=32768, DISPLAY_CONDITION_DEPTH=8 };

typedef enum { DISPLAY_TEXT, DISPLAY_NUMBER, DISPLAY_FLAG } DisplayValueType;

typedef struct {
    const char *name;
    DisplayValueType type;
    union { const char *text; uint64_t number; int flag; } value;
} DisplayValue;

typedef struct {
    int ansi, bell;
    unsigned width; /* zero keeps the template's line breaks */
} DisplayCapabilities;

typedef struct {
    unsigned line;
    const char *message;
} DisplayError;

/* Values are borrowed for this call. Text values are single-line, untrusted data.
 * Validation uses the names and types in the schema, ignoring their values.
 * Render either produces a complete string (including any attribute reset) or
 * clears the output and reports the first error. */
int display_template_validate(const char *,size_t,const DisplayValue *,size_t,DisplayError *);
int display_template_render(const char *,size_t,const DisplayValue *,size_t,
                            DisplayCapabilities,char *,size_t,DisplayError *);

#endif
