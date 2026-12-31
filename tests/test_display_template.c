#include "display_template.h"
#include <assert.h>
#include <stdint.h>
#include <string.h>

static const DisplayValue fields[] = {
    {"USER_NAME", DISPLAY_TEXT, {.text = "山田@${USER_NO}\033[31m\n"}},
    {"USER_NO", DISPLAY_NUMBER, {.number = 27}},
    {"IS_MEMBER", DISPLAY_FLAG, {.flag = 1}},
    {"OTHER", DISPLAY_FLAG, {.flag = 0}},
    {"COMBINING", DISPLAY_TEXT, {.text = "e\xcc\x81x"}}};
#define FIELD_COUNT (sizeof(fields) / sizeof(*fields))

static void renders(const char *src, DisplayCapabilities caps, const char *expected) {
    char out[512];
    DisplayError error;
    assert(display_template_validate(src, strlen(src), fields, FIELD_COUNT, &error));
    assert(display_template_render(src, strlen(src), fields, FIELD_COUNT, caps, out, sizeof(out),
                                   &error));
    assert(!strcmp(out, expected));
}

static void rejects(const char *src, unsigned line) {
    char out[512] = "old";
    DisplayError error;
    assert(!display_template_validate(src, strlen(src), fields, FIELD_COUNT, &error));
    assert(error.line == line && error.message);
    assert(!display_template_render(src, strlen(src), fields, FIELD_COUNT, (DisplayCapabilities){0},
                                    out, sizeof(out), &error));
    assert(!out[0]);
}

static void palette_roles(void) {
    const DisplayPalette vivid = {.foreground = {[DISPLAY_STYLE_TITLE] = 96}};
    const DisplayPalette mono = {.monochrome = 1};
    renders("@STYLE TITLE@title", (DisplayCapabilities){.ansi = 1, .palette = &vivid},
            "\033[96mtitle\033[0m");
    renders("@STYLE TITLE@title@RESET@@FG:RED@red@RESET@",
            (DisplayCapabilities){.ansi = 1, .palette = &mono}, "titlered");
    renders("@BOLD@plain color@RESET@", (DisplayCapabilities){.ansi = 1, .palette = &mono},
            "\033[1mplain color\033[0m");
    renders("@STYLE TITLE@title", (DisplayCapabilities){.palette = &vivid}, "title");
}

static void field_formats(DisplayCapabilities plain) {
    renders("\xef\xbb\xbf"
            "Hello @IF IS_MEMBER@${USER_NO:04}@ELSE@guest@ENDIF@\n"
            "@IF OTHER@wrong@ELSE@@IF IS_MEMBER@${USER_NAME:L4}@ENDIF@@ENDIF@\r\n$$ @@",
            plain, "Hello 0027\r\n山田\r\n$ @");
    renders("${COMBINING:C3}|${COMBINING:L1}|${USER_NO:R4}|${USER_NO:01}", plain,
            "e\xcc\x81x |e\xcc\x81|  27|27");
    renders("${USER_NAME}", plain, "山田@${USER_NO}?[31m?");
    renders("${USER_NAME:C5}|${USER_NAME:R3}|${USER_NO:C5}", plain, "山田@| 山| 27  ");
    renders("@IF OTHER@${USER_NAME:L240}@ENDIF@${USER_NO:0003}", plain, "027");
    rejects("@IF OTHER@${USER_NAME:04}@ENDIF@", 1);
    rejects("test\n@IF OTHER@${USER_NO:R1x}@ENDIF@", 2);
    rejects("${USER_NO:L000}", 1);
    rejects("${USER_NO:L0240}", 1);
}

static void ansi_controls(DisplayCapabilities plain, DisplayCapabilities color) {
    renders("@CLEAR@@FG:+CYAN@@BG:RED@@BOLD@@UNDERLINE@@BLINK@@REVERSE@abc@ERASE_LINE@@BELL@",
            color, "\033[2J\033[H\033[96m\033[41m\033[1m\033[4m\033[5m\033[7mabc\033[2K\a\033[0m");
    renders("@FG:+CYAN@abc@RESET@@BELL@", plain, "abc");
    renders("@IF OTHER@@FG:RED@@ENDIF@plain", color, "plain");
    renders("@BOLD@AB@IF OTHER@@CLEAR@@RESET@@BELL@@ENDIF@@COL 4@C", color, "\033[1mAB  C\033[0m");
    renders("@BG:+WHITE@A@FG:BLACK@B@RESET@", color, "\033[107mA\033[30mB\033[0m");
    renders("@BELL@@BOLD@x@RESET@", (DisplayCapabilities){.bell = 1}, "\ax");
    rejects("ok\n@IF OTHER@@BG:+ORANGE@@ENDIF@", 2);
    renders("@RESET@@BOLD@title@RESET@@CLEAR@@UNDERLINE@@FG:RED@text",
            (DisplayCapabilities){.ansi = DISPLAY_ANSI_BOLD_ONLY}, "\033[1mtitle\033[0mtext");
}

static void column_layout(DisplayCapabilities plain) {
    DisplayCapabilities narrow = {.ansi = 1, .width = 4};
    renders("@FG:RED@AB山田e\xcc\x81@RESET@", narrow, "\033[31mAB山\r\n田e\xcc\x81\033[0m");
    renders("ABCD${COMBINING}x\nABCD@CLEAR@次", narrow,
            "ABCD\r\ne\xcc\x81xx\r\nABCD\033[2J\033[H次");
    renders("ABCD@IF OTHER@\n@ENDIF@Z", narrow, "ABCD\r\nZ");
    renders("山田@COL 6@next\n@IF OTHER@hidden@ENDIF@@COL 6@visible",
            (DisplayCapabilities){.width = 12}, "山田  next\r\nvisible");
    renders("山田@COL 6@next\nABCD@COL 4@Z", (DisplayCapabilities){.width = 11},
            "山田\r\nnext\r\nABCD\r\nZ");
    renders("a@COL 4@b", plain, "a   b");
    renders("A\n@RULE@\nX@RULE@@IF OTHER@@RULE@@ENDIF@", narrow, "A\r\n----\r\nX---");
    renders("a@COL 4:12@b", (DisplayCapabilities){.width = 11}, "a\r\nb");
    renders("a@COL 4:8@b@COL 8:12@c", (DisplayCapabilities){.width = 12}, "a   b   c");
    rejects("@COL 8:8@", 1);
    rejects("@COL 0@", 1);
    rejects("@COL x@", 1);
    rejects("@COL 121@", 1);
    rejects("@IF OTHER@@COL 0@@ENDIF@", 1);
}

static void template_validation(DisplayCapabilities plain) {
    rejects("line\r\n${UNKNOWN}", 2);
    rejects("@IF IS_MEMBER@ok@ELSE@${UNKNOWN}@ENDIF@", 1);
    rejects("@IF USER_NAME@x@ENDIF@", 1);
    rejects("@IF IS_MEMBER@x@ELSE@y@ELSE@z@ENDIF@", 1);
    rejects("@IF IS_MEMBER@x", 1);
    rejects("@ENDIF@", 1);
    rejects("@IF IS_MEMBER@@IF IS_MEMBER@@IF IS_MEMBER@@IF IS_MEMBER@@IF IS_MEMBER@"
            "@IF IS_MEMBER@@IF IS_MEMBER@@IF IS_MEMBER@@IF IS_MEMBER@",
            1);
    rejects("@FG:+ORANGE@", 1);
    rejects("\033]52;unsafe\a", 1);
    rejects("\xc2\x9b"
            "31m",
            1);
    rejects("\xed\xa0\x80", 1);
    rejects("\xc0\x80", 1);
    rejects("\xe0\x80\x80", 1);
    rejects("\xf0\x80\x80\x80", 1);
    rejects("\xf4\x90\x80\x80", 1);
    rejects("\xf0\x9f\x92", 1);
    renders("\xf4\x8f\xbf\xbf", plain, "\xf4\x8f\xbf\xbf");
    rejects("${USER_NAME:024}", 1);
    rejects("${USER_NAME:R241}", 1);
    rejects("${USER_NAME:}", 1);
    rejects("${USER_NAME\n}", 1);
}

static void template_bounds(DisplayCapabilities plain) {
    char small[4] = "foo";
    DisplayError error;
    assert(!display_template_render("abcdef", 6, NULL, 0, plain, small, sizeof(small), &error));
    assert(!small[0] && error.line == 1);
    assert(!display_template_render("x", DISPLAY_SOURCE_MAX + 1, NULL, 0, plain, small,
                                    sizeof(small), &error));
    const char embedded[] = {'x', 0, 'y'};
    assert(!display_template_validate(embedded, sizeof(embedded), NULL, 0, &error));
}

static void required_notice(void) {
    static const char *const missing[] = {"@IF IS_MEMBER@${USER_NAME}@ENDIF@",
                                          "@IF OTHER@skip@ELSE@${USER_NAME}@ENDIF@",
                                          "${USER_NAME:L4}", "$${USER_NAME}", "${USER_NO}"};
    DisplayError error;
    for (size_t i = 0; i < sizeof(missing) / sizeof(*missing); i++) {
        const char *src = missing[i];
        assert(display_template_validate(src, strlen(src), fields, FIELD_COUNT, NULL));
        assert(!display_template_validate_required(src, strlen(src), fields, FIELD_COUNT,
                                                   "USER_NAME", &error));
        assert(error.line == 1 && error.message);
    }
    const char valid[] = "@IF IS_MEMBER@${USER_NAME:L4}@ENDIF@\n${USER_NAME}";
    assert(display_template_validate_required(valid, sizeof(valid) - 1, fields, FIELD_COUNT,
                                              "USER_NAME", &error));
    assert(!error.line && !error.message);
}

static void reset_capacity(DisplayCapabilities color) {
    const char src[] = "@BOLD@X";
    const char expected[] = "\033[1mX\033[0m";
    char out[sizeof(expected)];
    DisplayError error;
    /* The text fits. The final reset and terminator must fit as well. */
    assert(!display_template_render(src, sizeof(src) - 1, NULL, 0, color, out, sizeof(out) - 1,
                                    &error));
    assert(!out[0] && error.line == 1 && error.message);
    assert(display_template_render(src, sizeof(src) - 1, NULL, 0, color, out, sizeof(out), &error));
    assert(!error.line && !error.message && !memcmp(out, expected, sizeof(out)));
}

static void expanded_output_limit(DisplayCapabilities plain) {
    /* One LF expands to two bytes. A larger caller buffer cannot raise the limit. */
    static char source[DISPLAY_OUTPUT_MAX / 2];
    static char out[DISPLAY_OUTPUT_MAX + 1];
    DisplayError error;
    memset(source, '\n', sizeof(source));
    assert(display_template_validate(source, sizeof(source), NULL, 0, &error));
    assert(
        !display_template_render(source, sizeof(source), NULL, 0, plain, out, sizeof(out), &error));
    assert(!out[0] && error.line == sizeof(source) && error.message);
    source[0] = 'X';
    assert(
        display_template_render(source, sizeof(source), NULL, 0, plain, out, sizeof(out), &error));
    assert(!error.line && !error.message);
    assert(strlen(out) == DISPLAY_OUTPUT_MAX - 1 && out[0] == 'X');
}

int main(void) {
    DisplayCapabilities plain = {0}, color = {.ansi = 1, .bell = 1};
    palette_roles();
    field_formats(plain);
    ansi_controls(plain, color);
    column_layout(plain);
    template_validation(plain);
    template_bounds(plain);
    required_notice();
    reset_capacity(color);
    expanded_output_limit(plain);
    return 0;
}
