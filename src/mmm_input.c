#include "mmm_input.h"
#include "bounded_text.h"
#include "command_word.h"
#include "decimal_input.h"
#include <string.h>

static const struct {
    const char *name;
    MmmCommand command;
    int auth;
} commands[] = {{"login", MMM_LOGIN, 0},
                {"register", MMM_REGISTER, 0},
                {"off", MMM_OFF, 0},
                {"ui", MMM_UI, 0},
                {"logout", MMM_LOGOUT, 1},
                {"notes", MMM_NOTES, 1},
                {"go", MMM_GO, 1},
                {"open", MMM_OPEN, 1},
                {"post", MMM_POST, 1},
                {"mail", MMM_MAIL, 1},
                {"filer", MMM_FILER, 1},
                {"chat", MMM_CHAT, 1},
                {"term", MMM_TERM, 1},
                {"profile", MMM_PROFILE, 1},
                {"games", MMM_GAMES, 1},
                {"new", MMM_NEW, 1},
                {"setsequencer", MMM_SEQUENCER, 1},
                {"scanlist", MMM_SCANLIST, 1},
                {"boardlabel", MMM_BOARDLABEL, 1},
                {"draft", MMM_DRAFT, 1},
                {"retitle", MMM_RETITLE, 1},
                {"withdraw", MMM_WITHDRAW, 1},
                {"manage", MMM_MANAGE, 1},
                {"pfile", MMM_PFILE, 1},
                {"regsign", MMM_SIGNATURE, 1},
                {"talk", MMM_TALK, 1}};

MmmStreamAction mmm_stream_key(unsigned char ch, int ktbbs, int continuous, int paused) {
    enum { STREAM_CTRL_C = 3, STREAM_CTRL_D = 4, STREAM_XON = 17, STREAM_XOFF = 19 };
    int pause = ktbbs ? (ch == 'c' || ch == 'C' || ch == STREAM_CTRL_C)
                      : (ch != ' ' && ch != STREAM_XON && ch != STREAM_XOFF);
    if (continuous && pause) {
        return MMM_STREAM_PAUSE;
    }
    if (!paused) {
        return MMM_STREAM_IGNORE;
    }
    if (ktbbs ? (ch == 'y' || ch == 'Y') : (ch == 'c' || ch == 'C')) {
        return MMM_STREAM_RESUME;
    }
    if (ktbbs ? (ch == 'n' || ch == 'N' || ch == '0')
              : (ch == 'q' || ch == '/' || ch == STREAM_CTRL_D)) {
        return MMM_STREAM_QUIT;
    }
    return MMM_STREAM_IGNORE;
}

MmmReadKey mmm_read_key(unsigned char ch, int index) {
    static const MmmReadAction common[] = {
        ['q'] = MMM_READ_QUIT,    [4] = MMM_READ_QUIT,      ['?'] = MMM_READ_HELP,
        ['&'] = MMM_READ_HELP,    ['w'] = MMM_READ_POST,    ['b'] = MMM_READ_NOTE,
        ['l'] = MMM_READ_UNREAD,  ['\t'] = MMM_READ_UNREAD, ['L'] = MMM_READ_UNREAD_ALL,
        ['='] = MMM_READ_BASE,    [12] = MMM_READ_REFRESH,  ['v'] = MMM_READ_REFRESH,
        ['X'] = MMM_READ_REFRESH, [' '] = MMM_READ_NEXT,    ['\r'] = MMM_READ_NEXT,
        [24] = MMM_READ_NEXT,     [8] = MMM_READ_PREVIOUS,  [127] = MMM_READ_PREVIOUS,
        [5] = MMM_READ_PREVIOUS,  ['*'] = MMM_READ_LAST,    ['f'] = MMM_READ_FIND,
        ['F'] = MMM_READ_REPEAT,
    };
    static const MmmReadAction article[] = {
        ['>'] = MMM_READ_NEXT,
        ['<'] = MMM_READ_PREVIOUS,
        ['+'] = MMM_READ_NEXT_NOTE,
        ['j'] = MMM_READ_NEXT_NOTE,
        ['-'] = MMM_READ_PREVIOUS_NOTE,
        ['t'] = MMM_READ_TITLES,
        ['p'] = MMM_READ_PARENT,
        ['s'] = MMM_READ_SAVE,
        ['i'] = MMM_READ_INDEX,
        ['\''] = MMM_READ_FIND_RESPONSE,
        ['"'] = MMM_READ_REPEAT_RESPONSE,
    };
    if (ch >= '1' && ch <= (index ? '8' : '9')) {
        return (MmmReadKey){MMM_READ_NUMBER, (unsigned)(ch - '0')};
    }
    MmmReadAction action = MMM_READ_IGNORE;
    if (ch < sizeof(common) / sizeof(common[0])) {
        action = common[ch];
    }
    if (!index && action == MMM_READ_IGNORE && ch < sizeof(article) / sizeof(article[0])) {
        action = article[ch];
    }
    return (MmmReadKey){action, 0};
}

static int space(char ch) {
    return ch == ' ' || ch == '\t';
}

static const char *skip_space(const char *text) {
    while (space(*text)) {
        text++;
    }
    return text;
}

MashInput mash_parse(const char *line) {
    static const struct {
        const char *name;
        MashCommand command;
    } commands[] = {{"bbs", MASH_BBS},           {"setup", MASH_SETUP},   {"pprof", MASH_PROFILES},
                    {"whoami", MASH_MY_PROFILE}, {"who", MASH_WHO},       {"w", MASH_WHO},
                    {"map", MASH_MAP},           {"manual", MASH_MANUAL}, {"cmdlst", MASH_COMMANDS},
                    {"others", MASH_OTHERS},     {"readnews", MASH_NEWS}, {"sets", MASH_SEQUENCER},
                    {"bye", MASH_BYE},           {"!", MASH_WIRE},        {"$", MASH_SYSOP},
                    {"version", MASH_VERSION},   {"v", MASH_VERSION},     {"c", MASH_CHAT}};
    line = skip_space(line);
    size_t length = strcspn(line, " \t");
    const char *arg = skip_space(line + length);
    for (size_t i = 0; i < sizeof(commands) / sizeof(*commands); i++) {
        if (command_match_name(line, length, commands[i].name) == COMMAND_NAME_EXACT) {
            return (MashInput){commands[i].command, arg};
        }
    }
    return (MashInput){0};
}

const char *mash_menu_command(int others, uint32_t n) {
    static const char *const main[] = {NULL,    "mail",   "bbs",         "setup",  "pprof",
                                       "filer", "others", "off",         "whoami", "manual",
                                       "map",   NULL,     "readnews -n", "new -n", "talk -n"};
    static const char *const online[] = {NULL, "who", "chat", "talk", "games"};
    if (others) {
        return n < sizeof(online) / sizeof(*online) ? online[n] : NULL;
    }
    return n < sizeof(main) / sizeof(*main) ? main[n] : NULL;
}

int mmm_number(const char *text, uint32_t *out) {
    const char *end = decimal_prefix(text, 1, UINT32_MAX, out);
    return end && !*end;
}

int mmm_board_number(const char *text, uint32_t *out) {
    return mmm_number(*text == '#' ? text + 1 : text, out);
}

int mmm_number_or(const char *text, uint32_t fallback, uint32_t *out) {
    if (*text) {
        return mmm_number(text, out);
    }
    *out = fallback;
    return 1;
}

MmmPfileInput mmm_pfile_parse(const char *arg) {
    static const struct {
        const char *option;
        MmmPfileAction action;
    } options[] = {{"", MMM_PFILE_USAGE},           {"-bin", MMM_PFILE_RECEIVE_BINARY},
                   {"-get", MMM_PFILE_SEND_BINARY}, {"-d confirm", MMM_PFILE_CLEAR},
                   {"-t", MMM_PFILE_SHOW},          {"-e", MMM_PFILE_EDIT}};
    if (!strcmp(arg, "-b") || !strncmp(arg, "-b ", 3)) {
        return (MmmPfileInput){MMM_PFILE_RECEIVE_TEXT, arg + (arg[2] ? 3 : 2)};
    }
    for (size_t i = 0; i < sizeof(options) / sizeof(options[0]); i++) {
        if (!strcmp(arg, options[i].option)) {
            return (MmmPfileInput){.action = options[i].action};
        }
    }
    return (MmmPfileInput){.action = MMM_PFILE_INVALID};
}

MmmPfileSize mmm_pfile_size(const char *text, uint32_t *out) {
    if (!*text) {
        return MMM_PFILE_SIZE_REQUIRED;
    }
    /* The size hint applies when only the last digit crosses the limit.
     * Every accepted prefix before that digit must fit in the file. */
    uint32_t value;
    if (!decimal_bounded_field(text, 0, MMM_PFILE_MAX * 10u + 9u, &value)) {
        return MMM_PFILE_SIZE_INVALID;
    }
    if (value > MMM_PFILE_MAX) {
        return MMM_PFILE_SIZE_REQUIRED;
    }
    *out = value;
    return MMM_PFILE_SIZE_OK;
}

const char *mmm_number_tail(const char *text, MmmNumberField field, uint32_t *number) {
    if (field == MMM_FIELD_BOARD && *text == '#') {
        text++;
    }
    uint32_t value;
    const char *end = decimal_prefix(text, 1, UINT32_MAX, &value);
    if (!end || (*end && !space(*end)) || (field == MMM_FIELD_MASH_WIRE && end - text > 10)) {
        return NULL;
    }
    *number = value;
    return skip_space(end);
}

MmmMailNumber mmm_mail_number(const char *verb, const char *argument) {
    static const struct {
        const char *verb;
        MmmMailAction action;
    } commands[] = {
        {"read", MMM_MAIL_READ}, {"reply", MMM_MAIL_REPLY},    {"save", MMM_MAIL_SAVE},
        {"get", MMM_MAIL_GET},   {"getall", MMM_MAIL_GET_ALL},
    };
    uint32_t number = 0;
    if (!strcmp(verb, "files")) {
        if (*argument && !mmm_number(argument, &number)) {
            return (MmmMailNumber){MMM_MAIL_INVALID, 0};
        }
        return (MmmMailNumber){MMM_MAIL_FILES, number};
    }
    if (!strcmp(verb, "delete") || !strcmp(verb, "killmail")) {
        const char *confirm = mmm_number_tail(argument, MMM_FIELD_NUMBER, &number);
        if (!confirm || strcmp(confirm, "confirm")) {
            return (MmmMailNumber){MMM_MAIL_INVALID, 0};
        }
        MmmMailAction action = !strcmp(verb, "delete") ? MMM_MAIL_DELETE : MMM_MAIL_KILL;
        return (MmmMailNumber){action, number};
    }
    if (!*argument && mmm_number(verb, &number)) {
        return (MmmMailNumber){MMM_MAIL_READ, number};
    }
    for (size_t i = 0; i < sizeof(commands) / sizeof(*commands); i++) {
        if (!strcmp(verb, commands[i].verb) && mmm_number(argument, &number)) {
            return (MmmMailNumber){commands[i].action, number};
        }
    }
    return (MmmMailNumber){MMM_MAIL_UNMATCHED, 0};
}

int mmm_ui_text_valid(const char *text, size_t limit) {
    return bounded_text_line(text, limit);
}

int mmm_filer_field_valid(const char *value, size_t limit) {
    return bounded_text_pipe_field(value, limit);
}

MmmFileInput mmm_filer_parse(const char *verb, const char *argument, int single_file) {
    static const struct {
        const char *verb;
        MmmFileAction action;
    } verbs[] = {
        {"", MMM_FILE_LIST},         {"list", MMM_FILE_LIST},          {"cd", MMM_FILE_CD},
        {"dirs", MMM_FILE_DIRS},     {"more", MMM_FILE_MORE},          {"find", MMM_FILE_FIND},
        {"text", MMM_FILE_TEXT},     {"info", MMM_FILE_INFO},          {"add", MMM_FILE_ADD},
        {"get", MMM_FILE_GET},       {"unlock", MMM_FILE_UNLOCK},      {"put", MMM_FILE_PUT},
        {"resume", MMM_FILE_RESUME}, {"putbatch", MMM_FILE_PUT_BATCH}, {"batch", MMM_FILE_BATCH},
        {"clear", MMM_FILE_CLEAR},
    };
    MmmFileAction action = MMM_FILE_UNMATCHED;
    for (size_t i = 0; i < sizeof(verbs) / sizeof(*verbs); i++) {
        if (!strcmp(verb, verbs[i].verb)) {
            action = verbs[i].action;
            break;
        }
    }
    uint32_t id = 0;
    int valid = 1;
    switch (action) {
    case MMM_FILE_TEXT:
    case MMM_FILE_INFO:
    case MMM_FILE_ADD:
    case MMM_FILE_GET:
        valid = mmm_number(argument, &id);
        break;
    case MMM_FILE_FIND:
        valid = *argument && mmm_filer_field_valid(argument, MMM_FILE_FILTER_MAX);
        break;
    case MMM_FILE_UNLOCK:
        valid = mmm_filer_field_valid(argument, MMM_FILE_PATH_MAX);
        break;
    case MMM_FILE_PUT:
    case MMM_FILE_RESUME:
    case MMM_FILE_PUT_BATCH:
        if (action == MMM_FILE_PUT && single_file) {
            valid = mmm_ui_text_valid(argument, MMM_FILE_UPLOAD_MAX);
        } else {
            valid = mmm_filer_field_valid(argument, MMM_FILE_UPLOAD_MAX);
        }
        break;
    default:
        break;
    }
    if (!valid) {
        return (MmmFileInput){MMM_FILE_UNMATCHED, 0};
    }
    return (MmmFileInput){action, id};
}

static char *split_verb(char *line, const char *separators) {
    char *argument = command_field_split(line, separators).argument;
    command_lowercase(line);
    return argument;
}

char *mmm_split_verb(char *line) {
    return split_verb(line, " \t");
}

char *mmm_split_profile_field(char *line) {
    CommandWord field = command_field_split(line, " \t");
    command_upper_bytes(field.word, field.word, field.length);
    return field.argument;
}

/* Service names are deliberately narrower than the full mail and filer grammars. */
static MmmExtensionAction extension_action(MmmExtensionArea area, const char *verb,
                                           const char *argument) {
    static const struct {
        MmmExtensionArea area;
        const char *verb;
        MmmExtensionAction action;
        int no_argument;
    } extensions[] = {
        {MMM_LN_MAIL, "files", MMM_LN_MAIL_COMMAND, 0},
        {MMM_LN_MAIL, "upload", MMM_LN_MAIL_COMMAND, 0},
        {MMM_LN_MAIL, "resume", MMM_LN_MAIL_COMMAND, 0},
        {MMM_LN_MAIL, "get", MMM_LN_MAIL_COMMAND, 0},
        {MMM_LN_MAIL, "getall", MMM_LN_MAIL_COMMAND, 0},
        {MMM_LN_FILES, "find", MMM_LN_FILE_COMMAND, 0},
        {MMM_LN_FILES, "add", MMM_LN_FILE_COMMAND, 0},
        {MMM_LN_FILES, "batch", MMM_LN_FILE_COMMAND, 0},
        {MMM_LN_FILES, "resume", MMM_LN_FILE_COMMAND, 0},
        {MMM_LN_MAIN, "signature", MMM_LN_SIGNATURE, 0},
        {MMM_LN_MAIN, "profile", MMM_LN_PROFILE, 0},
        {MMM_LN_MAIN, "talk", MMM_LN_TALK, 1},
        {MMM_LN_MAIN, "games", MMM_LN_GAMES, 1},
        {MMM_LN_MAIN, "manage", MMM_LN_MANAGE, 1},
        {MMM_LN_MAIN, "online", MMM_LN_ONLINE, 1},
        {MMM_LN_MAIN, "call", MMM_LN_CALL, 0},
    };
    if (!*verb) {
        return MMM_LN_MENU;
    }
    if (area == MMM_LN_MAIN && !strcmp(verb, "telegram")) {
        if (!strcmp(argument, "ON") || !strcmp(argument, "on")) {
            return MMM_LN_RECEIVE_ON;
        }
        if (!strcmp(argument, "OFF") || !strcmp(argument, "off")) {
            return MMM_LN_RECEIVE_OFF;
        }
        return MMM_LN_INVALID;
    }
    for (size_t i = 0; i < sizeof(extensions) / sizeof(extensions[0]); i++) {
        if (area == extensions[i].area && !strcmp(verb, extensions[i].verb)) {
            return extensions[i].no_argument && *argument ? MMM_LN_INVALID : extensions[i].action;
        }
    }
    return MMM_LN_INVALID;
}

MmmExtension mmm_extension_parse(char *line, MmmExtensionArea area) {
    if (area == MMM_LN_NONE || command_ascii_lower(line[0]) != 'l' ||
        command_ascii_lower(line[1]) != 'n' || (line[2] && line[2] != ' ')) {
        return (MmmExtension){.action = MMM_LN_UNMATCHED};
    }
    /* Unlike ordinary MMM verbs, LN never treats a tab as a separator. */
    char *verb = line + 2 + strspn(line + 2, " ");
    char *arg = split_verb(verb, " ");
    return (MmmExtension){extension_action(area, verb, arg), verb, arg};
}

/* Only -b takes a suffix. -i leaves the mode alone, including after -s or -x. */
static int open_option(const char *option, MmmOpen *out) {
    unsigned char key = command_ascii_lower((unsigned char)option[1]);
    if (!key || (key != 'b' && option[2])) {
        return 0;
    }
    switch (key) {
    case 'i':
        return 1;
    case 'n':
        if (out->continuous) {
            return 0;
        }
        out->continuous = 1;
        return 1;
    case 'a':
        if (out->all) {
            return 0;
        }
        out->all = 1;
        return 1;
    case 's':
    case 'x':
        if (out->mode != MMM_OPEN_INDEX) {
            return 0;
        }
        out->mode = key == 's' ? MMM_OPEN_NEW : MMM_OPEN_NEW_OR_INDEX;
        return 1;
    case 'b':
        if (out->mode != MMM_OPEN_INDEX || !mmm_number(option + 2, &out->article)) {
            return 0;
        }
        out->mode = MMM_OPEN_ARTICLE;
        return 1;
    default:
        return 0;
    }
}

int mmm_open_parse(char *arg, MmmOpen *out) {
    *out = (MmmOpen){.mode = MMM_OPEN_INDEX};
    while (*arg == '-') {
        char *next = command_field_split(arg, " \t").argument;
        if (!open_option(arg, out)) {
            return 0;
        }
        arg = next;
    }
    out->board = arg;
    return (!out->all || out->continuous) && (!out->continuous || out->mode == MMM_OPEN_INDEX);
}

/* Store the selector as supplied. Board lookup and wildcard expansion belong
 * to the traversal, after current access rights are known. */
static int scan_target(const char *arg, MmmScanMode mode, MmmBoardTarget *target) {
    target->mode = mode;
    if (*arg == '!') {
        if (mode != MMM_SCAN_NEW) {
            return 0;
        }
        target->exclude = 1;
        arg++;
    }
    if (*arg == '*' && !arg[1]) {
        strcpy(target->label, "*");
        return 1;
    }
    if (*arg != '@') {
        return mmm_board_number(arg, &target->board);
    }
    size_t n = strlen(arg + 1);
    if (!n || n > MMM_LABEL_MAX) {
        return 0;
    }
    memcpy(target->label, arg + 1, n + 1);
    return 1;
}

int mmm_scanlist_parse(char *arg, MmmScanTargets *out) {
    memset(out, 0, sizeof(*out));
    while (space(*arg)) {
        arg++;
    }
    while (*arg) {
        if (out->count == MMM_SCAN_MAX) {
            return 0;
        }
        char *next = command_field_split(arg, " \t").argument;
        MmmScanMode mode = MMM_SCAN_NEW;
        if (!strcmp(arg, "-i") || !strcmp(arg, "-s") || !strcmp(arg, "-x")) {
            mode = arg[1] == 'i'   ? MMM_SCAN_INDEX
                   : arg[1] == 'x' ? MMM_SCAN_FALLBACK
                                   : MMM_SCAN_NEW;
            if (!*next) {
                return 0;
            }
            arg = next;
            next = command_field_split(arg, " \t").argument;
        }
        MmmBoardTarget *target = &out->targets[out->count++];
        if (!scan_target(arg, mode, target)) {
            return 0;
        }
        arg = next;
    }
    return out->count != 0;
}

int mmm_scanlist_update(char *argument, MmmScanTargets *out) {
    char *entries = mmm_split_verb(argument);
    if (!strcmp(argument, "set")) {
        return mmm_scanlist_parse(entries, out);
    }
    if (*entries || (strcmp(argument, "reset") && strcmp(argument, "-d"))) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    return 1;
}

int mash_news_open(const char *argument, MmmOpen *out) {
    if (*argument && strcmp(argument, "-n")) {
        return 0;
    }
    int continuous = *argument != 0;
    *out = (MmmOpen){
        .mode = MMM_OPEN_INDEX, .board = "@mash-news", .continuous = continuous, .all = continuous};
    return 1;
}

static size_t trim_end(char *line, size_t length) {
    while (length && space(line[length - 1])) {
        line[--length] = 0;
    }
    return length;
}

int mash_sequence_argument(const char *argument, char out[MASH_SEQUENCE_BYTES + 1]) {
    size_t length = strlen(argument);
    if (length > MASH_SEQUENCE_BYTES) {
        return 0;
    }
    memcpy(out, argument, length + 1);
    trim_end(out, length);
    return 1;
}

/* Only commands available in this mode participate in ambiguity.
 * A later exact name always takes precedence over earlier prefixes. */
static MmmCommand resolve_verb(const char *verb, MmmInputMode mode) {
    int authenticated = mode == MMM_INPUT_MAIN || mode == MMM_INPUT_MEMBER;
    size_t length = strlen(verb);
    MmmCommand candidate = MMM_UNKNOWN;
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
        if (commands[i].auth && !authenticated) {
            continue;
        }
        CommandNameMatch match = command_match_name(verb, length, commands[i].name);
        if (match == COMMAND_NAME_EXACT) {
            return commands[i].command;
        }
        if (match == COMMAND_NAME_PREFIX) {
            candidate = candidate == MMM_UNKNOWN ? commands[i].command : MMM_AMBIGUOUS;
        }
    }
    return candidate;
}

MmmInput mmm_parse(char *line, MmmInputMode mode) {
    static const MmmCommand main_choices[] = {
        MMM_MAIL, MMM_NOTES, MMM_FILER, MMM_CHAT, MMM_TERM, MMM_GAMES, MMM_OFF,
    };
    while (space(*line)) {
        line++;
    }
    size_t n = trim_end(line, strlen(line));
    if (!n) {
        return (MmmInput){.command = MMM_MENU};
    }
    if (n == 1) {
        if (*line == '/') {
            return (MmmInput){.command = MMM_HOME};
        }
        if (*line == '.') {
            return (MmmInput){.command = MMM_UP};
        }
        if (*line == '?') {
            return (MmmInput){.command = MMM_HELP};
        }
    }
    uint32_t selection;
    if (mmm_number(line, &selection)) {
        if (mode == MMM_INPUT_MAIN && selection <= sizeof(main_choices) / sizeof(main_choices[0])) {
            /* A positive menu choice has the same empty argument as the named command. */
            return (MmmInput){.command = main_choices[selection - 1], .argument = line + n};
        }
        return (MmmInput){.command = MMM_NUMBER, .number = selection};
    }
    char *argument = mmm_split_verb(line);
    return (MmmInput){.command = resolve_verb(line, mode),
                      .argument = argument,
                      .usage = !strcmp(argument, "-?")};
}

/* Leave an omitted endpoint at its default. Unconsumed text belongs to
 * the editor command, which may use it as a search and replacement pair. */
static const char *endpoint(const char *p, uint32_t lines, uint32_t *value) {
    if (*p == '$') {
        *value = lines;
        return skip_space(p + 1);
    }
    const char *end = decimal_prefix(p, 1, UINT32_MAX, value);
    return end ? skip_space(end) : p;
}

int mmm_range(const char *text, uint32_t lines, uint32_t *first, uint32_t *last, int *complement,
              const char **tail) {
    const char *p = skip_space(text);
    *complement = *p == '!';
    if (*complement) {
        p = skip_space(p + 1);
    }
    *first = 1;
    *last = lines;
    const char *end = endpoint(p, lines, first);
    if (*end == ',') {
        end = endpoint(skip_space(end + 1), lines, last);
    } else if (end != p) {
        *last = *first;
    }
    *tail = end;
    return lines && *first && *first <= *last && *last <= lines;
}

MmmEditInput mmm_edit_parse(char *text, uint32_t lines, uint32_t *insert_at) {
    const MmmEditInput help = {.action = MMM_EDIT_HELP};
    if (!strcmp(text, "a") || !strcmp(text, "u")) {
        *insert_at = lines + 1;
        return (MmmEditInput){.action = MMM_EDIT_INPUT, .numbered = *text == 'a'};
    }
    if (*text == 'i') {
        uint32_t end = lines + 1;
        if (!mmm_number_or(skip_space(text + 1), end, insert_at) || *insert_at > end) {
            return help;
        }
        return (MmmEditInput){.action = MMM_EDIT_INPUT};
    }
    if (!*text || !strchr("lpdr", *text)) {
        return help;
    }
    MmmEditInput edit = {0};
    const char *tail;
    if (!mmm_range(text + 1, lines, &edit.first, &edit.last, &edit.complement, &tail)) {
        return help;
    }
    if (*text == 'r') {
        /* The first literal space separates the words. Keep subsequent spaces. */
        char *separator = strchr(tail, ' ');
        if (!separator || separator == tail) {
            return help;
        }
        *separator = 0;
        edit.action = MMM_EDIT_REPLACE;
        edit.needle = tail;
        edit.replacement = separator + 1;
    } else if (*tail) {
        return help;
    } else if (*text == 'd') {
        edit.action = MMM_EDIT_DELETE;
    } else if (edit.complement) {
        return help;
    } else {
        edit.action = MMM_EDIT_LIST;
        edit.numbered = *text == 'l';
    }
    return edit;
}
