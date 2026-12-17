#define _POSIX_C_SOURCE 200809L
#include "display_resources.h"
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

void display_resources_free(DisplayResources *catalog) {
    if (!catalog) {
        return;
    }
    if (catalog->site) {
        size_t count = 2 * (catalog->ui_count + 1) * catalog->language_count * DISPLAY_SCREEN_COUNT;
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

int display_language_select(const DisplayResources *catalog, const char *tag,
                            char code[DISPLAY_LANGUAGE_SIZE]) {
    char normalized[DISPLAY_LANGUAGE_SIZE];
    if (!display_language_tag(tag, normalized)) {
        return 0;
    }
    if (strcmp(normalized, "ja") && strcmp(normalized, "en")) {
        if (!catalog) {
            return 0;
        }
        size_t index = language_index(catalog, normalized);
        if (index == catalog->language_count || !catalog->languages[index].selectable) {
            return 0;
        }
    }
    strcpy(code, normalized);
    return 1;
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

static size_t line_length(const char *p, size_t remaining) {
    size_t n = 0;
    while (n < remaining && p[n] != '\n' && p[n] != '\r') {
        n++;
    }
    return n;
}

static size_t next_line(const char *p, size_t n, size_t remaining) {
    if (n == remaining) {
        return n;
    }
    return n + (p[n] == '\r' && n + 1 < remaining && p[n + 1] == '\n' ? 2 : 1);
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
        size_t n = line_length(bytes + pos, length - pos);
        const char *tag = bytes + pos;
        pos += next_line(tag, n, length - pos);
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
        char *parent;
        while ((parent = strrchr(code, '-'))) {
            *parent = 0;
            if (!add_language(catalog, code, 0)) {
                return resource_error(root, file, line, "too many languages and parents");
            }
        }
    }
    return 1;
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
        const char *row = bytes + pos;
        size_t size = line_length(row, length - pos);
        if (size && *row != '#') {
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
            size_t digits = (size_t)(row + size - sep - 1);
            unsigned code = 0;
            if (digits == 2 && sep[1] >= '0' && sep[1] <= '9' && sep[2] >= '0' && sep[2] <= '9') {
                code = (unsigned)(sep[1] - '0') * 10 + (unsigned)(sep[2] - '0');
            }
            if (!((digits == 1 && sep[1] == '0') || (code >= 30 && code <= 37) ||
                  (code >= 90 && code <= 97))) {
                return resource_error(root, relative, line,
                                      "expected foreground SGR 0, 30..37 or 90..97");
            }
            palette->foreground[role] = (unsigned char)code;
        }
        pos += next_line(row, size, length - pos);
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

static int panel_definition(DisplayScreen screen) {
    return (screen >= DISPLAY_PANEL_MAIL && screen <= DISPLAY_PANEL_MAIN) ||
           (screen >= DISPLAY_PANEL_KT_MAIN && screen <= DISPLAY_PANEL_KT_CHAT) ||
           screen == DISPLAY_PANEL_BIG_MAIN || screen == DISPLAY_PANEL_BIG_SETTINGS;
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
            const char *end = memchr(row + i + 1, '@', n - i - 1);
            if (!end) {
                return resource_error(root, path, line, "unterminated panel condition");
            }
            size_t len = (size_t)(end - (row + i + 1));
            if (!(len >= 3 && !memcmp(row + i + 1, "IF ", 3)) &&
                !(len == 4 && !memcmp(row + i + 1, "ELSE", 4)) &&
                !(len == 5 && !memcmp(row + i + 1, "ENDIF", 5))) {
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
        const char *row = data + pos;
        size_t n = line_length(row, size - pos);
        if (line > 48) {
            return resource_error(root, path, line, "too many panel rows");
        }
        if (!valid_panel_row(root, path, row, n, line)) {
            return 0;
        }
        pos += next_line(row, n, size - pos);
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

static int load_resource(DisplayResources *catalog, const ResourceSource *source,
                         const char *directory, size_t lang, DisplayScreen screen,
                         const char *catalog_file) {
    const char *root = source->root;
    size_t layer = source->layer, ui = source->ui;
    int stock_only = source->stock_only;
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
    if (panel_definition(screen) && !valid_panel(root, relative, bytes, length)) {
        return 0;
    }
    if (!messages) {
        return store_template(catalog, slot(catalog, layer, ui, lang, screen), root, relative,
                              bytes, length, 1, 0, screen);
    }
    unsigned line = 1;
    for (size_t pos = 0; pos < length; line++) {
        const char *row = bytes + pos;
        size_t size = line_length(row, length - pos);
        if (size && *row != '#') {
            const char *separator = memchr(row, '=', size);
            if (!separator) {
                return resource_error(root, relative, line, "expected MESSAGE_ID=template");
            }
            size_t key_length = (size_t)(separator - row);
            DisplayScreen which = message_screen(row, key_length);
            if (which == DISPLAY_SCREEN_COUNT) {
                return resource_error(root, relative, line, "unknown message ID");
            }
            if (stock_only && which >= DISPLAY_ERROR_COMMAND && which <= DISPLAY_ERROR_FEATURE) {
                pos += next_line(row, size, length - pos);
                continue;
            }
            DisplayResource *item = slot(catalog, layer, ui, lang, which);
            if (item->source) {
                return resource_error(root, relative, line, "duplicate message ID");
            }
            if (!store_template(catalog, item, root, relative, separator + 1, size - key_length - 1,
                                line, 1, which)) {
                return 0;
            }
        }
        pos += next_line(row, size, length - pos);
    }
    return 1;
}

/* Load these shared defaults only into adapters which use them without an
 * explicit display directory. Other adapters retain their own stock policy. */
static int shared_stock_menu(const char *ui, DisplayScreen screen) {
    if (strcmp(ui, "rtbbs") && ((screen >= DISPLAY_WIRE_IN && screen <= DISPLAY_CHAT_LEFT) ||
                                screen == DISPLAY_ONLINE_ROW)) {
        return 1;
    }
    if ((screen >= DISPLAY_NOTE_CONTENT_HEADING && screen <= DISPLAY_SCAN_SEQUENCE_NOTICE) ||
        (screen == DISPLAY_SCAN_BOARD_TARGET && !strcmp(ui, "wwiv"))) {
        return 1;
    }
    if (screen == DISPLAY_CHARSET_HELP || screen == DISPLAY_CHARSET_LIST ||
        screen == DISPLAY_TRANSFER_PROGRESS || screen == DISPLAY_TRANSFER_UNAVAILABLE) {
        return 1;
    }
    if (screen >= DISPLAY_ADMIN_CONNECTIONS_HEADING && screen <= DISPLAY_ADMIN_CONNECTIONS_FOOTER) {
        return !strcmp(ui, "rtbbs");
    }
    if (screen == DISPLAY_NET_PREVIEW_HEADING) {
        return !strcmp(ui, "net-cock");
    }
    if ((screen == DISPLAY_EDITOR_NEXT_LINE || screen == DISPLAY_BOARD_ENTER_HEADING) &&
        strcmp(ui, "rtbbs")) {
        return 1;
    }
    if (screen >= DISPLAY_SESSION_DOOR && screen <= DISPLAY_SESSION_IDLE_CLOSED) {
        return 1;
    }
    if (screen == DISPLAY_GAME_ROW || screen == DISPLAY_GAME_EMPTY ||
        (screen >= DISPLAY_PROFILE_MEMBER_ROW && screen <= DISPLAY_TOPIC_NEXT_ALL)) {
        return 1;
    }
    if (strcmp(ui, "rtbbs") &&
        ((screen >= DISPLAY_BOARD_LIST_HEADING && screen <= DISPLAY_ARTICLE_LIST_FOOTER) ||
         (screen >= DISPLAY_FILES_HEADING && screen <= DISPLAY_DIRECTORIES_FOOTER))) {
        return 1;
    }
    if ((!strcmp(ui, "vs") || !strcmp(ui, "net-cock") || !strcmp(ui, "erika-k")) &&
        screen >= DISPLAY_PEERS_HEADING && screen <= DISPLAY_PEERS_FOOTER) {
        return 1;
    }
    if (strcmp(ui, "rtbbs") &&
        ((screen >= DISPLAY_CONFERENCE_INPUT_LIMIT && screen <= DISPLAY_CONFERENCE_STORAGE_ERROR) ||
         (screen >= DISPLAY_TRANSFER_COMPLETE && screen <= DISPLAY_TRANSFER_PERSONAL_FAILED))) {
        return 1;
    }
    if (strcmp(ui, "rtbbs") &&
        ((screen >= DISPLAY_CONFERENCE_ROOM_ROW && screen <= DISPLAY_CONFERENCE_SEEN) ||
         (screen >= DISPLAY_SCAN_HEADING && screen <= DISPLAY_SCAN_FOOTER) ||
         (screen >= DISPLAY_MAIL_LIST_HEADING && screen <= DISPLAY_MAIL_FILES_FOOTER) ||
         screen == DISPLAY_MAIL_LIST_FOOTER || screen == DISPLAY_MAIL_MESSAGE_ATTACHMENT ||
         screen == DISPLAY_FILE_DETAIL)) {
        return 1;
    }
    if (!strcmp(ui, "erika-k") &&
        (screen == DISPLAY_APPEND_HEADING || screen == DISPLAY_APPEND_END)) {
        return 1;
    }
    if (screen >= DISPLAY_MMM_SIGNED_IN && screen <= DISPLAY_MMM_TERMINAL_SIZE) {
        return strcmp(ui, "rtbbs") != 0;
    }
    if (screen == DISPLAY_PERSONAL_FILE_USAGE) {
        return !strcmp(ui, "mmm") || !strcmp(ui, "mash");
    }
    if (screen == DISPLAY_RUNTIME_VERSION) {
        return !strcmp(ui, "wwiv") || !strcmp(ui, "mash") || !strcmp(ui, "net-cock") ||
               !strcmp(ui, "vs") || !strcmp(ui, "ktbbs");
    }
    if (screen == DISPLAY_MANAGEMENT_MENU) {
        return strcmp(ui, "mmm") != 0;
    }
    if (screen == DISPLAY_AUTH_PASSWORD_RETRY) {
        return !strcmp(ui, "wani-bbs") || !strcmp(ui, "net-cock");
    }
    if (strcmp(ui, "rtbbs") &&
        ((screen >= DISPLAY_TRANSFER_READY && screen <= DISPLAY_TRANSFER_BATCH_RECEIVE_READY) ||
         screen == DISPLAY_TRANSFER_PERSONAL_READY)) {
        return 1;
    }
    return !strcmp(ui, "net-cock") && screen >= DISPLAY_TRANSFER_COMPLETE &&
           screen <= DISPLAY_TRANSFER_BATCH_COMPLETE;
}

static int shared_area_prompt(DisplayScreen screen) {
    return screen == DISPLAY_READER_MORE || screen == DISPLAY_MAIN_PROMPT ||
           screen == DISPLAY_BOARD_SELECT_PROMPT || screen == DISPLAY_BOARD_AREA_PROMPT ||
           screen == DISPLAY_ARTICLE_INDEX_PROMPT || screen == DISPLAY_READER_PROMPT ||
           screen == DISPLAY_MAIL_PROMPT || screen == DISPLAY_VAULT_PROMPT ||
           screen == DISPLAY_CHAT_PROMPT || screen == DISPLAY_SETTINGS_PROMPT ||
           screen == DISPLAY_GAME_PROMPT || screen == DISPLAY_TRAVERSAL_PROMPT ||
           screen == DISPLAY_MANAGE_PROMPT || screen == DISPLAY_EXTENSIONS_PROMPT ||
           screen == DISPLAY_ID_PROMPT;
}

static int stock_ktbbs(DisplayScreen screen) {
    return screen == DISPLAY_KT_ARTICLE_COUNT || shared_area_prompt(screen) ||
           screen == DISPLAY_UI_HELP_DETAILS ||
           (screen >= DISPLAY_PANEL_KT_MAIN && screen <= DISPLAY_PANEL_KT_CHAT) ||
           (screen >= DISPLAY_KT_ARTICLE_BOARD && screen <= DISPLAY_KT_FILE_NEWS) ||
           screen == DISPLAY_DIALOG_NEWS_DATE || screen == DISPLAY_DIALOG_MAIL_TO ||
           screen == DISPLAY_DIALOG_TELEGRAM_TEXT || screen == DISPLAY_WITHDRAW_CONFIRM ||
           screen == DISPLAY_EDITOR_TITLE_CONFIRM || screen == DISPLAY_EDITOR_BODY_PROMPT ||
           screen == DISPLAY_EDITOR_PROMPT || screen == DISPLAY_DIALOG_NEWS_CONTINUE ||
           screen == DISPLAY_CONFERENCE_PROMPT || screen == DISPLAY_KT_ENTER_PROMPT ||
           screen == DISPLAY_SIGN_IN_MENU || screen == DISPLAY_KT_ENTER_MENU ||
           screen == DISPLAY_EXTENSIONS_MENU || screen == DISPLAY_NEWS_MENU ||
           screen == DISPLAY_EDITOR_HELP || screen == DISPLAY_KT_TITLE_CHOICE ||
           screen == DISPLAY_KT_TRANSFER_DIRECTION || screen == DISPLAY_KT_DATE_FORMAT ||
           screen == DISPLAY_KT_FILE_DATE_REQUIRED || screen == DISPLAY_KT_MAIL_END ||
           screen == DISPLAY_KT_ARTICLE_END || screen == DISPLAY_KT_FIRST_ARTICLE ||
           screen == DISPLAY_KT_MAIL_SCOPE_HELP;
}

static int stock_big_model(DisplayScreen screen) {
    return shared_area_prompt(screen) || screen == DISPLAY_PANEL_BIG_MAIN ||
           screen == DISPLAY_PANEL_BIG_SETTINGS || screen == DISPLAY_UI_HELP_DETAILS ||
           screen == DISPLAY_BIG_MAIN_GUIDE || screen == DISPLAY_BIG_SETTINGS_GUIDE ||
           screen == DISPLAY_SIGN_IN_MENU || screen == DISPLAY_BOARD_LIST ||
           screen == DISPLAY_BOARD_MENU || screen == DISPLAY_READER_MENU ||
           screen == DISPLAY_NEWS_MENU || screen == DISPLAY_MAIL_MENU ||
           screen == DISPLAY_FILES_MENU || screen == DISPLAY_CHAT_MENU ||
           screen == DISPLAY_GAMES_MENU || screen == DISPLAY_BIG_TELEGRAM_RECIPIENT ||
           screen == DISPLAY_DIALOG_TELEGRAM_TEXT || screen == DISPLAY_AUTH_PASSWORD_CURRENT ||
           screen == DISPLAY_AUTH_PASSWORD_NEW || screen == DISPLAY_AUTH_PASSWORD_CONFIRM ||
           screen == DISPLAY_AUTH_PASSWORD_CHANGE_FAILED || screen == DISPLAY_DIALOG_NEWS_DATE ||
           screen == DISPLAY_BIG_TELEGRAM_LIMIT || screen == DISPLAY_BIG_SCAN_DEFAULT ||
           screen == DISPLAY_BIG_SCAN_EMPTY || screen == DISPLAY_BIG_READ_FIRST ||
           screen == DISPLAY_BIG_READ_LAST || screen == DISPLAY_BIG_LIST_END ||
           screen == DISPLAY_SUBSCRIPTION_ROW || screen == DISPLAY_PEERS_HEADING ||
           screen == DISPLAY_PEER_ROW || screen == DISPLAY_PEERS_FOOTER ||
           screen == DISPLAY_EXTENSIONS_MENU;
}

static int stock_mmm(DisplayScreen screen) {
    return panel_definition(screen) || screen == DISPLAY_MMM_SELECTOR_KEY ||
           screen == DISPLAY_MMM_SETTINGS_HELP || screen == DISPLAY_TALK_MENU ||
           screen == DISPLAY_ARTICLE_INDEX_MENU || screen == DISPLAY_READER_MENU ||
           screen == DISPLAY_NEWS_MENU;
}

static int stock_mash(DisplayScreen screen) {
    return screen == DISPLAY_MASH_COMMAND_LIST || screen == DISPLAY_MAIN_MENU ||
           screen == DISPLAY_BOARD_LIST || screen == DISPLAY_BOARD_MENU ||
           screen == DISPLAY_ARTICLE_INDEX_MENU || screen == DISPLAY_READER_MENU ||
           screen == DISPLAY_MAIL_MENU || screen == DISPLAY_FILES_MENU ||
           screen == DISPLAY_CHAT_MENU || screen == DISPLAY_SETTINGS_MENU ||
           screen == DISPLAY_GAMES_MENU || screen == DISPLAY_MASH_ONLINE_MENU ||
           screen == DISPLAY_MASH_ONLINE_PROMPT || screen == DISPLAY_NEWS_MENU;
}

static int stock_rtbbs(DisplayScreen screen) {
    return screen == DISPLAY_EDITOR_PROMPT || screen == DISPLAY_EDITOR_NEXT_LINE ||
           screen == DISPLAY_RTBBS_HELP_UNKNOWN || screen == DISPLAY_HELP_INDEX ||
           screen == DISPLAY_HELP_SIGOP ||
           (screen >= DISPLAY_HELP_READ && screen <= DISPLAY_HELP_EDITOR) ||
           (screen >= DISPLAY_HELP_ADMIN_CONNECTIONS && screen <= DISPLAY_HELP_ADMIN_STORAGE) ||
           screen == DISPLAY_VAULT_SETTINGS || screen == DISPLAY_VAULT_OPTIONS ||
           screen == DISPLAY_ADMIN_CONTROL_RESULT ||
           (screen >= DISPLAY_BOARD_OPTIONS_SAVED && screen <= DISPLAY_BOARD_TREE_DELETED) ||
           (screen >= DISPLAY_RTBBS_MEMBER_RIGHTS && screen <= DISPLAY_RTBBS_MEMBER_REMOVED) ||
           (screen >= DISPLAY_RTBBS_APPLICATION_DETAIL && screen <= DISPLAY_RTBBS_BOARD_OPTIONS) ||
           screen == DISPLAY_SCAN_CONTINUE || screen == DISPLAY_MAIL_SCAN_END ||
           (screen >= DISPLAY_VAULT_AUDIT_HEADING && screen <= DISPLAY_VAULT_AUDIT_FOOTER) ||
           (screen >= DISPLAY_EDIT_ARTICLE_HEADER && screen <= DISPLAY_DIALOG_PAGE_ROWS) ||
           (screen >= DISPLAY_RTBBS_APPLICATIONS_HEADING &&
            screen <= DISPLAY_RTBBS_APPLICATIONS_FOOTER) ||
           screen == DISPLAY_RTBBS_MAIL_DATE || screen == DISPLAY_READER_MORE ||
           (screen >= DISPLAY_WIRE_IN && screen <= DISPLAY_CHAT_LEFT) ||
           (screen >= DISPLAY_RT_CHAT_RECEIVE && screen <= DISPLAY_RT_EDITOR_EXISTING_LINE) ||
           screen == DISPLAY_ONLINE_ROW || screen == DISPLAY_ONLINE_END ||
           screen == DISPLAY_RUNTIME_VERSION || screen == DISPLAY_CHAT_PROMPT ||
           (screen >= DISPLAY_TALK_SELECT && screen <= DISPLAY_TALK_OPEN) ||
           screen == DISPLAY_REGISTER_FIELD || screen == DISPLAY_RT_SETTINGS_SUMMARY ||
           (screen >= DISPLAY_RT_CHECK_MANUAL && screen <= DISPLAY_RT_VCATEGORIES_HINT) ||
           (screen >= DISPLAY_RT_INPUT_LOCATION && screen <= DISPLAY_RT_PREVIEW_END_TEXT) ||
           screen == DISPLAY_EDITOR_BODY_PROMPT || screen == DISPLAY_AUTH_APPLICATION_CONFIRM ||
           screen == DISPLAY_AUTH_APPLICATION_REVIEW || screen == DISPLAY_CHAT_EXIT ||
           screen == DISPLAY_CHAT_MENU || screen == DISPLAY_EDITOR_RECEIVE_COMPLETE ||
           screen == DISPLAY_EDITOR_SEARCH_PROMPT || screen == DISPLAY_RTBBS_MAIL_CLOSED ||
           screen == DISPLAY_TALK_END || screen == DISPLAY_TALK_OUTSIDE_END ||
           (screen >= DISPLAY_PROFILE_FIELD_INPUT && screen <= DISPLAY_PROFILE_FIELD_ROW) ||
           screen == DISPLAY_AUTH_PASSWORD_PROMPT || screen == DISPLAY_FILE_ACTION ||
           screen == DISPLAY_FILE_DESCRIPTION || screen == DISPLAY_FILE_DELETE ||
           screen == DISPLAY_FILE_BATCH_MENU || screen == DISPLAY_BATCH_FILE_ID ||
           screen == DISPLAY_BATCH_MATCH || screen == DISPLAY_BATCH_CLEAR ||
           screen == DISPLAY_BATCH_COPY || screen == DISPLAY_VAULT_DATE ||
           screen == DISPLAY_VAULT_DOWNLOAD || screen == DISPLAY_VAULT_UPLOAD ||
           screen == DISPLAY_TRANSFER_PROTOCOL || screen == DISPLAY_TRANSFER_FILENAME ||
           screen == DISPLAY_TRANSFER_SIZE || screen == DISPLAY_VAULT_PROMPT ||
           screen == DISPLAY_GAME_PROMPT || screen == DISPLAY_GATHER_MORE ||
           screen == DISPLAY_GATHER_PROMPT || screen == DISPLAY_FILE_BOARD_GUIDE_EDIT ||
           screen == DISPLAY_BATCH_STATUS || screen == DISPLAY_BATCH_STATUS_ROW ||
           screen == DISPLAY_TRANSFER_BATCH_ERROR || screen == DISPLAY_TRANSFER_BATCH_COMPLETE ||
           screen == DISPLAY_VAULT_UPDATED ||
           (screen >= DISPLAY_RTBBS_FILE_COPIED && screen <= DISPLAY_RT_MENU_SIGOP_HINT) ||
           (screen >= DISPLAY_DOWNLOAD_HISTORY_HEADING && screen <= DISPLAY_DOWNLOAD_FOOTER) ||
           (screen >= DISPLAY_ACTIVITY_LOG_HEADING && screen <= DISPLAY_ACTIVITY_STATS) ||
           screen == DISPLAY_BOARD_HISTORY_HEADING || screen == DISPLAY_BOARD_HISTORY_ROW ||
           screen == DISPLAY_EDITOR_CONFIRM_PROMPT || screen == DISPLAY_EDITOR_CLEAR_BUFFER ||
           screen == DISPLAY_EDITOR_RECEIVE_QUIET || screen == DISPLAY_EDITOR_RECEIVE_EDIT ||
           screen == DISPLAY_EDITOR_SEARCH_MATCHES || screen == DISPLAY_BOARD_HISTORY_FOOTER ||
           screen == DISPLAY_EDITOR_MODE_LINE || screen == DISPLAY_EDITOR_MODE_BETA ||
           screen == DISPLAY_EDITOR_NUMBERING || screen == DISPLAY_EDITOR_MEMO_PROMPT ||
           screen == DISPLAY_EDITOR_RETRY_CONFIRM || screen == DISPLAY_RTBBS_MAIL_ATTACHED;
}

static int stock_erika_k(DisplayScreen screen) {
    return screen == DISPLAY_ERIKA_BOARD_SELECTED || screen == DISPLAY_ERIKA_SCAN_ROW ||
           screen == DISPLAY_ACTIVITY_TABLE_ROW || screen == DISPLAY_ERIKA_PREVIOUS_ACCESS ||
           screen == DISPLAY_ERIKA_INCOMING_TELEGRAM ||
           screen == DISPLAY_HEADING_ERIKA_K_ACCESS_LOG || screen == DISPLAY_MAIN_MENU ||
           screen == DISPLAY_APPEND_PROMPT || screen == DISPLAY_ARTICLE_INDEX_MENU ||
           screen == DISPLAY_ARTICLE_INDEX_PROMPT || screen == DISPLAY_AUTH_PASSWORD_CONFIRM ||
           screen == DISPLAY_AUTH_PASSWORD_CURRENT || screen == DISPLAY_AUTH_PASSWORD_NEW ||
           screen == DISPLAY_AUTH_PASSWORD_PROMPT || screen == DISPLAY_BOARD_AREA_PROMPT ||
           screen == DISPLAY_BOARD_LIST || screen == DISPLAY_BOARD_MENU ||
           screen == DISPLAY_BOARD_SELECT_PROMPT || screen == DISPLAY_CHAT_MENU ||
           screen == DISPLAY_CHAT_PROMPT || screen == DISPLAY_CHAT_ROOM_MENU ||
           screen == DISPLAY_CONFERENCE_PROMPT || screen == DISPLAY_DELETE_CONFIRM ||
           screen == DISPLAY_DIALOG_CHAT_ROOM || screen == DISPLAY_DIALOG_MAIL_TO ||
           screen == DISPLAY_DIALOG_TELEGRAM_TEXT || screen == DISPLAY_EDITOR_BODY_PROMPT ||
           screen == DISPLAY_EDITOR_HELP || screen == DISPLAY_EDITOR_PROMPT ||
           screen == DISPLAY_EDITOR_TITLE_PROMPT || screen == DISPLAY_FILES_MENU ||
           screen == DISPLAY_GAMES_MENU || screen == DISPLAY_GAME_PROMPT ||
           screen == DISPLAY_ID_PROMPT || screen == DISPLAY_MAIL_MENU ||
           screen == DISPLAY_MAIL_PROMPT || screen == DISPLAY_MAIN_PROMPT ||
           screen == DISPLAY_MANAGE_PROMPT || screen == DISPLAY_READER_MENU ||
           screen == DISPLAY_READER_PROMPT || screen == DISPLAY_REGISTER_ID_PROMPT ||
           screen == DISPLAY_REGISTRATION_HINT || screen == DISPLAY_SETTINGS_MENU ||
           screen == DISPLAY_SETTINGS_PROMPT || screen == DISPLAY_SIGN_IN_MENU ||
           screen == DISPLAY_TELEGRAM_MENU || screen == DISPLAY_TELEGRAM_PROMPT ||
           screen == DISPLAY_UI_HELP_DETAILS || screen == DISPLAY_VAULT_PROMPT;
}

static int stock_wwiv(DisplayScreen screen) {
    return screen == DISPLAY_ACTIVITY_TABLE_ROW || screen == DISPLAY_ARTICLE_BODY_HEADER ||
           screen == DISPLAY_WWIV_BATCH_ROW || screen == DISPLAY_WWIV_BATCH_TOTAL ||
           screen == DISPLAY_HEADING_WWIV_WWIV_TODAY_S_CONNECTIONS ||
           screen == DISPLAY_WWIV_TIME_LEFT || screen == DISPLAY_MAIN_MENU ||
           screen == DISPLAY_MAIN_PROMPT || screen == DISPLAY_VAULT_PROMPT ||
           screen == DISPLAY_AUTH_PASSWORD_CONFIRM || screen == DISPLAY_AUTH_PASSWORD_CURRENT ||
           screen == DISPLAY_AUTH_PASSWORD_NEW || screen == DISPLAY_CHAT_MENU ||
           screen == DISPLAY_DELETE_CONFIRM || screen == DISPLAY_DIALOG_MAIL_TO ||
           screen == DISPLAY_DIALOG_NEWS_DATE || screen == DISPLAY_EDITOR_BODY_PROMPT ||
           screen == DISPLAY_EDITOR_HELP || screen == DISPLAY_EDITOR_PROMPT ||
           screen == DISPLAY_FILES_MENU || screen == DISPLAY_FILE_BATCH_MENU ||
           screen == DISPLAY_FILE_BATCH_PROMPT || screen == DISPLAY_FILE_ID_PROMPT ||
           screen == DISPLAY_GAMES_MENU || screen == DISPLAY_ID_PROMPT ||
           screen == DISPLAY_MAIL_MENU || screen == DISPLAY_MAIL_PROMPT ||
           screen == DISPLAY_PROTOCOL_CHOICES || screen == DISPLAY_PROTOCOL_PROMPT ||
           screen == DISPLAY_READER_MENU || screen == DISPLAY_READER_MORE ||
           screen == DISPLAY_READER_PROMPT || screen == DISPLAY_READ_START_PROMPT ||
           screen == DISPLAY_SETTINGS_MENU || screen == DISPLAY_SIGN_IN_MENU ||
           screen == DISPLAY_XMODEM_UPLOAD_HINT;
}

static int stock_wani_bbs(DisplayScreen screen) {
    return screen == DISPLAY_EDITOR_CANCEL_PROMPT || screen == DISPLAY_EDITOR_PROMPT ||
           screen == DISPLAY_ID_PROMPT ||
           (screen >= DISPLAY_WANI_SIGNATURE_INSERT_FAILED &&
            screen <= DISPLAY_WANI_SIGNATURE_MANUAL) ||
           (screen >= DISPLAY_AUTH_PASSWORD_CURRENT && screen <= DISPLAY_AUTH_PASSWORD_CONFIRM) ||
           screen == DISPLAY_AUTH_PASSWORD_CHANGE_FAILED ||
           screen == DISPLAY_AUTH_PASSWORD_CHANGED ||
           (screen >= DISPLAY_ARTICLE_LIST_HEADING && screen <= DISPLAY_ARTICLE_LIST_FOOTER) ||
           screen == DISPLAY_READER_HEADING ||
           (screen >= DISPLAY_WANI_TOPIC_HEADING && screen <= DISPLAY_WANI_TOPIC_NUMBER) ||
           (screen >= DISPLAY_WANI_INDEX_END && screen <= DISPLAY_WANI_MANAGE_FAILED) ||
           (screen >= DISPLAY_WANI_SEQUENCE_POSITION &&
            screen <= DISPLAY_WANI_PERSONAL_INSERT_ERROR) ||
           screen == DISPLAY_SIGN_IN_MENU || screen == DISPLAY_MAIN_MENU ||
           screen == DISPLAY_BOARD_LIST || screen == DISPLAY_FILES_MENU ||
           screen == DISPLAY_MAIL_MENU || screen == DISPLAY_SETTINGS_MENU ||
           screen == DISPLAY_CHAT_MENU || screen == DISPLAY_GAMES_MENU ||
           screen == DISPLAY_WANI_TRAVERSAL_HELP || screen == DISPLAY_WANI_TOPIC_HELP ||
           screen == DISPLAY_EDITOR_HELP || screen == DISPLAY_BOARD_MENU;
}

static int stock_net_cock(DisplayScreen screen) {
    return screen == DISPLAY_HEADING_NET_COCK_NET_COCK_PROGRAM_BOARD ||
           screen == DISPLAY_HEADING_NET_COCK_INBOX ||
           screen == DISPLAY_HEADING_NET_COCK_SENT_MAIL ||
           (screen >= DISPLAY_NET_EMPTY_PEERS && screen <= DISPLAY_ID_PROMPT) ||
           screen == DISPLAY_NET_TOPIC_ROW || screen == DISPLAY_AUTH_PASSWORD_CHANGE_FAILED ||
           (screen >= DISPLAY_AUTH_PASSWORD_CURRENT && screen <= DISPLAY_AUTH_PASSWORD_CONFIRM) ||
           screen == DISPLAY_NET_LOGIN_DETAIL ||
           (screen >= DISPLAY_NET_SCAN_BOARD && screen <= DISPLAY_NET_EXTENSIONS) ||
           screen == DISPLAY_EDITOR_CONFIRM_PROMPT || screen == DISPLAY_EDITOR_PROMPT ||
           screen == DISPLAY_EDITOR_BODY_PROMPT || screen == DISPLAY_EDIT_ARTICLE_TITLE ||
           screen == DISPLAY_DIALOG_MAIL_TO || screen == DISPLAY_FILE_DESCRIPTION ||
           screen == DISPLAY_DELETE_CONFIRM || screen == DISPLAY_FILE_BATCH_PROMPT ||
           screen == DISPLAY_READER_PROMPT || screen == DISPLAY_MAIL_PROMPT ||
           screen == DISPLAY_VAULT_PROMPT || screen == DISPLAY_CHAT_PROMPT ||
           screen == DISPLAY_GAME_PROMPT || screen == DISPLAY_BATCH_STATUS ||
           screen == DISPLAY_BATCH_STATUS_ROW || screen == DISPLAY_READER_HEADING ||
           screen == DISPLAY_SUBSCRIPTION_ROW || screen == DISPLAY_BOARD_LIST_HEADING ||
           screen == DISPLAY_BOARD_LIST_ROW ||
           (screen >= DISPLAY_ARTICLE_LIST_HEADING && screen <= DISPLAY_ARTICLE_LIST_FOOTER) ||
           screen == DISPLAY_NET_COMMAND_HELP || screen == DISPLAY_MAIN_MENU ||
           screen == DISPLAY_NET_BOARDS_CATEGORY || screen == DISPLAY_NET_MAIL_CATEGORY ||
           screen == DISPLAY_NET_CHAT_CATEGORY || screen == DISPLAY_NET_REGISTRATION_CATEGORY ||
           screen == DISPLAY_SIGN_IN_MENU || screen == DISPLAY_BOARD_LIST ||
           screen == DISPLAY_READER_MENU || screen == DISPLAY_MAIL_MENU ||
           screen == DISPLAY_FILES_MENU || screen == DISPLAY_CHAT_MENU ||
           screen == DISPLAY_GAMES_MENU || screen == DISPLAY_SETTINGS_MENU ||
           screen == DISPLAY_FILE_BATCH_MENU || screen == DISPLAY_EDITOR_CONFIRM;
}

static int stock_vs(DisplayScreen screen) {
    return (screen >= DISPLAY_VS_SCAN_TARGET_ROW && screen <= DISPLAY_VS_BATCH_FILE) ||
           screen == DISPLAY_ARTICLE_BODY_HEADER || screen == DISPLAY_VS_SCAN_START ||
           screen == DISPLAY_VS_NEWS_ORDER || screen == DISPLAY_BOARD_AREA_PROMPT ||
           screen == DISPLAY_BOARD_SELECT_PROMPT || screen == DISPLAY_CHAT_PROMPT ||
           screen == DISPLAY_DELETE_CONFIRM || screen == DISPLAY_EDITOR_CONFIRM_PROMPT ||
           screen == DISPLAY_EDITOR_PROMPT || screen == DISPLAY_FILE_BATCH_PROMPT ||
           screen == DISPLAY_GAME_PROMPT || screen == DISPLAY_ID_PROMPT ||
           screen == DISPLAY_MAIL_PROMPT || screen == DISPLAY_MAIN_PROMPT ||
           screen == DISPLAY_MANAGE_PROMPT || screen == DISPLAY_READER_PROMPT ||
           screen == DISPLAY_READ_START_PROMPT || screen == DISPLAY_UI_HELP_DETAILS ||
           screen == DISPLAY_VAULT_PROMPT || screen == DISPLAY_VS_DIRECT_PROMPT ||
           screen == DISPLAY_VS_FINDER_PROMPT || screen == DISPLAY_VS_NEWS_PROMPT ||
           screen == DISPLAY_VS_POINTER_DATE_PROMPT || screen == DISPLAY_VS_POINTER_PROMPT ||
           screen == DISPLAY_VS_POST_BOARD_PROMPT || screen == DISPLAY_VS_POST_PARENT_PROMPT ||
           screen == DISPLAY_VS_PREFERENCES_PROMPT || screen == DISPLAY_VS_USER_PROMPT ||
           screen == DISPLAY_MAIN_MENU || screen == DISPLAY_BOARD_LIST ||
           screen == DISPLAY_BOARD_MENU || screen == DISPLAY_READER_MENU ||
           screen == DISPLAY_MAIL_MENU || screen == DISPLAY_FILES_MENU ||
           screen == DISPLAY_CHAT_MENU || screen == DISPLAY_GAMES_MENU ||
           screen == DISPLAY_SETTINGS_MENU || screen == DISPLAY_EDITOR_HELP ||
           screen == DISPLAY_EDITOR_CONFIRM || screen == DISPLAY_VS_NEWS_MENU ||
           screen == DISPLAY_VS_POINTER || screen == DISPLAY_VS_POINTER_DATE ||
           screen == DISPLAY_VS_DIRECT_MENU || screen == DISPLAY_VS_DIRECT_HELP ||
           screen == DISPLAY_VS_BOARD_PREFS || screen == DISPLAY_VS_FILE_FINDER ||
           screen == DISPLAY_FILE_BATCH_MENU;
}

/* These rules restrict the automatic stock catalog only. Configured
 * directories can supply any known screen, including a UI-specific override. */
static int stock_menu(const char *ui, DisplayScreen screen) {
    if (!strcmp(ui, "common") &&
        (screen == DISPLAY_ACTIVITY_LOG_HEADING || screen == DISPLAY_ACTIVITY_LOG_ROW ||
         screen == DISPLAY_ACTIVITY_STATS || screen == DISPLAY_ACTIVITY_FOOTER ||
         screen == DISPLAY_GUIDE_RT_HISTORY_EMPTY)) {
        return 1;
    }
    if (screen == DISPLAY_MANAGE_RESULT) {
        return !strcmp(ui, "common") || !strcmp(ui, "wani-bbs");
    }
    if (screen <= DISPLAY_SYSINFO) {
        return !strcmp(ui, "common");
    }
    if (!strcmp(ui, "common")) {
        return (screen >= DISPLAY_DIALOG_PASSWORD_CHANGED &&
                screen <= DISPLAY_DIALOG_WWIV_NEWS_COMPLETE) ||
               screen == DISPLAY_PANEL_MANAGEMENT ||
               (screen >= DISPLAY_SHARED_LOGIN_PROMPT && screen <= DISPLAY_SHARED_MANAGE) ||
               screen == DISPLAY_CONFERENCE_PROMPT || screen == DISPLAY_AUTH_PASSWORD_PROMPT ||
               (screen >= DISPLAY_UI_HINT && screen <= DISPLAY_LN_VAULT) ||
               screen == DISPLAY_TALK_MENU || screen == DISPLAY_BOARD_LIST_FOOTER;
    }
    if (!strcmp(ui, "ktbbs")) {
        return stock_ktbbs(screen);
    }
    if (!strcmp(ui, "big-model")) {
        return stock_big_model(screen);
    }
    if (!strcmp(ui, "mmm")) {
        return stock_mmm(screen);
    }
    if (!strcmp(ui, "mash")) {
        return stock_mash(screen);
    }
    if (!strcmp(ui, "rtbbs")) {
        return stock_rtbbs(screen);
    }
    if (!strcmp(ui, "erika-k")) {
        return stock_erika_k(screen);
    }
    if (!strcmp(ui, "wwiv")) {
        return stock_wwiv(screen);
    }
    if (!strcmp(ui, "wani-bbs")) {
        return stock_wani_bbs(screen);
    }
    if (!strcmp(ui, "net-cock")) {
        return stock_net_cock(screen);
    }
    if (!strcmp(ui, "vs")) {
        return stock_vs(screen);
    }
    return 0;
}

/* Shared defaults fill an absent UI slot only. Never substitute a common
 * file for an invalid override, or skip the RTBBS error catalog. */
static int load_screen(DisplayResources *catalog, const ResourceSource *source,
                       const char *directory, size_t lang, DisplayScreen screen) {
    size_t ui = source->ui;
    int common = ui == catalog->ui_count;
    const char *name = common ? "common" : catalog->uis[ui];
    int shared = source->stock_only && !common && shared_stock_menu(name, screen);
    if (source->stock_only && screen != DISPLAY_LANGUAGE_CHANGED && !shared &&
        !stock_menu(name, screen)) {
        return 1;
    }
    if (!load_resource(catalog, source, directory, lang, screen, "messages.txt")) {
        return 0;
    }
    if (screen == DISPLAY_LANGUAGE_CHANGED && !strcmp(name, "rtbbs") &&
        !load_resource(catalog, source, directory, lang, screen, "errors.txt")) {
        return 0;
    }
    if (shared && !slot(catalog, source->layer, ui, lang, screen)->source) {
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
            display_resources_free(next);
            return 0;
        }
    }
    add_language(next, "ja", 1);
    add_language(next, "en", 1);
    for (size_t layer = 0; !stock_only && layer < 2; layer++) {
        if (roots[layer] && !load_languages(next, roots[layer])) {
            display_resources_free(next);
            return 0;
        }
    }
    size_t count = 2 * (ui_count + 1) * next->language_count * DISPLAY_SCREEN_COUNT;
    next->site = calloc(count, sizeof(*next->site));
    if (!next->site) {
        display_resources_free(next);
        return 0;
    }
    for (size_t layer = 0; layer < 2; layer++) {
        if (!roots[layer]) {
            continue;
        }
        for (size_t ui = 0; ui <= ui_count; ui++) {
            const ResourceSource source = {
                .root = roots[layer], .layer = layer, .ui = ui, .stock_only = stock_only};
            if (!load_ui(next, &source)) {
                display_resources_free(next);
                return 0;
            }
        }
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
    static const char *const uis[] = {"rtbbs",    "mash", "mmm",   "net-cock",  "vs",
                                      "wani-bbs", "wwiv", "ktbbs", "big-model", "erika-k"};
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
                return load_catalog(out, root, NULL, uis, sizeof(uis) / sizeof(*uis), 1);
            }
        }
    }
    for (size_t i = 0; i < sizeof(installed) / sizeof(*installed); i++) {
        if (valid_root(installed[i])) {
            return load_catalog(out, installed[i], NULL, uis, sizeof(uis) / sizeof(*uis), 1);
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
        char *parent = strrchr(code, '-');
        if (parent) {
            *parent = 0;
        } else if (strcmp(code, "en")) {
            strcpy(code, "en");
        } else {
            return NULL;
        }
    }
}

int display_resources_prefer_panel(const DisplayResources *catalog, DisplayScreen menu,
                                   DisplayScreen panel, const char *profile, const char *language) {
    if (!catalog || !panel_definition(panel)) {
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
    if (panel_definition(screen) || screen == DISPLAY_MMM_SELECTOR_KEY) {
        caps = (DisplayCapabilities){0};
    }
    unsigned theme = (unsigned)view->theme;
    caps.palette =
        &catalog->palettes[display_theme_valid(view->theme) ? theme : DISPLAY_THEME_DEFAULT];
    return display_template_render(item->source, item->length, values, DISPLAY_FIELD_COUNT, caps,
                                   out, capacity, NULL);
}
