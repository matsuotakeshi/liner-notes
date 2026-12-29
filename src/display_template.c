#include "display_template.h"
#include "terminal_pager.h"
#include "utf8_scalar.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    int parent, condition, alternative;
} DisplayBranch;

typedef struct {
    const DisplayValue *values;
    size_t count;
    DisplayCapabilities caps;
    char *output;
    size_t capacity, used;
    DisplayError *error;
    DisplayBranch branches[DISPLAY_CONDITION_DEPTH];
    unsigned depth, line, column;
    int visible, attributes;
    const char *required;
} DisplayParser;

static int fail(DisplayParser *parser, const char *message) {
    if (parser->output && parser->capacity) {
        parser->output[0] = 0;
    }
    if (parser->error) {
        *parser->error = (DisplayError){parser->line, message};
    }
    return 0;
}

static int append(DisplayParser *parser, const char *text, size_t size) {
    if (!parser->visible || !parser->output) {
        return 1;
    }
    if (size >= parser->capacity - parser->used) {
        return fail(parser, "expanded output limit exceeded");
    }
    memcpy(parser->output + parser->used, text, size);
    parser->used += size;
    return 1;
}

static int append_text(DisplayParser *parser, const char *text, size_t size) {
    if (!parser->output || !parser->visible) {
        return 1;
    }
    while (size) {
        size_t n;
        unsigned cells = terminal_cell_width((const unsigned char *)text, size, &n);
        if (parser->caps.width && parser->column && cells &&
            (parser->column >= parser->caps.width || cells > parser->caps.width - parser->column)) {
            if (!append(parser, "\r\n", 2)) {
                return 0;
            }
            parser->column = 0;
        }
        if (!append(parser, text, n)) {
            return 0;
        }
        parser->column += cells;
        text += n;
        size -= n;
    }
    return 1;
}

static int equals(const char *p, size_t size, const char *key) {
    return strlen(key) == size && !memcmp(key, p, size);
}

static const DisplayValue *field(DisplayParser *parser, const char *p, size_t size) {
    for (size_t i = 0; i < parser->count; i++) {
        if (equals(p, size, parser->values[i].name)) {
            return &parser->values[i];
        }
    }
    return NULL;
}

static int unsafe(unsigned cp) {
    return cp < 32 || (cp >= 127 && cp <= 159) || (cp >= 0x202a && cp <= 0x202e) ||
           (cp >= 0x2066 && cp <= 0x2069) || cp == 0x2028 || cp == 0x2029;
}

enum { MAX_LAYOUT_WIDTH = 240 };

/* Keep a syntactically valid zero distinct from malformed input for diagnostics. */
static int width_digits(const char *text, size_t size, unsigned *out) {
    if (!size || size > 3) {
        return 0;
    }
    unsigned value = 0;
    for (size_t i = 0; i < size; i++) {
        if (text[i] < '0' || text[i] > '9') {
            return 0;
        }
        value = value * 10 + (unsigned)(text[i] - '0');
    }
    *out = value;
    return 1;
}

static int spaces(DisplayParser *parser, unsigned count, char byte) {
    char padding[MAX_LAYOUT_WIDTH];
    memset(padding, byte, count);
    return append_text(parser, padding, count);
}

typedef struct {
    unsigned width;
    char alignment;
} FieldFormat;

/* Parse the format even for hidden fields. Do not read their values. */
static int field_format(DisplayParser *parser, const char *format, size_t size,
                        DisplayValueType type, FieldFormat *out) {
    if (size < 2 || size > 4 || !memchr("LRC0", format[0], 4)) {
        return fail(parser, "invalid field format");
    }
    unsigned width;
    if (!width_digits(format + 1, size - 1, &width)) {
        return fail(parser, "invalid field width");
    }
    if (!width || width > MAX_LAYOUT_WIDTH || (format[0] == '0' && type != DISPLAY_NUMBER)) {
        return fail(parser, "field width or padding is invalid");
    }
    *out = (FieldFormat){width, format[0]};
    return 1;
}

/* Each replacement consumes at least one byte, so the checked source
 * length bounds the destination even for malformed UTF-8. */
static size_t copy_field_text(char *safe, const char *text, size_t bytes) {
    size_t used = 0;
    while (bytes) {
        unsigned cp;
        size_t n = utf8_scalar((const unsigned char *)text, bytes, &cp);
        if (!n || unsafe(cp)) {
            safe[used++] = '?';
            if (!n) {
                n = 1;
            }
        } else {
            memcpy(safe + used, text, n);
            used += n;
        }
        text += n;
        bytes -= n;
    }
    return used;
}

static int render_field(DisplayParser *parser, const DisplayValue *value, FieldFormat format) {
    char safe[DISPLAY_SOURCE_MAX + 1];
    size_t used = 0;
    if (value->type == DISPLAY_NUMBER) {
        int n = snprintf(safe, sizeof(safe), "%" PRIu64, value->value.number);
        if (n < 0 || (size_t)n >= sizeof(safe)) {
            return fail(parser, "could not format number");
        }
        used = (size_t)n;
    } else if (value->value.text) {
        size_t bytes = strlen(value->value.text);
        if (bytes > DISPLAY_SOURCE_MAX) {
            return fail(parser, "field value limit exceeded");
        }
        used = copy_field_text(safe, value->value.text, bytes);
    }
    if (format.width && value->type == DISPLAY_TEXT) {
        used = terminal_cells_prefix(safe, used, format.width);
    }
    safe[used] = 0;
    unsigned cells = format.width ? terminal_text_width(safe) : 0;
    unsigned padding = format.width > cells ? format.width - cells : 0;
    unsigned left = format.alignment == 'C' ? padding / 2 : format.alignment == 'L' ? 0 : padding;
    return spaces(parser, left, format.alignment == '0' ? '0' : ' ') &&
           append_text(parser, safe, used) && spaces(parser, padding - left, ' ');
}

static int field_value(DisplayParser *parser, const char *text, size_t size) {
    const char *sep = memchr(text, ':', size);
    size_t namesize = sep ? (size_t)(sep - text) : size;
    const DisplayValue *value = field(parser, text, namesize);
    if (!value || value->type == DISPLAY_FLAG) {
        return fail(parser, "unknown text or number field");
    }
    if (parser->required && !parser->depth && !sep && !strcmp(value->name, parser->required)) {
        parser->required = NULL;
    }
    FieldFormat format = {0, 'L'};
    if (sep && !field_format(parser, sep + 1, size - namesize - 1, value->type, &format)) {
        return 0;
    }
    if (!parser->output || !parser->visible) {
        return 1;
    }
    return render_field(parser, value, format);
}

/* Position the next item by cell offset, or give it a line of its own. */
static int column_break(DisplayParser *parser, const char *text, size_t size) {
    const char *sep = memchr(text, ':', size);
    size_t offset_size = sep ? (size_t)(sep - text) : size;
    unsigned offset, minimum;
    if (!width_digits(text, offset_size, &offset) || !offset || offset > MAX_LAYOUT_WIDTH / 2) {
        return fail(parser, "invalid column offset or minimum width");
    }
    minimum = 2 * offset;
    if (sep && (!width_digits(sep + 1, size - offset_size - 1, &minimum) || minimum <= offset ||
                minimum > MAX_LAYOUT_WIDTH)) {
        return fail(parser, "invalid column offset or minimum width");
    }
    if (!parser->output || !parser->visible || !parser->column) {
        return 1;
    }
    if (parser->column < offset && (!parser->caps.width || parser->caps.width >= minimum)) {
        return spaces(parser, offset - parser->column, ' ');
    }
    parser->column = 0;
    return append(parser, "\r\n", 2);
}

int display_style_role(const char *name, size_t size) {
    static const char *const roles[] = {"TITLE", "ACCENT", "WARNING"};
    for (int i = 0; i < DISPLAY_STYLE_COUNT; i++) {
        if (equals(name, size, roles[i])) {
            return i;
        }
    }
    return -1;
}

static int color(DisplayParser *parser, unsigned code) {
    if (!code || parser->caps.ansi != DISPLAY_ANSI_FULL || !parser->visible ||
        (parser->caps.palette && parser->caps.palette->monochrome)) {
        return 1;
    }
    char escape[10];
    int n = snprintf(escape, sizeof(escape), "\033[%um", code);
    if (n < 0 || (size_t)n >= sizeof(escape)) {
        return fail(parser, "could not format color");
    }
    parser->attributes = 1;
    return append(parser, escape, (size_t)n);
}

typedef enum {
    EFFECT_RESET,
    EFFECT_BOLD,
    EFFECT_ATTRIBUTE,
    EFFECT_CLEAR,
    EFFECT_ERASE_LINE
} AnsiEffect;

/* Apply capability checks before changing either the column or the reset obligation. */
static int emit_ansi(DisplayParser *parser, AnsiEffect effect, const char *escape) {
    if (!parser->caps.ansi || !parser->visible) {
        return 1;
    }
    if (parser->caps.ansi == DISPLAY_ANSI_BOLD_ONLY && effect != EFFECT_BOLD &&
        !(effect == EFFECT_RESET && parser->attributes)) {
        return 1;
    }
    switch (effect) {
    case EFFECT_RESET:
        if (!parser->attributes && parser->caps.palette && parser->caps.palette->monochrome) {
            return 1;
        }
        parser->attributes = 0;
        break;
    case EFFECT_BOLD:
    case EFFECT_ATTRIBUTE:
        parser->attributes = 1;
        break;
    case EFFECT_CLEAR:
        parser->column = 0;
        break;
    case EFFECT_ERASE_LINE:
        break;
    }
    return append(parser, escape, strlen(escape));
}

static int ansi_control(DisplayParser *parser, const char *key, size_t size) {
    static const struct {
        const char *name, *escape;
        AnsiEffect effect;
    } ansi[] = {
        {"RESET", "\033[0m", EFFECT_RESET},           {"BOLD", "\033[1m", EFFECT_BOLD},
        {"UNDERLINE", "\033[4m", EFFECT_ATTRIBUTE},   {"BLINK", "\033[5m", EFFECT_ATTRIBUTE},
        {"REVERSE", "\033[7m", EFFECT_ATTRIBUTE},     {"CLEAR", "\033[2J\033[H", EFFECT_CLEAR},
        {"ERASE_LINE", "\033[2K", EFFECT_ERASE_LINE},
    };
    for (size_t i = 0; i < sizeof(ansi) / sizeof(*ansi); i++) {
        if (equals(key, size, ansi[i].name)) {
            return emit_ansi(parser, ansi[i].effect, ansi[i].escape);
        }
    }
    static const char *const colors[] = {"BLACK", "RED",     "GREEN", "YELLOW",
                                         "BLUE",  "MAGENTA", "CYAN",  "WHITE"};
    if (size > 3 && (!memcmp(key, "FG:", 3) || !memcmp(key, "BG:", 3))) {
        int bright = key[3] == '+';
        for (unsigned i = 0; i < sizeof(colors) / sizeof(*colors); i++) {
            if (!equals(key + 3 + bright, size - 3 - (size_t)bright, colors[i])) {
                continue;
            }
            unsigned base = key[0] == 'F' ? 30 : 40;
            return color(parser, base + i + (bright ? 60 : 0));
        }
    }
    return fail(parser, "unknown control macro");
}

/* Check the schema even in hidden branches. Validation has no runtime values. */
static int begin_condition(DisplayParser *parser, const char *name, size_t length) {
    const DisplayValue *flag = field(parser, name, length);
    if (!flag || flag->type != DISPLAY_FLAG) {
        return fail(parser, "unknown condition flag");
    }
    if (parser->depth == DISPLAY_CONDITION_DEPTH) {
        return fail(parser, "conditions nested too deeply");
    }
    int condition = parser->output && flag->value.flag != 0;
    parser->branches[parser->depth++] = (DisplayBranch){parser->visible, condition, 0};
    parser->visible = parser->visible && condition;
    return 1;
}

/* ELSE switches within the parent visibility, ENDIF restores it and pops the frame. */
static int advance_condition(DisplayParser *parser, int alternative) {
    if (!parser->depth) {
        return fail(parser, "condition terminator without IF");
    }
    DisplayBranch *branch = &parser->branches[parser->depth - 1];
    if (alternative) {
        if (branch->alternative) {
            return fail(parser, "duplicate ELSE");
        }
        branch->alternative = 1;
        parser->visible = branch->parent && !branch->condition;
    } else {
        parser->visible = branch->parent;
        parser->depth--;
    }
    return 1;
}

static int control(DisplayParser *parser, const char *key, size_t size) {
    if (size > 6 && !memcmp(key, "STYLE ", 6)) {
        int role = display_style_role(key + 6, size - 6);
        if (role < 0) {
            return fail(parser, "unknown style role");
        }
        return color(parser, parser->caps.palette ? parser->caps.palette->foreground[role] : 0);
    }
    if (size >= 4 && !memcmp(key, "COL ", 4)) {
        return column_break(parser, key + 4, size - 4);
    }
    if (equals(key, size, "RULE")) {
        unsigned width = parser->caps.width ? parser->caps.width : 79;
        if (width > 99) {
            width = 99;
        }
        return parser->column >= width || spaces(parser, width - parser->column, '-');
    }
    if (size > 3 && !memcmp(key, "IF ", 3)) {
        return begin_condition(parser, key + 3, size - 3);
    }
    int alternative = equals(key, size, "ELSE");
    if (alternative || equals(key, size, "ENDIF")) {
        return advance_condition(parser, alternative);
    }
    if (equals(key, size, "BELL")) {
        return !parser->caps.bell || append(parser, "\a", 1);
    }
    return ansi_control(parser, key, size);
}

/* Called at an unescaped @ or ${ opener. Return a pointer past the macro or NULL. */
static const char *parse_macro(DisplayParser *parser, const char *p, size_t remaining) {
    int is_control = *p == '@';
    size_t start = is_control ? 1 : 2;
    const char *close = memchr(p + start, is_control ? '@' : '}', remaining - start);
    if (!close || memchr(p, '\r', (size_t)(close - p)) || memchr(p, '\n', (size_t)(close - p))) {
        fail(parser, "unclosed macro");
        return NULL;
    }
    size_t size = (size_t)(close - p) - start;
    int ok = is_control ? control(parser, p + start, size) : field_value(parser, p + start, size);
    return ok ? close + 1 : NULL;
}

static int finish_template(DisplayParser *parser) {
    if (parser->depth) {
        return fail(parser, "missing ENDIF");
    }
    if (parser->required) {
        return fail(parser, "missing unconditional unformatted required field");
    }
    if (parser->attributes && !append(parser, "\033[0m", 4)) {
        return 0;
    }
    if (parser->output) {
        parser->output[parser->used] = 0;
    }
    return 1;
}

/** Source line numbers advance even in hidden branches. A soft wrap is not
 * a source line. Validate every literal scalar before consulting visibility. */
static const char *parse_literal(DisplayParser *parser, const char *p, size_t remaining) {
    if (*p == '\r' || *p == '\n') {
        if (!append(parser, "\r\n", 2)) {
            return NULL;
        }
        if (parser->visible) {
            parser->column = 0;
        }
        parser->line++;
        return p + (*p == '\r' && remaining >= 2 && p[1] == '\n' ? 2 : 1);
    }
    unsigned cp;
    size_t n = utf8_scalar((const unsigned char *)p, remaining, &cp);
    if (!n) {
        fail(parser, "invalid UTF-8");
        return NULL;
    }
    if (unsafe(cp)) {
        fail(parser, "literal control character is not allowed");
        return NULL;
    }
    return append_text(parser, p, n) ? p + n : NULL;
}

static int parse(DisplayParser *parser, const char *p, size_t length) {
    if (parser->error) {
        *parser->error = (DisplayError){0, NULL};
    }
    if (length > DISPLAY_SOURCE_MAX) {
        return fail(parser, "template size limit exceeded");
    }
    const char *end = p + length;
    if (length >= 3 && !memcmp(p, "\xef\xbb\xbf", 3)) {
        p += 3;
    }
    while (p < end) {
        size_t remaining = (size_t)(end - p);
        if ((*p == '$' || *p == '@') && remaining >= 2 && p[1] == *p) {
            p = append_text(parser, p, 1) ? p + 2 : NULL;
        } else if (*p == '@' || (*p == '$' && remaining >= 2 && p[1] == '{')) {
            p = parse_macro(parser, p, remaining);
        } else {
            p = parse_literal(parser, p, remaining);
        }
        if (!p) {
            return 0;
        }
    }
    return finish_template(parser);
}

int display_template_validate(const char *text, size_t length, const DisplayValue *schema,
                              size_t count, DisplayError *error) {
    return display_template_validate_required(text, length, schema, count, NULL, error);
}

int display_template_validate_required(const char *text, size_t length, const DisplayValue *schema,
                                       size_t count, const char *required, DisplayError *error) {
    DisplayParser parser = {.values = schema,
                            .count = count,
                            .error = error,
                            .line = 1,
                            .visible = 1,
                            .required = required};
    return parse(&parser, text, length);
}

int display_template_render(const char *text, size_t length, const DisplayValue *values,
                            size_t count, DisplayCapabilities caps, char *output, size_t capacity,
                            DisplayError *error) {
    DisplayParser parser = {.values = values,
                            .count = count,
                            .caps = caps,
                            .output = output,
                            .capacity =
                                capacity > DISPLAY_OUTPUT_MAX ? DISPLAY_OUTPUT_MAX : capacity,
                            .error = error,
                            .line = 1,
                            .visible = 1};
    if (!output || !capacity) {
        return fail(&parser, "output buffer unavailable");
    }
    if (parser.caps.width && parser.caps.width < 2) {
        parser.caps.width = 2;
    }
    return parse(&parser, text, length);
}
