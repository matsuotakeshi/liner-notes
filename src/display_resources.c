#define _POSIX_C_SOURCE 200809L
#include "display_resources.h"
#include "display_stock.h"
#include "display_fields.h"
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

enum { MAX_UIS = 16, MAX_CATALOG_BYTES = 1024 * 1024 };

typedef struct {
    char *source;
    size_t length;
} DisplayResource;

typedef struct {
    char code[DISPLAY_LANGUAGE_SIZE];
    int selectable;
} DisplayLanguage;

struct DisplayResources {
    DisplayPalette palettes[DISPLAY_THEME_COUNT];
    size_t ui_count, bytes, language_count;
    const char *uis[MAX_UIS];
    DisplayLanguage languages[DISPLAY_LANGUAGE_MAX];
    DisplayResource *site;
};

/* Private, immutable screen paths in DisplayScreen order. */
#include "display_registry.inc"

static const char *const message_names[] = {
    "LANGUAGE_CHANGED",    "LANGUAGE_ERROR", "LANGUAGE_LIST",  "LANGUAGE_SAVED",
    "LANGUAGE_SAVE_ERROR", "LANGUAGE_LOGIN", "THEME_SELECTED", "THEME_LIST",
    "THEME_ERROR",         "THEME_SAVED",    "THEME_RESET",    "THEME_SAVE_ERROR",
    "ERROR_COMMAND",       "ERROR_LOGIN",    "ERROR_ADMIN",    "ERROR_FEATURE",
#define DISPLAY_GUIDE(name) "GUIDE_" #name,
#include "display_guides.def"
#undef DISPLAY_GUIDE
};
_Static_assert(DISPLAY_SCREEN_COUNT - DISPLAY_LANGUAGE_CHANGED ==
                   sizeof(message_names) / sizeof(*message_names),
               "Message IDs must match their display screens");

static const char *const theme_names[] = {[DISPLAY_THEME_DEFAULT] = "default",
                                          [DISPLAY_THEME_CONTRAST] = "contrast",
                                          [DISPLAY_THEME_MONOCHROME] = "monochrome"};

const char *display_theme_name(DisplayTheme theme) {
    return theme_names[display_theme_valid(theme) ? theme : DISPLAY_THEME_DEFAULT];
}

int display_theme_parse(const char *name, DisplayTheme *theme) {
    for (unsigned i = DISPLAY_THEME_DEFAULT; i < DISPLAY_THEME_COUNT; i++) {
        const char *a = name, *b = theme_names[i];
        while (*a && tolower((unsigned char)*a) == *b) {
            a++;
            b++;
        }
        if (!*a && !*b) {
            *theme = (DisplayTheme)i;
            return 1;
        }
    }
    return 0;
}

static DisplayResource *slot(const DisplayResources *catalog, size_t layer, size_t ui, size_t lang,
                             DisplayScreen screen) {
    size_t index = (layer * (catalog->ui_count + 1) + ui) * catalog->language_count + lang;
    return &catalog->site[index * DISPLAY_SCREEN_COUNT + (size_t)screen];
}

static int ui_name(const char *name) {
    size_t n = strlen(name);
    return n && n <= 31 && strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789-") == n;
}

/* Allocation and teardown use the same two layers and the extra common UI slot. */
static size_t catalog_slot_count(const DisplayResources *catalog) {
    return 2 * (catalog->ui_count + 1) * catalog->language_count * DISPLAY_SCREEN_COUNT;
}

void display_resources_free(DisplayResources *catalog) {
    if (!catalog) {
        return;
    }
    if (catalog->site) {
        size_t count = catalog_slot_count(catalog);
        for (size_t i = 0; i < count; i++) {
            free(catalog->site[i].source);
        }
        free(catalog->site);
    }
    free(catalog);
}

static int resource_error(const char *root, const char *relative, unsigned line,
                          const char *error) {
    fprintf(stderr, "display resources: %s/%s:%u: %s\n", root, relative, line, error);
    return 0;
}

static int valid_root(const char *root) {
#ifdef _WIN32
    DWORD attrs = GetFileAttributesA(root);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) &&
           !(attrs & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    int fd = open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        return 0;
    }
    close(fd);
    return 1;
#endif
}

#ifdef _WIN32
static int read_resource(const char *root, const char *relative, char *bytes, size_t *size) {
    /* Windows is used for local tests too. Disallow traversal through junctions
     * or other reparse points, and rely on the administrator-controlled tree. */
    char path[4096];
    int n = snprintf(path, sizeof(path), "%s/%s", root, relative);
    if (n < 0 || (size_t)n >= sizeof(path)) {
        return -1;
    }
    for (char *p = path + strlen(root);;) {
        char old = *p;
        *p = 0;
        DWORD attrs = GetFileAttributesA(path);
        *p = old;
        if (attrs == INVALID_FILE_ATTRIBUTES) {
            DWORD error = GetLastError();
            return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? 0 : -1;
        }
        if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) ||
            !!(attrs & FILE_ATTRIBUTE_DIRECTORY) != !!old) {
            return -1;
        }
        if (!old) {
            break;
        }
        char *next = strchr(p + 1, '/');
        p = next ? next : path + n;
    }
    FILE *input = fopen(path, "rb");
    if (!input) {
        return -1;
    }
    *size = fread(bytes, 1, DISPLAY_SOURCE_MAX + 1, input);
    int error = ferror(input);
    if (fclose(input)) {
        error = 1;
    }
    return error ? -1 : 1;
}
#else
static int read_resource(const char *root, const char *relative, char *bytes, size_t *size) {
    int parent = open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (parent < 0) {
        return errno == ENOENT ? 0 : -1;
    }
    const char *p = relative;
    const char *slash;
    while ((slash = strchr(p, '/'))) {
        char directory[32];
        size_t n = (size_t)(slash - p);
        if (n >= sizeof(directory)) {
            close(parent);
            return -1;
        }
        memcpy(directory, p, n);
        directory[n] = 0;
        int child = openat(parent, directory, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        int error = errno;
        close(parent);
        if (child < 0) {
            return error == ENOENT ? 0 : -1;
        }
        parent = child;
        p = slash + 1;
    }
    int fd = openat(parent, p, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    int error = errno;
    close(parent);
    if (fd < 0) {
        return error == ENOENT ? 0 : -1;
    }
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size > DISPLAY_SOURCE_MAX) {
        close(fd);
        return -1;
    }
    FILE *input = fdopen(fd, "rb");
    if (!input) {
        close(fd);
        return -1;
    }
    *size = fread(bytes, 1, DISPLAY_SOURCE_MAX + 1, input);
    error = ferror(input);
    if (fclose(input)) {
        error = 1;
    }
    return error ? -1 : 1;
}
#endif

static size_t language_index(const DisplayResources *catalog, const char *code) {
    size_t i = 0;
    while (i < catalog->language_count && strcmp(catalog->languages[i].code, code)) {
        i++;
    }
    return i;
}

static int add_language(DisplayResources *catalog, const char *code, int selectable) {
    size_t index = language_index(catalog, code);
    if (index == catalog->language_count) {
        if (index == DISPLAY_LANGUAGE_MAX) {
            return 0;
        }
        strcpy(catalog->languages[index].code, code);
        catalog->language_count++;
    }
    if (selectable) {
        catalog->languages[index].selectable = 1;
    }
    return 1;
}

int display_language_tag(const char *tag, char code[DISPLAY_LANGUAGE_SIZE]) {
    return locale_tag_normalize(tag, strlen(tag), code);
}

/* Resource lookup can use every ancestor. Language selection can only use
 * those explicitly registered, in addition to Japanese and English. */
static int parent_language(char *code) {
    char *separator = strrchr(code, '-');
    if (!separator) {
        return 0;
    }
    *separator = 0;
    return 1;
}

static int selectable_language(const DisplayResources *catalog, const char *code) {
    if (!strcmp(code, "ja") || !strcmp(code, "en")) {
        return 1;
    }
    if (!catalog) {
        return 0;
    }
    size_t index = language_index(catalog, code);
    return index < catalog->language_count && catalog->languages[index].selectable;
}

DisplayLanguageMatch display_language_resolve(const DisplayResources *catalog, const char *tag,
                                              int allow_fallback,
                                              char code[DISPLAY_LANGUAGE_SIZE]) {
    char candidate[DISPLAY_LANGUAGE_SIZE];
    if (!display_language_tag(tag, candidate)) {
        return DISPLAY_LANGUAGE_UNAVAILABLE;
    }
    DisplayLanguageMatch match = DISPLAY_LANGUAGE_EXACT;
    while (!selectable_language(catalog, candidate)) {
        if (!allow_fallback) {
            return DISPLAY_LANGUAGE_UNAVAILABLE;
        }
        match = DISPLAY_LANGUAGE_FALLBACK;
        if (!parent_language(candidate)) {
            strcpy(candidate, "en");
            break;
        }
    }
    strcpy(code, candidate);
    return match;
}

int display_language_select(const DisplayResources *catalog, const char *tag,
                            char code[DISPLAY_LANGUAGE_SIZE]) {
    return display_language_resolve(catalog, tag, 0, code) == DISPLAY_LANGUAGE_EXACT;
}

size_t display_language_list(const DisplayResources *catalog,
                             const char *codes[DISPLAY_LANGUAGE_MAX]) {
    if (!catalog) {
        codes[0] = "ja";
        codes[1] = "en";
        return 2;
    }
    size_t count = 0;
    for (size_t i = 0; i < catalog->language_count; i++) {
        if (catalog->languages[i].selectable) {
            codes[count++] = catalog->languages[i].code;
        }
    }
    return count;
}

/* Borrow one unterminated row at *pos < length, consuming CRLF as one break.
 * Advance before interpreting the row, including comments and skipped defaults. */
static const char *resource_row(const char *data, size_t length, size_t *pos, size_t *size) {
    size_t start = *pos;
    size_t end = start;
    while (end < length && data[end] != '\n' && data[end] != '\r') {
        end++;
    }
    *size = end - start;
    if (end < length) {
        end += data[end] == '\r' && end + 1 < length && data[end + 1] == '\n' ? 2 : 1;
    }
    *pos = end;
    return data + start;
}

static int load_languages(DisplayResources *catalog, const char *root) {
    char bytes[DISPLAY_SOURCE_MAX + 1];
    size_t length = 0;
    const char *file = "languages.txt";
    int result = read_resource(root, file, bytes, &length);
    if (result < 0 || length > DISPLAY_SOURCE_MAX) {
        return resource_error(root, file, 1, "unreadable, oversized or unsafe file");
    }
    if (!result) {
        return 1;
    }
    uint32_t seen = 0;
    unsigned line = 1;
    for (size_t pos = 0; pos < length; line++) {
        size_t n;
        const char *tag = resource_row(bytes, length, &pos, &n);
        if (!n || *tag == '#') {
            continue;
        }
        char code[DISPLAY_LANGUAGE_SIZE];
        if (!locale_tag_normalize(tag, n, code)) {
            return resource_error(root, file, line, "invalid language tag");
        }
        size_t index = language_index(catalog, code);
        if (index >= DISPLAY_LANGUAGE_MAX) {
            return resource_error(root, file, line, "too many languages");
        }
        uint32_t bit = (uint32_t)1 << index;
        if (seen & bit) {
            return resource_error(root, file, line, "duplicate language tag");
        }
        seen |= bit;
        if (!add_language(catalog, code, 1)) {
            return resource_error(root, file, line, "too many languages");
        }
        while (parent_language(code)) {
            if (!add_language(catalog, code, 0)) {
                return resource_error(root, file, line, "too many languages and parents");
            }
        }
    }
    return 1;
}

/* Palette values are exact ASCII tokens. The reset is a single zero. */
static int palette_foreground(const char *value, size_t length) {
    if (length == 1 && value[0] == '0') {
        return 0;
    }
    if (length != 2 || (value[0] != '3' && value[0] != '9') || value[1] < '0' || value[1] > '7') {
        return -1;
    }
    return (value[0] - '0') * 10 + (value[1] - '0');
}

static int load_palette(DisplayPalette *palette, const char *root, const char *relative) {
    char bytes[DISPLAY_SOURCE_MAX + 1];
    size_t length = 0;
    int read = read_resource(root, relative, bytes, &length);
    if (read < 0 || length > 256) {
        return resource_error(root, relative, 1, "unreadable, oversized or unsafe palette");
    }
    if (!read) {
        return 1;
    }
    unsigned seen = 0, line = 1;
    for (size_t pos = 0; pos < length; line++) {
        size_t size;
        const char *row = resource_row(bytes, length, &pos, &size);
        if (!size || *row == '#') {
            continue;
        }
        const char *sep = memchr(row, '=', size);
        int role = sep ? display_style_role(row, (size_t)(sep - row)) : -1;
        if (role < 0) {
            return resource_error(root, relative, line, "unknown palette role");
        }
        unsigned bit = 1u << role;
        if (seen & bit) {
            return resource_error(root, relative, line, "duplicate palette role");
        }
        seen |= bit;
        int code = palette_foreground(sep + 1, (size_t)(row + size - sep - 1));
        if (code < 0) {
            return resource_error(root, relative, line,
                                  "expected foreground SGR 0, 30..37 or 90..97");
        }
        palette->foreground[role] = (unsigned char)code;
    }
    return 1;
}

static int store_template(DisplayResources *catalog, DisplayResource *item, const char *root,
                          const char *relative, const char *bytes, size_t length, unsigned line,
                          int message, DisplayScreen screen) {
    DisplayValue schema[DISPLAY_FIELD_COUNT];
    display_fields(&(DisplayContext){0}, schema);
    DisplayError error;
    const char *required =
        (screen == DISPLAY_GUIDE_REG_ACTIVE || screen == DISPLAY_GUIDE_REG_PENDING ||
         screen == DISPLAY_GUIDE_REG_RESERVED)
            ? "ISSUED_ID"
            : NULL;
    if (!display_template_validate_required(bytes, length, schema, DISPLAY_FIELD_COUNT, required,
                                            &error)) {
        return resource_error(root, relative, line + error.line - 1, error.message);
    }
    size_t size = length + 1 + (size_t)message;
    if (size > MAX_CATALOG_BYTES - catalog->bytes) {
        return resource_error(root, relative, line, "combined resource size limit exceeded");
    }
    item->source = malloc(size);
    if (!item->source) {
        return resource_error(root, relative, line, "could not allocate resource");
    }
    memcpy(item->source, bytes, length);
    if (message) {
        item->source[length++] = '\n';
    }
    item->source[length] = 0;
    item->length = length;
    catalog->bytes += size;
    return 1;
}

/* Panel syntax restricts the directive family. The template parser
 * still validates the IF operand and the nesting of conditions. */
static int panel_condition(const char *key, size_t length) {
    return (length >= 3 && !memcmp(key, "IF ", 3)) || (length == 4 && !memcmp(key, "ELSE", 4)) ||
           (length == 5 && !memcmp(key, "ENDIF", 5));
}

/* Only fixed display text and boolean conditions may form cells. */
static int valid_panel_row(const char *root, const char *path, const char *row, size_t n,
                           unsigned line) {
    size_t separators = 0;
    for (size_t i = 0; i < n; i++) {
        if (row[i] == '$' && i + 1 < n && row[i + 1] == '{') {
            return resource_error(root, path, line,
                                  "panel rows accept flags, not value interpolation");
        }
        if (row[i] == '@') {
            const char *key = row + i + 1;
            const char *end = memchr(key, '@', n - i - 1);
            if (!end) {
                return resource_error(root, path, line, "unterminated panel condition");
            }
            if (!panel_condition(key, (size_t)(end - key))) {
                return resource_error(root, path, line, "expected IF, ELSE or ENDIF");
            }
            i = (size_t)(end - row);
        } else if (row[i] == '~') {
            separators++;
        }
    }
    if (line == 1 && (!n || n > 160 || separators)) {
        return resource_error(root, path, line, "invalid panel heading");
    }
    if (line > 1 && n && !(n == 1 && row[0] == '-') && separators != 1 && separators != 3) {
        return resource_error(root, path, line, "expected one or two key~label pairs");
    }
    return 1;
}

static int valid_panel(const char *root, const char *path, const char *data, size_t size) {
    if (!size) {
        return resource_error(root, path, 1, "missing panel heading");
    }
    unsigned line = 1;
    for (size_t pos = 0; pos < size; line++) {
        size_t n;
        const char *row = resource_row(data, size, &pos, &n);
        if (line > 48) {
            return resource_error(root, path, line, "too many panel rows");
        }
        if (!valid_panel_row(root, path, row, n, line)) {
            return 0;
        }
    }
    return 1;
}

typedef struct {
    const char *root;
    size_t layer, ui;
    int stock_only;
} ResourceSource;

static DisplayScreen message_screen(const char *key, size_t length) {
    for (size_t id = 0; id < sizeof(message_names) / sizeof(*message_names); id++) {
        if (strlen(message_names[id]) == length && !memcmp(message_names[id], key, length)) {
            return (DisplayScreen)(DISPLAY_LANGUAGE_CHANGED + id);
        }
    }
    return DISPLAY_SCREEN_COUNT;
}

/* Catalog rows share the destination slots of this UI, language and layer.
 * Check the ID before excluding stock errors and before checking duplicates. */
static int load_messages(DisplayResources *catalog, const ResourceSource *source, size_t lang,
                         const char *relative, const char *bytes, size_t length) {
    const char *root = source->root;
    unsigned line = 1;
    for (size_t pos = 0; pos < length; line++) {
        size_t size;
        const char *row = resource_row(bytes, length, &pos, &size);
        if (!size || *row == '#') {
            continue;
        }
        const char *separator = memchr(row, '=', size);
        if (!separator) {
            return resource_error(root, relative, line, "expected MESSAGE_ID=template");
        }
        size_t key_length = (size_t)(separator - row);
        DisplayScreen which = message_screen(row, key_length);
        if (which == DISPLAY_SCREEN_COUNT) {
            return resource_error(root, relative, line, "unknown message ID");
        }
        if (source->stock_only && which >= DISPLAY_ERROR_COMMAND &&
            which <= DISPLAY_ERROR_FEATURE) {
            continue;
        }
        DisplayResource *item = slot(catalog, source->layer, source->ui, lang, which);
        if (item->source) {
            return resource_error(root, relative, line, "duplicate message ID");
        }
        if (!store_template(catalog, item, root, relative, separator + 1, size - key_length - 1,
                            line, 1, which)) {
            return 0;
        }
    }
    return 1;
}

static int load_resource(DisplayResources *catalog, const ResourceSource *source,
                         const char *directory, size_t lang, DisplayScreen screen,
                         const char *catalog_file) {
    const char *root = source->root;
    size_t layer = source->layer, ui = source->ui;
    int messages = files[screen] == NULL;
    char relative[128], bytes[DISPLAY_SOURCE_MAX + 1];
    int n = snprintf(relative, sizeof(relative), "%s/%s/%s", directory,
                     catalog->languages[lang].code, messages ? catalog_file : files[screen]);
    if (n < 0 || (size_t)n >= sizeof(relative)) {
        return 0;
    }
    size_t length = 0;
    int read = read_resource(root, relative, bytes, &length);
    if (read < 0 || length > DISPLAY_SOURCE_MAX) {
        return resource_error(root, relative, 1, "unreadable, oversized or unsafe file");
    }
    if (!read) {
        return 1;
    }
    if (screen >= DISPLAY_GREETING_00 && screen <= DISPLAY_GREETING_23 &&
        (!length || (length == 3 && !memcmp(bytes, "\xef\xbb\xbf", 3)))) {
        return 1;
    }
    if (display_panel_definition(screen) && !valid_panel(root, relative, bytes, length)) {
        return 0;
    }
    if (!messages) {
        return store_template(catalog, slot(catalog, layer, ui, lang, screen), root, relative,
                              bytes, length, 1, 0, screen);
    }
    return load_messages(catalog, source, lang, relative, bytes, length);
}

/* Shared defaults fill an absent UI slot only. Never substitute a common
 * file for an invalid override, or skip the RTBBS error catalog. */
static int load_screen(DisplayResources *catalog, const ResourceSource *source,
                       const char *directory, size_t lang, DisplayScreen screen) {
    size_t ui = source->ui;
    int common = ui == catalog->ui_count;
    const char *name = common ? "common" : catalog->uis[ui];
    DisplayStock policy =
        source->stock_only ? display_stock(name, common, screen) : DISPLAY_STOCK_DIRECT;
    if (policy == DISPLAY_STOCK_SKIP) {
        return 1;
    }
    if (!load_resource(catalog, source, directory, lang, screen, "messages.txt")) {
        return 0;
    }
    if (screen == DISPLAY_LANGUAGE_CHANGED && !strcmp(name, "rtbbs") &&
        !load_resource(catalog, source, directory, lang, screen, "errors.txt")) {
        return 0;
    }
    if (policy == DISPLAY_STOCK_SHARED && !slot(catalog, source->layer, ui, lang, screen)->source) {
        return load_resource(catalog, source, "common", lang, screen, "messages.txt");
    }
    return 1;
}

static int load_ui(DisplayResources *catalog, const ResourceSource *source) {
    char directory[40];
    if (source->ui == catalog->ui_count) {
        strcpy(directory, "common");
    } else {
        snprintf(directory, sizeof(directory), "ui/%s", catalog->uis[source->ui]);
    }
    for (size_t lang = 0; lang < catalog->language_count; lang++) {
        /* The final screen loads all message IDs from a single file. */
        for (DisplayScreen screen = 0; screen <= DISPLAY_LANGUAGE_CHANGED; screen++) {
            if (!load_screen(catalog, source, directory, lang, screen)) {
                return 0;
            }
        }
    }
    return 1;
}

static int load_catalog_defaults(DisplayResources *next, const char *const roots[2],
                                 int stock_only) {
    next->palettes[DISPLAY_THEME_DEFAULT] = (DisplayPalette){.foreground = {36, 33, 31}};
    next->palettes[DISPLAY_THEME_CONTRAST] = (DisplayPalette){.foreground = {97, 96, 93}};
    next->palettes[DISPLAY_THEME_MONOCHROME] = (DisplayPalette){.monochrome = 1};
    for (size_t layer = 0; !stock_only && layer < 2; layer++) {
        if (!roots[layer]) {
            continue;
        }
        if (!load_palette(&next->palettes[DISPLAY_THEME_DEFAULT], roots[layer],
                          "themes/default/palette.txt") ||
            !load_palette(&next->palettes[DISPLAY_THEME_CONTRAST], roots[layer],
                          "themes/contrast/palette.txt")) {
            return 0;
        }
    }
    add_language(next, "ja", 1);
    add_language(next, "en", 1);
    for (size_t layer = 0; !stock_only && layer < 2; layer++) {
        if (roots[layer] && !load_languages(next, roots[layer])) {
            return 0;
        }
    }
    return 1;
}

static int load_catalog_screens(DisplayResources *next, const char *const roots[2],
                                int stock_only) {
    next->site = calloc(catalog_slot_count(next), sizeof(*next->site));
    if (!next->site) {
        return 0;
    }
    for (size_t layer = 0; layer < 2; layer++) {
        if (!roots[layer]) {
            continue;
        }
        for (size_t ui = 0; ui <= next->ui_count; ui++) {
            const ResourceSource source = {
                .root = roots[layer], .layer = layer, .ui = ui, .stock_only = stock_only};
            if (!load_ui(next, &source)) {
                return 0;
            }
        }
    }
    return 1;
}

/* Build a complete replacement before freeing the previously active catalog. */
static int load_catalog(DisplayResources **out, const char *standard, const char *local,
                        const char *const *uis, size_t ui_count, int stock_only) {
    if (ui_count > MAX_UIS) {
        return 0;
    }
    if (standard && !valid_root(standard)) {
        return resource_error(standard, ".", 1, "resource directory is missing or unsafe");
    }
    if (local && !valid_root(local)) {
        return resource_error(local, ".", 1, "resource directory is missing or unsafe");
    }
    for (size_t i = 0; i < ui_count; i++) {
        if (!ui_name(uis[i])) {
            return 0;
        }
    }
    DisplayResources *next = calloc(1, sizeof(*next));
    if (!next) {
        return 0;
    }
    next->ui_count = ui_count;
    for (size_t i = 0; i < ui_count; i++) {
        next->uis[i] = uis[i];
    }
    const char *roots[] = {standard, local};
    if (!load_catalog_defaults(next, roots, stock_only) ||
        !load_catalog_screens(next, roots, stock_only)) {
        display_resources_free(next);
        return 0;
    }
    display_resources_free(*out);
    *out = next;
    return 1;
}

int display_resources_load(DisplayResources **out, const char *standard, const char *local,
                           const char *const *uis, size_t ui_count) {
    return load_catalog(out, standard, local, uis, ui_count, 0);
}

int display_resources_load_stock(DisplayResources **out, const char *program) {
    const char *uis[MAX_UIS];
    size_t count = display_stock_uis(uis, MAX_UIS);
    if (!count) {
        return 0;
    }
    static const char *const installed[] = {
        "/usr/local/share/liner-notes/display", "/usr/share/liner-notes/display",
        "/opt/liner-notes/share/liner-notes/display", "/usr/pkg/share/liner-notes/display"};
    static const char *const adjacent[] = {"../share/liner-notes/display", "resources/default"};
    char root[4096];
    const char *slash = strrchr(program, '/');
#ifdef _WIN32
    const char *backslash = strrchr(program, '\\');
    if (backslash && (!slash || backslash > slash)) {
        slash = backslash;
    }
#endif
    if (slash && (size_t)(slash - program) < sizeof(root)) {
        for (size_t i = 0; i < sizeof(adjacent) / sizeof(*adjacent); i++) {
            int len = snprintf(root, sizeof(root), "%.*s/%s", (int)(slash - program), program,
                               adjacent[i]);
            if (len >= 0 && (size_t)len < sizeof(root) && valid_root(root)) {
                return load_catalog(out, root, NULL, uis, count, 1);
            }
        }
    }
    for (size_t i = 0; i < sizeof(installed) / sizeof(*installed); i++) {
        if (valid_root(installed[i])) {
            return load_catalog(out, installed[i], NULL, uis, count, 1);
        }
    }
    return 0;
}

/* Resolve the schedule within one language, scope and layer. A station
 * defining just two hours must not get stock greetings between them. */
static const DisplayResource *greeting_at(const DisplayResource *day, unsigned hour) {
    for (unsigned offset = 0; offset < 24; offset++) {
        const DisplayResource *candidate = &day[(hour + 24 - offset) % 24];
        if (candidate->length) {
            return candidate;
        }
    }
    return NULL;
}

/* A structured panel and its free-form menu are two representations of the
 * same screen. Prefer the free-form menu at equal language and scope. */
static const DisplayResource *resolve_at(const DisplayResources *catalog, DisplayScreen screen,
                                         DisplayScreen alternate, size_t layer, size_t ui,
                                         size_t index, int *selected_alternate) {
    if (screen >= DISPLAY_GREETING_00 && screen <= DISPLAY_GREETING_23) {
        const DisplayResource *day = slot(catalog, layer, ui, index, DISPLAY_GREETING_00);
        return greeting_at(day, (unsigned)(screen - DISPLAY_GREETING_00));
    }
    const DisplayResource *primary = slot(catalog, layer, ui, index, screen);
    if (primary->source) {
        return primary;
    }
    if (layer == 1 && alternate != DISPLAY_SCREEN_COUNT) {
        const DisplayResource *other = slot(catalog, layer, ui, index, alternate);
        if (other->source) {
            *selected_alternate = 1;
            return other;
        }
    }
    return NULL;
}

/* Search UI then common, local before standard, before falling back to
 * the parent language and finally English. */
static const DisplayResource *resolve(const DisplayResources *catalog, DisplayScreen screen,
                                      DisplayScreen alternate, size_t ui, const char *language,
                                      int local_only, int *selected_alternate) {
    char code[DISPLAY_LANGUAGE_SIZE];
    if (!display_language_select(catalog, language, code)) {
        strcpy(code, "en");
    }
    for (;;) {
        size_t index = language_index(catalog, code), common = catalog->ui_count;
        const size_t scopes[] = {ui, common};
        const DisplayResource *item = NULL;
        for (size_t scope = 0; scope < 2 && !item; scope++) {
            for (int layer = 1; layer >= local_only && !item; layer--) {
                item = resolve_at(catalog, screen, alternate, (size_t)layer, scopes[scope], index,
                                  selected_alternate);
            }
        }
        if (item) {
            return item;
        }
        if (parent_language(code)) {
            continue;
        }
        if (!strcmp(code, "en")) {
            return NULL;
        }
        strcpy(code, "en");
    }
}

int display_resources_prefer_panel(const DisplayResources *catalog, DisplayScreen menu,
                                   DisplayScreen panel, const char *profile, const char *language) {
    if (!catalog || !display_panel_definition(panel)) {
        return 0;
    }
    size_t ui = 0;
    while (ui < catalog->ui_count && strcmp(catalog->uis[ui], profile)) {
        ui++;
    }
    int preferred = 0;
    resolve(catalog, menu, panel, ui, language, 0, &preferred);
    return preferred;
}

int display_resources_render(const DisplayResources *catalog, DisplayScreen screen,
                             const DisplayContext *view, char *out, size_t capacity) {
    if (!catalog || screen < 0 || screen >= DISPLAY_SCREEN_COUNT) {
        return 0;
    }
    size_t ui = 0;
    while (ui < catalog->ui_count && strcmp(catalog->uis[ui], view->ui)) {
        ui++;
    }
    const DisplayResource *item =
        resolve(catalog, screen, DISPLAY_SCREEN_COUNT, ui, view->language, view->local_only, NULL);
    if (!item) {
        return 0;
    }
    DisplayValue values[DISPLAY_FIELD_COUNT];
    display_fields(view, values);
    DisplayCapabilities caps = view->caps;
    if (display_panel_definition(screen) || screen == DISPLAY_MMM_SELECTOR_KEY) {
        caps = (DisplayCapabilities){0};
    }
    unsigned theme = (unsigned)view->theme;
    caps.palette =
        &catalog->palettes[display_theme_valid(view->theme) ? theme : DISPLAY_THEME_DEFAULT];
    return display_template_render(item->source, item->length, values, DISPLAY_FIELD_COUNT, caps,
                                   out, capacity, NULL);
}
