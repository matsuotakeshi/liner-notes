#include "mmm_input.h"
#include "editor_core.h"
#include "terminal.h"
#include <assert.h>
#include <string.h>

static MmmInput parse_in(const char *text, MmmInputMode mode) {
    static char copy[128];
    strcpy(copy, text);
    return mmm_parse(copy, mode);
}

static MmmInput parse(const char *text, int member) {
    return parse_in(text, member ? MMM_INPUT_MEMBER : MMM_INPUT_GUEST);
}

/** @brief Only the command folds case. Nested input and scan labels keep their bytes. */
static void check_command_arguments(void) {
    for (unsigned i = 1; i <= 255; i++) {
        if (i == ' ' || i == '\t') {
            continue;
        }
        char token[] = {'A', (char)i, 'Z', ' ', 'A', (char)i, 'Z', 0};
        unsigned expected = i >= 'A' && i <= 'Z' ? i + 'a' - 'A' : i;
        assert(mmm_split_verb(token) == token + 4);
        assert(token[0] == 'a' && (unsigned char)token[1] == expected && token[2] == 'z');
        assert(!token[3] && token[4] == 'A' && (unsigned char)token[5] == i && token[6] == 'Z');
    }
    char nested[] = "SeNd\t  Mixed.Name  Text \t";
    char *rest = mmm_split_verb(nested);
    assert(!strcmp(nested, "send") && rest == nested + 7);
    assert(!strcmp(rest, "Mixed.Name  Text \t"));
    char leading[] = "\t Next";
    assert(mmm_split_verb(leading) == leading + 2 && !*leading);
    assert(!strcmp(leading + 2, "Next"));
    char single[] = "TaLk";
    assert(mmm_split_verb(single) == single + 4 && !strcmp(single, "talk"));
    MmmInput mail = parse(" \tMaIL\t  Send\tMixed.Name  Text  ", 1);
    assert(mail.command == MMM_MAIL && !strcmp(mail.argument, "Send\tMixed.Name  Text"));
    MmmInput login = parse("LoGiN \t User.Name", 0);
    assert(login.command == MMM_LOGIN && !strcmp(login.argument, "User.Name"));
    MmmInput talk = parse("TaLk\t ", 1);
    assert(talk.command == MMM_TALK && talk.argument && !*talk.argument);
    char targets[] = "-i\t @UpperCase  @Other";
    MmmScanTargets scan;
    assert(mmm_scanlist_parse(targets, &scan) && scan.count == 2);
    assert(!strcmp(scan.targets[0].label, "UpperCase"));
    assert(!strcmp(scan.targets[1].label, "Other"));
}

/** @brief Only a complete, in-range size may replace the caller's byte count. */
static void check_personal_commands(void) {
    assert(mmm_pfile_parse("").action == MMM_PFILE_USAGE);
    assert(mmm_pfile_parse("-bin").action == MMM_PFILE_RECEIVE_BINARY);
    assert(mmm_pfile_parse("-get").action == MMM_PFILE_SEND_BINARY);
    assert(mmm_pfile_parse("-d confirm").action == MMM_PFILE_CLEAR);
    assert(mmm_pfile_parse("-e").action == MMM_PFILE_EDIT);
    assert(mmm_pfile_parse("-t").action == MMM_PFILE_SHOW);

    const char arg[] = "-b  00120";
    MmmPfileInput input = mmm_pfile_parse(arg);
    assert(input.action == MMM_PFILE_RECEIVE_TEXT && input.bytes == arg + 3);
    assert(!strcmp(input.bytes, " 00120"));
    input = mmm_pfile_parse("-b");
    assert(input.action == MMM_PFILE_RECEIVE_TEXT && !*input.bytes);
    const char *invalid[] = {"-b1", "-b\t5",       "-bin 5",       "-get 5",     "-T",
                             "-d",  "-d  confirm", "-d confirm x", "-d Confirm", "-dconfirm"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        input = mmm_pfile_parse(invalid[i]);
        assert(input.action == MMM_PFILE_INVALID && !input.bytes);
    }
}

static void check_personal_size(void) {
    uint32_t size = UINT32_MAX;
    assert(mmm_pfile_size("00", &size) == MMM_PFILE_SIZE_OK && size == 0);
    assert(mmm_pfile_size("0000000000000010240", &size) == MMM_PFILE_SIZE_OK);
    assert(size == MMM_PFILE_MAX);
    const char *missing[] = {"", "10241", "000102409"};
    for (size_t i = 0; i < sizeof(missing) / sizeof(missing[0]); i++) {
        assert(mmm_pfile_size(missing[i], &size) == MMM_PFILE_SIZE_REQUIRED);
        assert(size == MMM_PFILE_MAX);
    }
    const char *invalid[] = {"102410", "10241x", "4294967296", "-1", "+1", " 1", "1 "};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        assert(mmm_pfile_size(invalid[i], &size) == MMM_PFILE_SIZE_INVALID);
        assert(size == MMM_PFILE_MAX);
    }
}

/** @brief Keep the seven main commands distinct from generic numeric selections. */
static void check_main_choices(void) {
    static const struct {
        const char *selection;
        const char *name;
        MmmCommand command;
    } choices[] = {
        {"1", "mail", MMM_MAIL}, {"2", "notes", MMM_NOTES}, {"3", "filer", MMM_FILER},
        {"4", "chat", MMM_CHAT}, {"5", "term", MMM_TERM},   {"6", "games", MMM_GAMES},
        {"7", "off", MMM_OFF},
    };
    for (size_t i = 0; i < sizeof(choices) / sizeof(choices[0]); i++) {
        MmmInput direct = parse(choices[i].name, 1);
        assert(direct.command == choices[i].command);
        assert(direct.argument && !*direct.argument && !direct.usage);
        MmmInput shortcut = parse_in(choices[i].selection, MMM_INPUT_MAIN);
        assert(shortcut.command == direct.command);
        assert(shortcut.argument && !*shortcut.argument && !shortcut.usage);
        for (int member = 0; member <= 1; member++) {
            MmmInput row = parse(choices[i].selection, member);
            assert(row.command == MMM_NUMBER && row.number == i + 1);
        }
    }
    assert(parse_in("  0003  ", MMM_INPUT_MAIN).command == MMM_FILER);
    assert(parse_in("0", MMM_INPUT_MAIN).command == MMM_UNKNOWN);
    assert(parse_in("8", MMM_INPUT_MAIN).command == MMM_NUMBER);
    assert(parse_in("4294967295", MMM_INPUT_MAIN).number == UINT32_MAX);
    assert(parse_in("7 -n", MMM_INPUT_MAIN).command == MMM_UNKNOWN);
    assert(parse("off", 0).command == MMM_OFF);
    assert(parse("7 -n", 1).command == MMM_UNKNOWN);
    assert(parse("  0003  ", 1).number == 3);
}

/** @brief LN uses a space-only grammar and never opens another area's commands. */
static void check_extensions(void) {
    static const struct {
        const char *line;
        MmmExtensionArea area;
        MmmExtensionAction action;
    } cases[] = {
        {"LN", MMM_LN_MAIN, MMM_LN_MENU},
        {"ln  ", MMM_LN_MAIL, MMM_LN_MENU},
        {"LN\tmanage", MMM_LN_MAIN, MMM_LN_UNMATCHED},
        {"LN MANAGE", MMM_LN_NONE, MMM_LN_UNMATCHED},
        {"lnx", MMM_LN_MAIN, MMM_LN_UNMATCHED},
        {"ln  MaNaGe", MMM_LN_MAIN, MMM_LN_MANAGE},
        {"ln manage x", MMM_LN_MAIN, MMM_LN_INVALID},
        {"ln online\t", MMM_LN_MAIN, MMM_LN_INVALID},
        {"ln telegram On", MMM_LN_MAIN, MMM_LN_INVALID},
        {"ln telegram ON", MMM_LN_MAIN, MMM_LN_RECEIVE_ON},
        {"ln telegram off", MMM_LN_MAIN, MMM_LN_RECEIVE_OFF},
        {"ln telegram ON", MMM_LN_FILES, MMM_LN_INVALID},
        {"ln getall 7", MMM_LN_MAIL, MMM_LN_MAIL_COMMAND},
        {"ln getall 7", MMM_LN_FILES, MMM_LN_INVALID},
        {"ln resume", MMM_LN_MAIL, MMM_LN_MAIL_COMMAND},
        {"ln resume", MMM_LN_FILES, MMM_LN_FILE_COMMAND},
        {"ln resume", MMM_LN_MAIN, MMM_LN_INVALID},
        {"ln batch", MMM_LN_FILES, MMM_LN_FILE_COMMAND},
        {"ln batch", MMM_LN_MAIL, MMM_LN_INVALID},
        {"ln delete 7 confirm", MMM_LN_MAIL, MMM_LN_INVALID},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char line[64];
        assert(strlen(cases[i].line) < sizeof(line));
        strcpy(line, cases[i].line);
        MmmExtension input = mmm_extension_parse(line, cases[i].area);
        assert(input.action == cases[i].action);
        if (input.action == MMM_LN_UNMATCHED) {
            assert(!strcmp(line, cases[i].line));
        }
    }
    char line[] = "lN  CaLl   Mixed\t Text  ";
    MmmExtension call = mmm_extension_parse(line, MMM_LN_MAIN);
    assert(call.action == MMM_LN_CALL && !strcmp(call.verb, "call"));
    assert(!strcmp(call.argument, "Mixed\t Text  "));
}

static int sink(void *ctx, const unsigned char *data, size_t size) {
    (void)ctx;
    (void)data;
    (void)size;
    return 1;
}

/** @brief Preserve the distinction between a numeric field and an entire number. */
static void check_number_fields(void) {
    uint32_t selection = 19;
    assert(mmm_number_or("", 0, &selection) && selection == 0);
    assert(mmm_number_or("", 13, &selection) && selection == 13);
    assert(mmm_number_or("002", 13, &selection) && selection == 2);
    assert(mmm_number_or("4294967295", 13, &selection) && selection == UINT32_MAX);
    assert(!mmm_number_or("0", 13, &selection));
    assert(!mmm_number_or(" ", 13, &selection));
    assert(!mmm_number_or("4294967296", 13, &selection));
    assert(!mmm_number_or("3x", 13, &selection) && selection == 3);

    static const struct {
        const char *text;
        uint32_t number;
        const char *tail;
    } cases[] = {
        {"1", 1, ""},
        {"00000000001\t Mixed  Text \t", 1, "Mixed  Text \t"},
        {"4294967295  confirm", UINT32_MAX, "confirm"},
        {"42\t \tConfirm", 42, "Confirm"},
        {"4 \t ", 4, ""},
        {" 1 text", 0, NULL},
        {"1x text", 0, NULL},
        {"1\ntext", 0, NULL},
        {"#1 text", 0, NULL},
        {"4294967296 text", 0, NULL},
        {"0 confirm", 0, NULL},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char line[64];
        assert(strlen(cases[i].text) < sizeof(line));
        strcpy(line, cases[i].text);
        const char *tail = mmm_split_verb(line);
        uint32_t number;
        assert(mmm_number(line, &number) == (cases[i].tail != NULL));
        uint32_t parsed = 99;
        const char *rest = mmm_number_tail(cases[i].text, MMM_FIELD_NUMBER, &parsed);
        if (!cases[i].tail) {
            assert(!rest && parsed == 99);
        } else {
            assert(rest == cases[i].text + (tail - line));
            assert(parsed == cases[i].number && !strcmp(rest, cases[i].tail));
        }
        if (cases[i].tail) {
            assert(number == cases[i].number && !strcmp(tail, cases[i].tail));
        }
    }
}

/** @brief A board prefix and the MASH wire digit limit apply only to their own commands. */
static void check_number_modes(void) {
    uint32_t id = 99;
    assert(!mmm_number_tail("##1 name", MMM_FIELD_BOARD, &id));
    assert(!mmm_number_tail("#1 name", MMM_FIELD_MASH_WIRE, &id));
    assert(!mmm_number_tail("00000000001 text", MMM_FIELD_MASH_WIRE, &id));
    assert(id == 99);
    const char *label = mmm_number_tail("#00000000001\t Ab.C", MMM_FIELD_BOARD, &id);
    assert(label && !strcmp(label, "Ab.C") && id == 1);
    const char *empty = mmm_number_tail("42", MMM_FIELD_BOARD, &id);
    assert(empty && !*empty && id == 42);
    const char *text = mmm_number_tail("0000000002  Send Me", MMM_FIELD_MASH_WIRE, &id);
    assert(text && !strcmp(text, "Send Me") && id == 2);
}

/** Check every byte in both contexts. Bytes outside the key sets must stay inert. */
static void check_mail_numbers(void) {
    static const struct {
        const char *verb, *argument;
        MmmMailAction action;
        uint32_t number;
    } cases[] = {
        {"read", "002", MMM_MAIL_READ, 2},
        {"00007", "", MMM_MAIL_READ, 7},
        {"7", "1", MMM_MAIL_UNMATCHED, 0},
        {"read", "1 ", MMM_MAIL_UNMATCHED, 0},
        {"read", "0", MMM_MAIL_UNMATCHED, 0},
        {"READ", "1", MMM_MAIL_UNMATCHED, 0},
        {"reply", "4294967295", MMM_MAIL_REPLY, UINT32_MAX},
        {"reply", "4294967296", MMM_MAIL_UNMATCHED, 0},
        {"save", "3", MMM_MAIL_SAVE, 3},
        {"get", "23", MMM_MAIL_GET, 23},
        {"getall", "4", MMM_MAIL_GET_ALL, 4},
        {"getall", "5x", MMM_MAIL_UNMATCHED, 0},
        {"files", "", MMM_MAIL_FILES, 0},
        {"files", "009", MMM_MAIL_FILES, 9},
        {"files", "0", MMM_MAIL_INVALID, 0},
        {"files", "2 extra", MMM_MAIL_INVALID, 0},
        {"delete", "1 confirm", MMM_MAIL_DELETE, 1},
        {"killmail", "002\t  confirm", MMM_MAIL_KILL, 2},
        {"delete", "1", MMM_MAIL_INVALID, 0},
        {"delete", "1confirm", MMM_MAIL_INVALID, 0},
        {"delete", "1 CONFIRM", MMM_MAIL_INVALID, 0},
        {"killmail", "1 confirm ", MMM_MAIL_INVALID, 0},
        {"killmail", "0 confirm", MMM_MAIL_INVALID, 0},
        {"killmail", "4294967296 confirm", MMM_MAIL_INVALID, 0},
        {"kill", "1 confirm", MMM_MAIL_UNMATCHED, 0},
        {"send", "2", MMM_MAIL_UNMATCHED, 0},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        MmmMailNumber input = mmm_mail_number(cases[i].verb, cases[i].argument);
        assert(input.action == cases[i].action && input.number == cases[i].number);
    }
}

static void check_stream_keys(void) {
    static const MmmStreamAction mmm_paused[256] = {
        ['c'] = MMM_STREAM_RESUME, ['C'] = MMM_STREAM_RESUME, ['q'] = MMM_STREAM_QUIT,
        ['/'] = MMM_STREAM_QUIT,   [4] = MMM_STREAM_QUIT,
    };
    static const MmmStreamAction kt_paused[256] = {
        ['y'] = MMM_STREAM_RESUME, ['Y'] = MMM_STREAM_RESUME, ['n'] = MMM_STREAM_QUIT,
        ['N'] = MMM_STREAM_QUIT,   ['0'] = MMM_STREAM_QUIT,
    };
    for (unsigned ch = 0; ch < 256; ch++) {
        int kt_pause = ch == 3 || ch == 'c' || ch == 'C';
        int mmm_pause = ch != 17 && ch != 19 && ch != ' ';
        for (int kt = 0; kt <= 1; kt++) {
            int pause = kt ? kt_pause : mmm_pause;
            MmmStreamAction answer = kt ? kt_paused[ch] : mmm_paused[ch];
            MmmStreamAction running = pause ? MMM_STREAM_PAUSE : MMM_STREAM_IGNORE;
            assert(mmm_stream_key(ch, kt, 0, 0) == MMM_STREAM_IGNORE);
            assert(mmm_stream_key(ch, kt, 1, 0) == running);
            assert(mmm_stream_key(ch, kt, 0, 1) == answer);
            assert(mmm_stream_key(ch, kt, 1, 1) == (pause ? MMM_STREAM_PAUSE : answer));
        }
    }
}

static void check_reader_keys(void) {
    static const struct {
        const char *keys;
        MmmReadAction action;
        int article_only;
    } groups[] = {
        {"q\004", MMM_READ_QUIT, 0},
        {"?&", MMM_READ_HELP, 0},
        {"w", MMM_READ_POST, 0},
        {"b", MMM_READ_NOTE, 0},
        {"l\t", MMM_READ_UNREAD, 0},
        {"L", MMM_READ_UNREAD_ALL, 0},
        {"=", MMM_READ_BASE, 0},
        {"\fvX", MMM_READ_REFRESH, 0},
        {" \r\030", MMM_READ_NEXT, 0},
        {"\b\177\005", MMM_READ_PREVIOUS, 0},
        {"*", MMM_READ_LAST, 0},
        {"f", MMM_READ_FIND, 0},
        {"F", MMM_READ_REPEAT, 0},
        {"12345678", MMM_READ_NUMBER, 0},
        {"9", MMM_READ_NUMBER, 1},
        {">", MMM_READ_NEXT, 1},
        {"<", MMM_READ_PREVIOUS, 1},
        {"+j", MMM_READ_NEXT_NOTE, 1},
        {"-", MMM_READ_PREVIOUS_NOTE, 1},
        {"t", MMM_READ_TITLES, 1},
        {"p", MMM_READ_PARENT, 1},
        {"s", MMM_READ_SAVE, 1},
        {"i", MMM_READ_INDEX, 1},
        {"'", MMM_READ_FIND_RESPONSE, 1},
        {"\"", MMM_READ_REPEAT_RESPONSE, 1},
    };
    for (int index = 0; index <= 1; index++) {
        MmmReadAction expected[256] = {0};
        for (size_t i = 0; i < sizeof(groups) / sizeof(groups[0]); i++) {
            if (index && groups[i].article_only) {
                continue;
            }
            for (const char *key = groups[i].keys; *key; key++) {
                expected[(unsigned char)*key] = groups[i].action;
            }
        }
        for (unsigned ch = 0; ch < 256; ch++) {
            MmmReadKey input = mmm_read_key((unsigned char)ch, index);
            assert(input.action == expected[ch]);
            assert(input.digit == (expected[ch] == MMM_READ_NUMBER ? ch - '0' : 0));
        }
    }
}

static void check_filer_commands(void) {
    static const struct {
        const char *verb;
        const char *argument;
        MmmFileAction action;
        uint32_t id;
    } cases[] = {
        {"", "", MMM_FILE_LIST, 0},
        {"list", "extra", MMM_FILE_LIST, 0},
        {"dirs", "", MMM_FILE_DIRS, 0},
        {"cd", "-", MMM_FILE_CD, 0},
        {"cd", "a|b", MMM_FILE_CD, 0},
        {"more", "", MMM_FILE_MORE, 0},
        {"find", "*.TXT", MMM_FILE_FIND, 0},
        {"find", "", MMM_FILE_UNMATCHED, 0},
        {"find", "a|b", MMM_FILE_UNMATCHED, 0},
        {"find", "a\tb", MMM_FILE_UNMATCHED, 0},
        {"text", "00001", MMM_FILE_TEXT, 1},
        {"info", "4294967295", MMM_FILE_INFO, UINT32_MAX},
        {"add", "17", MMM_FILE_ADD, 17},
        {"get", "300", MMM_FILE_GET, 300},
        {"text", "0", MMM_FILE_UNMATCHED, 0},
        {"info", "4294967296", MMM_FILE_UNMATCHED, 0},
        {"get", "1 2", MMM_FILE_UNMATCHED, 0},
        {"add", "1x", MMM_FILE_UNMATCHED, 0},
        {"unlock", "", MMM_FILE_UNLOCK, 0},
        {"unlock", "Bad|Path", MMM_FILE_UNMATCHED, 0},
        {"put", "", MMM_FILE_PUT, 0},
        {"put", "a\177", MMM_FILE_UNMATCHED, 0},
        {"putbatch", "Memo", MMM_FILE_PUT_BATCH, 0},
        {"putbatch", "a|b", MMM_FILE_UNMATCHED, 0},
        {"resume", "", MMM_FILE_RESUME, 0},
        {"resume", "a|b", MMM_FILE_UNMATCHED, 0},
        {"batch", "", MMM_FILE_BATCH, 0},
        {"clear", "", MMM_FILE_CLEAR, 0},
        {"1", "", MMM_FILE_UNMATCHED, 0},
        {"Get", "1", MMM_FILE_UNMATCHED, 0},
        {"unknown", "", MMM_FILE_UNMATCHED, 0},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        for (int single = 0; single <= 1; single++) {
            MmmFileInput input = mmm_filer_parse(cases[i].verb, cases[i].argument, single);
            assert(input.action == cases[i].action && input.id == cases[i].id);
        }
    }
    assert(mmm_filer_parse("put", "A|B", 1).action == MMM_FILE_PUT);
    assert(mmm_filer_parse("put", "A|B", 0).action == MMM_FILE_UNMATCHED);
}

static void check_filer_limits(void) {
    static const struct {
        const char *verb;
        size_t limit;
        MmmFileAction action;
    } fields[] = {
        {"find", 80, MMM_FILE_FIND},
        {"unlock", 48, MMM_FILE_UNLOCK},
        {"put", 240, MMM_FILE_PUT},
        {"resume", 240, MMM_FILE_RESUME},
        {"putbatch", 240, MMM_FILE_PUT_BATCH},
    };
    for (size_t i = 0; i < sizeof(fields) / sizeof(*fields); i++) {
        char argument[242] = {0};
        memset(argument, 'a', fields[i].limit);
        assert(mmm_filer_parse(fields[i].verb, argument, 0).action == fields[i].action);
        argument[fields[i].limit] = 'b';
        assert(mmm_filer_parse(fields[i].verb, argument, 0).action == MMM_FILE_UNMATCHED);
    }
}

static void check_scanlist_update(void) {
    MmmScanTargets targets;
    MmmInput input = parse("scanlist SeT\t -x @Case*  !#2", 1);
    assert(input.command == MMM_SCANLIST && mmm_scanlist_update(input.argument, &targets));
    assert(targets.count == 2 && targets.targets[0].mode == MMM_SCAN_FALLBACK);
    assert(!strcmp(targets.targets[0].label, "Case*"));
    assert(targets.targets[1].exclude && targets.targets[1].board == 2);
    assert(!mmm_scanlist_update((char[]){"reset #2"}, &targets));
    assert(!mmm_scanlist_update((char[]){"-D now"}, &targets));
    assert(!mmm_scanlist_update((char[]){"set"}, &targets));
    assert(!mmm_scanlist_update((char[]){"set -I #2"}, &targets));
    assert(!mmm_scanlist_update((char[]){"s #2"}, &targets));
    targets.count = 2;
    assert(mmm_scanlist_update((char[]){"ReSeT"}, &targets) && targets.count == 0);
    targets.count = 2;
    assert(mmm_scanlist_update((char[]){"-D"}, &targets) && targets.count == 0);
}

/* MASH aliases retain the exact argument before the underlying operation
 * applies its own length and whitespace rules. */
static void check_mash_aliases(void) {
    MashInput news = mash_parse("READNEWS  -N");
    assert(news.command == MASH_NEWS && !strcmp(news.argument, "-N"));
    MashInput sequence = mash_parse("Sets\treset  ");
    assert(sequence.command == MASH_SEQUENCER && !strcmp(sequence.argument, "reset  "));
    MmmInput shared = parse("setsequencer reset  ", 1);
    assert(shared.command == MMM_SEQUENCER && !strcmp(shared.argument, "reset"));
    assert(parse("setsequencer -? ", 1).usage);
    assert(parse("setsequencer reset", 0).command == MMM_UNKNOWN);

    MmmOpen open;
    assert(mash_news_open("", &open) && !open.continuous && !open.all);
    assert(open.mode == MMM_OPEN_INDEX && !strcmp(open.board, "@mash-news"));
    assert(mash_news_open("-n", &open) && open.continuous && open.all);
    assert(open.mode == MMM_OPEN_INDEX && !strcmp(open.board, "@mash-news"));
    assert(!mash_news_open("-N", &open) && !mash_news_open("-n ", &open));
    char value[MASH_SEQUENCE_BYTES + 1];
    assert(mash_sequence_argument(sequence.argument, value) && !strcmp(value, "reset"));
    assert(mash_sequence_argument("2000-01-01", value) && !strcmp(value, "2000-01-01"));
    assert(!mash_sequence_argument("2000-01-01 ", value));
    assert(mash_sequence_argument("-?\t", value) && !strcmp(value, "-?"));
}

static void check_editor_commands(void) {
    uint32_t position = 9;
    MmmEditInput edit = mmm_edit_parse((char[]){"l 2,$"}, 4, &position);
    assert(edit.action == MMM_EDIT_LIST && edit.numbered && edit.first == 2 && edit.last == 4);
    edit = mmm_edit_parse((char[]){"d!3"}, 4, &position);
    assert(edit.action == MMM_EDIT_DELETE && edit.complement && edit.first == 3 && edit.last == 3);
    assert(!edit.needle && !edit.replacement);

    char replace[] = "r1,3 Old ";
    edit = mmm_edit_parse(replace, 4, &position);
    assert(edit.action == MMM_EDIT_REPLACE && !strcmp(edit.needle, "Old"));
    assert(edit.needle == replace + 5 && edit.replacement == replace + 9 && !*edit.replacement);
    char missing[] = "r2 old\tnew";
    assert(mmm_edit_parse(missing, 4, &position).action == MMM_EDIT_HELP);
    assert(!strcmp(missing, "r2 old\tnew") && position == 9);
    assert(mmm_edit_parse((char[]){"p!1"}, 4, &position).action == MMM_EDIT_HELP);
    assert(mmm_edit_parse((char[]){"d"}, 0, &position).action == MMM_EDIT_HELP);
    assert(mmm_edit_parse((char[]){"i\t"}, 0, &position).action == MMM_EDIT_INPUT);
    assert(position == 1);
    assert(mmm_edit_parse((char[]){"i \t3 "}, 4, &position).action == MMM_EDIT_HELP);
    assert(position == 3);
}

static void check_editor_ranges(void) {
    uint32_t first, last;
    int except;
    const char *tail;
    assert(mmm_range(" \t", 4, &first, &last, &except, &tail));
    assert(first == 1 && last == 4 && !except && !*tail);
    assert(mmm_range("\t, 2\t", 4, &first, &last, &except, &tail));
    assert(first == 1 && last == 2 && !except && !*tail);
    assert(mmm_range(" \t! \t2\t, \tOld New  ", 4, &first, &last, &except, &tail));
    assert(first == 2 && last == 4 && except && !strcmp(tail, "Old New  "));
    assert(mmm_range("$\tNeedle Replacement", 4, &first, &last, &except, &tail));
    assert(first == 4 && last == 4 && !except && !strcmp(tail, "Needle Replacement"));
    assert(mmm_range("2,2\ntext", 4, &first, &last, &except, &tail));
    assert(first == 2 && last == 2 && !except && !strcmp(tail, "\ntext"));
    assert(mmm_range("2,\t4294967296 new", 4, &first, &last, &except, &tail));
    assert(first == 2 && last == 4 && !except && !strcmp(tail, "4294967296 new"));
    assert(!mmm_range("1,5", 4, &first, &last, &except, &tail));
    assert(!mmm_range("$", 0, &first, &last, &except, &tail));
}

static void check_mash_menu_and_wire(void) {
    MashInput wire = mash_parse("  !\t12 Keep My Case");
    assert(wire.command == MASH_WIRE && !strcmp(wire.argument, "12 Keep My Case"));
    assert(mash_parse("!uname -a").command == MASH_UNKNOWN);
    assert(mash_parse("SETUP -?").command == MASH_SETUP);
    MashInput news = mash_parse("  readnews -?");
    assert(news.command == MASH_NEWS && !strcmp(news.argument, "-?"));
    assert(mash_parse("readnew -n").command == MASH_UNKNOWN);
    assert(!strcmp(mash_menu_command(0, 3), "setup"));
    assert(!strcmp(mash_menu_command(0, 12), "readnews -n"));
    assert(!strcmp(mash_menu_command(0, 14), "talk -n"));
    assert(!mash_menu_command(0, 11) && !mash_menu_command(0, UINT32_MAX));
    assert(!strcmp(mash_menu_command(1, 4), "games") && !mash_menu_command(1, 5));
}

static void check_command_availability(void) {
    assert(parse("bbs", 1).command == MMM_UNKNOWN);
    assert(parse("notes", 0).command == MMM_UNKNOWN);
    assert(parse("mail", 0).command == MMM_UNKNOWN);
    assert(parse("filer", 0).command == MMM_UNKNOWN);
    assert(parse("scanlist", 0).command == MMM_UNKNOWN);
    assert(parse("withdraw 4 confirm", 0).command == MMM_UNKNOWN);
    assert(parse("draft resume", 1).command == MMM_DRAFT);
    assert(parse("retitle 1 corrected", 1).command == MMM_RETITLE);
    assert(parse("manage", 1).command == MMM_MANAGE);
    assert(parse("new", 1).command == MMM_NEW);
    assert(parse("scanlist -d", 1).command == MMM_SCANLIST);
    assert(parse("boardlabel", 1).command == MMM_BOARDLABEL);
    assert(parse("se", 1).command == MMM_SEQUENCER);
    assert(parse("fi Manual/Downloads", 1).command == MMM_FILER);
    assert(parse("  12  ", 1).number == 12);
    assert(parse("lo", 1).command == MMM_AMBIGUOUS);
    assert(parse("login", 1).command == MMM_LOGIN);
    MmmInput open = parse("OP -i Music.Synth", 1);
    assert(open.command == MMM_OPEN && !strcmp(open.argument, "-i Music.Synth"));
    assert(parse("open -?", 1).usage);
    assert(parse("4294967296", 1).command == MMM_UNKNOWN);
}

static void check_open_options(void) {
    MmmOpen spec;
    char open_new[] = "-S @Synth", open_or[] = "-x\tRetro music", open_bad[] = "-s -x #3",
         single[] = "-i -b42 #3";
    assert(mmm_open_parse(open_new, &spec) && spec.mode == MMM_OPEN_NEW &&
           !strcmp(spec.board, "@Synth"));
    assert(mmm_open_parse(open_or, &spec) && spec.mode == MMM_OPEN_NEW_OR_INDEX &&
           !strcmp(spec.board, "Retro music"));
    assert(!mmm_open_parse(open_bad, &spec));
    assert(mmm_open_parse(single, &spec) && spec.mode == MMM_OPEN_ARTICLE && spec.article == 42);
    char continuous[] = "-n #4", continuous_all[] = "-a -n @synth", all_only[] = "-a #3",
         conflicting[] = "-n -b4 #3";
    assert(mmm_open_parse(continuous, &spec) && spec.continuous && !spec.all &&
           !strcmp(spec.board, "#4"));
    assert(mmm_open_parse(continuous_all, &spec) && spec.continuous && spec.all);
    assert(!mmm_open_parse(all_only, &spec));
    assert(!mmm_open_parse(conflicting, &spec));
}

static void check_scan_targets(void) {
    MmmScanTargets scan;
    char ordered[] = "  #3\t@Synth 7 ", invalid[] = "#3 @ #2";
    assert(mmm_scanlist_parse(ordered, &scan) && scan.count == 3 && scan.targets[0].board == 3 &&
           !strcmp(scan.targets[1].label, "Synth") && scan.targets[2].board == 7);
    assert(!mmm_scanlist_parse(invalid, &scan));
    char pattern[] = "-x @syn* -i #7 !#2", bad_mode[] = "-x !#2";
    assert(mmm_scanlist_parse(pattern, &scan) && scan.count == 3);
    assert(scan.targets[0].mode == MMM_SCAN_FALLBACK && !strcmp(scan.targets[0].label, "syn*"));
    assert(scan.targets[1].mode == MMM_SCAN_INDEX && scan.targets[1].board == 7);
    assert(scan.targets[2].exclude && scan.targets[2].board == 2);
    assert(!mmm_scanlist_parse(bad_mode, &scan));
}

static void check_range_transforms(void) {
    uint32_t first, last;
    int except;
    const char *rest;
    assert(mmm_range("! 2 , $ word new", 3, &first, &last, &except, &rest));
    assert(first == 2 && last == 3 && except && !strcmp(rest, "word new"));
    assert(!mmm_range("3,2", 3, &first, &last, &except, &rest));

    static char title[81], prior_title[81], body[CONTENT_BODY + 1], prior[CONTENT_BODY + 1];
    int undo = 0;
    EditorDocument doc = {title, body, prior_title, prior, &undo};
    strcpy(body, "alpha abc\r\nalpha def\r\nalpha ghi\r\n");
    assert(editor_transform(&doc, 2, 3, 1, "alpha", "short") == EDITOR_OK);
    assert(!strcmp(body, "short abc\r\nalpha def\r\nalpha ghi\r\n"));
    assert(editor_apply(&doc, EDITOR_UNDO, 0, 0, NULL) == EDITOR_OK);
    assert(editor_transform(&doc, 2, 2, 1, NULL, NULL) == EDITOR_OK);
    assert(!strcmp(body, "alpha def\r\n"));
}

static void check_terminal_key_mode(void) {
    Terminal term;
    assert(terminal_init(&term, TERMINAL_PLAIN, sink, NULL));
    term.keys = 1;
    assert(terminal_receive(&term, 'f', 0) == TERMINAL_KEY && term.key == 'f');
    assert(terminal_receive(&term, 'F', 0) == TERMINAL_KEY && term.key == 'F');
    assert(!terminal_receive(&term, 27, 0));
    assert(!terminal_receive(&term, '[', 0));
    assert(!terminal_receive(&term, 'A', 0));
    assert(terminal_receive(&term, '\r', 0) == TERMINAL_KEY);
    term.keys = 0;
    assert(!terminal_receive(&term, '\n', 0));
    assert(!terminal_receive(&term, 'a', 1));
    assert(terminal_receive(&term, '\r', 1) == TERMINAL_LINE && term.size == 1);
}

int main(void) {
    check_editor_commands();
    check_editor_ranges();
    check_mash_aliases();
    check_scanlist_update();
    check_filer_commands();
    check_filer_limits();
    check_mail_numbers();
    check_reader_keys();
    check_stream_keys();
    check_number_fields();
    check_number_modes();
    check_command_arguments();
    check_personal_commands();
    check_personal_size();
    check_main_choices();
    check_extensions();
    check_mash_menu_and_wire();
    check_command_availability();
    check_open_options();
    check_scan_targets();
    check_range_transforms();

    check_terminal_key_mode();
    return 0;
}
