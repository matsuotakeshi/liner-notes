#include "classic_input.h"
#include "terminal_pager.h"
#include "terminal_limits.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

static void normalized(ClassicInput state, const char *before, const char *after) {
    char text[512];
    strcpy(text, before);
    classic_input_normalize(&state, text, strlen(text));
    assert(!strcmp(text, after));
}
static void inputs(void) {
    ClassicInput normal = {0};
    normalized(normal, "lang en", "LANG EN");
    normalized(normal, "post MiXeD日本語", "POST MiXeD日本語");
    normalized(normal, "login Alice", "LOGIN Alice");
    normalized(normal, "help mail", "HELP MAIL");
    normalized(normal, "find desc all MiXeD", "FIND DESC ALL MiXeD");
    normalized(normal, "scan asc all MiXeD", "SCAN ASC ALL MiXeD");
    normalized(normal, "mail scan desc", "MAIL SCAN DESC");
    normalized(normal, "mail notify off", "MAIL NOTIFY OFF");
    normalized(normal, "mail drop 3 confirm", "MAIL DROP 3 CONFIRM");
    normalized(normal, "memberprofile Alice location Tokyo", "MEMBERPROFILE Alice LOCATION Tokyo");
    normalized(normal, "applicationset Alice handle MiXeD", "APPLICATIONSET Alice HANDLE MiXeD");
    normalized(normal, "fileboardoptions path|menu 3", "FILEBOARDOPTIONS path|MENU 3");
    normalized(normal, "boardpass 2 none confirm", "BOARDPASS 2 NONE CONFIRM");
    normalized(normal, "profilevis address private", "PROFILEVIS address PRIVATE");
    normalized(normal, "withdraw 1 confirm", "WITHDRAW 1 CONFIRM");
    normalized(normal, "post confirm", "POST confirm");
    normalized(normal, "boarddeleteall Board keep confirm", "BOARDDELETEALL Board KEEP CONFIRM");
    normalized(normal, "fileboardpass Mixed none confirm", "FILEBOARDPASS Mixed NONE CONFIRM");
    normalized(normal, "fileboardoptions Mixed|method Lower",
               "FILEBOARDOPTIONS Mixed|METHOD Lower");
    normalized(normal, "findfrom Alice all MiXeD", "FINDFROM Alice ALL MiXeD");
    normalized(normal, "lineconf   say MiXeD", "LINECONF   SAY MiXeD");
    normalized(normal, "mail drop 3 confirmed", "MAIL DROP 3 confirmed");
    normalized(normal, "mail draft delete MiXeD", "MAIL DRAFT DELETE MiXeD");
    normalized(normal, "//cancel", "//cancel");
    ClassicInput secret = {.secret = 1};
    normalized(secret, "PaSs日本語", "PaSs日本語");
    normalized(secret, "/cancel", "/CANCEL");
    normalized(secret, "/cancel extra", "/cancel extra");
    ClassicInput memo = {.memo = 1};
    normalized(memo, "this is MiXeD", "this is MiXeD");
    normalized(memo, "/cancel", "/CANCEL");
    ClassicInput selection = {.selection = 1, .classic = 1};
    normalized(selection, "match *.lzh", "MATCH *.LZH");
    ClassicInput application = {.application = 1};
    normalized(application, "My Address", "My Address");
    ClassicInput dialog = {.classic = 1};
    normalized(dialog, "MiXeD Path", "MiXeD Path");
    ClassicInput editor = {.editing = 1};
    normalized(editor, "MiXeD body", "MiXeD body");
    normalized(editor, "/title MiXeD", "/TITLE MiXeD");
    normalized(editor, "/editor line", "/EDITOR LINE");
    normalized(editor, "//help", "//help");
    editor.line_editor = 1;
    normalized(editor, "l3-5", "L3-5");
    normalized(editor, "s MiXeD", "S MiXeD");
    editor.editor_input = 1;
    normalized(editor, "lower body", "lower body");
    ClassicInput chat = {.chatting = 1};
    normalized(chat, "hello World", "hello World");
    normalized(chat, "/talk Bob", "/TALK Bob");
    normalized(chat, "/notify off", "/NOTIFY OFF");
    ClassicInput mail = {.mail_mode = 1};
    normalized(mail, "drop 3 confirm", "DROP 3 CONFIRM");
    /* Echo decisions use bounded, non-NUL-terminated prefixes. */
    const char prefix[] = {'l', 'a', 'n', 'g', ' ', 'e', 'n', '!'};
    assert(classic_input_uppercase(&normal, prefix, 0));
    assert(classic_input_uppercase(&normal, prefix, 5));
    const char post[] = {'p', 'o', 's', 't', ' ', 'x'};
    assert(!classic_input_uppercase(&normal, post, 5));
    assert(!classic_input_uppercase(&secret, prefix, 3));
    assert(!classic_input_uppercase(&editor, "//", 2));
    ClassicInput blocked[] = {{.input = 1},       {.mail_input = 1}, {.paging = 1},
                              {.binary = 1},      {.transfer = 1},   {.memo = 1},
                              {.application = 1}, {.classic = 1}};
    for (size_t i = 0; i < sizeof(blocked) / sizeof(*blocked); i++) {
        assert(!classic_input_uppercase(&blocked[i], prefix, 3));
    }
}
static void dimensions(void) {
    TerminalDimensions size = terminal_dimensions(20, 5);
    assert(size.columns == 20 && size.rows == 5);
    size = terminal_dimensions(240, 100);
    assert(size.columns == 240 && size.rows == 100);
    size = terminal_dimensions(19, 101);
    assert(size.columns == 80 && size.rows == 24);
    size = terminal_dimensions(241, 4);
    assert(size.columns == 80 && size.rows == 24);
    size = terminal_dimensions(0, 0);
    assert(size.columns == 80 && size.rows == 24);
    size = terminal_dimensions(100, 0);
    assert(size.columns == 100 && size.rows == 24);
}

/* An invalid axis in a size report must not discard the other one. */
static void dimension_boundaries(void) {
    const unsigned widths[] = {0, 19, 20, 21, 239, 240, 241, UINT_MAX};
    const unsigned heights[] = {0, 4, 5, 6, 99, 100, 101, UINT_MAX};
    for (size_t i = 0; i < sizeof(widths) / sizeof(widths[0]); i++) {
        for (size_t j = 0; j < sizeof(heights) / sizeof(heights[0]); j++) {
            unsigned cols = widths[i];
            unsigned rows = heights[j];
            TerminalDimensions size = terminal_dimensions(cols, rows);
            assert(size.columns == (cols < 20 || cols > 240 ? 80 : cols));
            assert(size.rows == (rows < 5 || rows > 100 ? 24 : rows));
            assert(terminal_size_valid(cols, rows) == (size.columns == cols && size.rows == rows));
        }
    }
}

/* Layout counts combining marks and wide punctuation differently from erasure. */
static void layout_widths(void) {
    assert(terminal_text_width("Zあ") == 3);
    assert(terminal_text_width("a\xcc\x81") == 1);
    assert(terminal_text_width("\xe2\x8c\xa9\xe2\x8c\xaa") == 4);
    assert(terminal_text_width("\xef\xbf\xa5") == 2);
    assert(terminal_text_width("\xf0\x9f\x98\x80") == 2);
    assert(terminal_text_width("\xf0\x9f\xac\x80") == 2);
    assert(terminal_text_width("\xf0\xa0\x80\x80") == 2);
}

static void wrapping_prefixes(void) {
    const char sequence[] = "\xe3\x81\x82";
    for (size_t span = 0; span < sizeof(sequence); span++) {
        assert(terminal_wrap_prefix(sequence, span, 8) == span);
    }
    assert(terminal_wrap_prefix(sequence, 3, 1) == 0);
    assert(terminal_wrap_prefix(sequence, 3, 2) == 3);
    const char *styled = "ab\033[31mcd\033[0me";
    assert(terminal_wrap_prefix(styled, strlen(styled), 4) == strlen(styled) - 1);
    assert(terminal_wrap_prefix(styled, strlen(styled), 2) == 7);
}

static void prefix_limits(void) {
    const char marked[] = "e\xcc\x81\xe6\x97\xa5!";
    const size_t ends[] = {0, 3, 3, 6, 7};
    for (unsigned width = 0; width < sizeof(ends) / sizeof(*ends); width++) {
        assert(terminal_cells_prefix(marked, sizeof(marked) - 1, width) == ends[width]);
        assert(terminal_wrap_prefix(marked, sizeof(marked) - 1, width) == ends[width]);
    }

    /* A field uses all available cells. A menu may break at an earlier space. */
    assert(terminal_cells_prefix("ab cd", 5, 4) == 4);
    assert(terminal_wrap_prefix("ab cd", 5, 4) == 2);
    assert(terminal_wrap_prefix("ab cd", 5, 5) == 5);

    const char clear[] = "a\033[2Jb";
    assert(terminal_wrap_prefix(clear, sizeof(clear) - 1, 1) == sizeof(clear) - 2);
    assert(terminal_text_width("\033[38:5:7mab\033[0m") == 2);
}

static void page_retry(void) {
    const char text[] = "ab\r\n\xf0\x9f\x98\x80\nZ";
    char out[5];
    size_t offset = 0;
    assert(terminal_pager_render(text, &offset, 80, 24, out, sizeof(out)) == 1);
    assert(offset == 4 && !memcmp(out, "ab\r\n", sizeof(out)));
    /* An undersized retry must preserve the byte offset after CRLF. */
    for (size_t cap = 0; cap < sizeof(out); cap++) {
        memset(out, '!', sizeof(out));
        assert(terminal_pager_render(text, &offset, 80, 24, out, cap) == -1);
        assert(offset == 4 && out[0] == (cap ? '\0' : '!') && out[cap] == '!');
    }
    assert(terminal_pager_render(text, &offset, 80, 24, out, sizeof(out)) == 1);
    assert(offset == 8 && !memcmp(out, "\xf0\x9f\x98\x80", sizeof(out)));
    assert(!terminal_pager_render(text, &offset, 80, 24, out, sizeof(out)));
    assert(offset == sizeof(text) - 1 && !memcmp(out, "\r\nZ", 4));
}

static void page_lines(void) {
    size_t offset = 0;
    char out[128];
    assert(terminal_pager_render("a\nb\nc\n", &offset, 20, 5, out, sizeof(out)) == 1);
    assert(!strcmp(out, "a\r\nb\r\n") && offset == 4);
    assert(!terminal_pager_render("a\nb\nc\n", &offset, 20, 5, out, sizeof(out)));
    assert(!strcmp(out, "c\r\n") && offset == 6);
    offset = 0;
    assert(!terminal_pager_render("a\r\nb\rc", &offset, 20, 24, out, sizeof(out)) &&
           !strcmp(out, "a\r\nb\r\nc"));
    offset = 0;
    assert(!terminal_pager_render("12345678901234567890", &offset, 20, 5, out, sizeof(out)));
    assert(!strcmp(out, "1234567890123456789\r\n0"));
    offset = 0;
    assert(!terminal_pager_render("日本語日本語日本語日", &offset, 20, 5, out, sizeof(out)));
    assert(!strcmp(out, "日本語日本語日本語\r\n日"));
    offset = 0;
    assert(
        !terminal_pager_render("1234567890123456789\xcc\x81x", &offset, 20, 5, out, sizeof(out)));
    assert(!strcmp(out, "1234567890123456789\xcc\x81\r\nx"));
    offset = 0;
    assert(!terminal_pager_render("\xf0\x9f\x98\x80", &offset, 20, 5, out, 5) && offset == 4);
    assert(!strcmp(out, "\xf0\x9f\x98\x80"));
    offset = 0;
    assert(!terminal_pager_render("\xe3\x81", &offset, 20, 5, out, sizeof(out)) && offset == 2);
    offset = 0;
    assert(!terminal_pager_render("", &offset, 0, 0, out, sizeof(out)) && !*out);
}

static void page_capacity(void) {
    size_t offset;
    char out[128];
    /* Insufficient capacity never consumes input or overwrites guards. */
    for (size_t cap = 0; cap < 5; cap++) {
        char guard[10];
        memset(guard, '!', sizeof(guard));
        offset = 0;
        assert(terminal_pager_render("日本語", &offset, 80, 24, guard + 1, cap) == -1 && !offset);
        assert(guard[0] == '!' && guard[cap + 1] == '!');
    }
    offset = 0;
    const char source[] = "日本語ABC";
    char joined[32] = "";
    do {
        size_t before = offset;
        int more = terminal_pager_render(source, &offset, 80, 24, out, 5);
        assert(more >= 0);
        assert(offset > before && offset <= sizeof(source) - 1);
        assert(memchr(out, 0, 5) && strlen(out) < sizeof(joined) - strlen(joined));
        strcat(joined, out);
        if (!more) {
            break;
        }
    } while (1);
    assert(!strcmp(joined, "日本語ABC"));
}

static void independent_pages(void) {
    size_t offset = 0;
    size_t other = 0;
    char out[128];
    assert(terminal_pager_render("a\nb\nc", &offset, 20, 5, out, sizeof(out)) == 1);
    assert(!terminal_pager_render("other", &other, 80, 24, out, sizeof(out)) && other == 5 &&
           offset == 4);
}

static void page_breaks(void) {
    const char *inputs[] = {"1234567890123456789\r\nA", "1234567890123456789日"};
    char out[32];
    for (unsigned i = 0; i < 2; i++) {
        size_t offset = 0;
        assert(terminal_pager_render(inputs[i], &offset, 20, 5, out, 21) == 1);
        assert(offset == 19 && !strcmp(out, "1234567890123456789"));
        offset = 0;
        assert(terminal_pager_render(inputs[i], &offset, 20, 5, out, 22) == 1);
        assert(offset == (i ? 19u : 21u) && !strcmp(out, "1234567890123456789\r\n"));
        assert(!terminal_pager_render(inputs[i], &offset, 20, 5, out, sizeof(out)));
        assert(!strcmp(out, i ? "日" : "A") && offset == strlen(inputs[i]));
    }
    size_t offset = 0;
    const char *last = "x\n1234567890123456789日";
    assert(terminal_pager_render(last, &offset, 20, 5, out, sizeof(out)) == 1);
    assert(!strcmp(out, "x\r\n1234567890123456789\r\n") && offset == 21);
    assert(!terminal_pager_render(last, &offset, 20, 5, out, sizeof(out)));
    assert(!strcmp(out, "日") && offset == strlen(last));
}

static void selection(void) {
    assert(terminal_pager_response("BOARDS\r\n"));
    assert(terminal_pager_response("MEMBERS\r\n1"));
    assert(!terminal_pager_response("BOARDS\n"));
    assert(!terminal_pager_response("MEMBERS\r"));
    const char *yes[] = {"ARTICLE 1",   "PREVIEW body",  "LIST 1",      "NOTES 1",
                         "INFO 1",      "FILES",         "FILEHISTORY", "BOARDS\r\n1",
                         "MEMBERS\r\n", "PROFILE alice", "BOARDACCESS"};
    const char *no[] = {"ERR denied",   "PONG",   "CONNECTOR STATE", "BINARY READY",
                        "MAIL ARRIVED", "BOARDS", "ARTICLE",         ""};
    for (size_t i = 0; i < sizeof(yes) / sizeof(*yes); i++) {
        assert(terminal_pager_response(yes[i]));
    }
    for (size_t i = 0; i < sizeof(no) / sizeof(*no); i++) {
        assert(!terminal_pager_response(no[i]));
    }
}
static void layout_sequences(void) {
    const unsigned char wide[] = {0xf0, 0xa0, 0xae, 0xb7};
    const unsigned char broken[] = {0xe3, 0x81, 'A'};
    const unsigned char combining[] = {0xcc, 0x81};
    const unsigned char overlong[] = {0xe0, 0x80, 0x80};
    size_t bytes;
    for (size_t i = 0; i < sizeof(wide); i++) {
        assert(terminal_cell_width(wide, i, &bytes) == 1 && bytes == 1);
    }
    assert(terminal_cell_width(wide, sizeof(wide), &bytes) == 2 && bytes == 4);
    assert(terminal_cell_width(broken, sizeof(broken), &bytes) == 1 && bytes == 1);
    assert(terminal_cell_width(combining, sizeof(combining), &bytes) == 0 && bytes == 2);
    /* Layout measures structurally complete sequences. It does not validate input. */
    assert(terminal_cell_width(overlong, sizeof(overlong), &bytes) == 1 && bytes == 3);
}

int main(void) {
    layout_sequences();
    inputs();
    dimensions();
    dimension_boundaries();
    layout_widths();
    wrapping_prefixes();
    prefix_limits();
    page_retry();
    page_lines();
    page_capacity();
    independent_pages();
    page_breaks();
    selection();
    puts(
        "PASS terminal policy: syntax/data case boundaries, secret/editor/dialog isolation, dimensions, UTF-8 paging, capacity and response selection");
    return 0;
}
