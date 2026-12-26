#include "vs_input.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void editor_commands(void) {
    const struct {
        const char *line;
        int confirming;
        VsEditAction action;
        const char *parameter;
    } cases[] = {
        {" /CAN", 0, VS_EDIT_TEXT, NULL},
        {"/title xx: MiXeD:A", 0, VS_EDIT_TITLE, " MiXeD:A"},
        {"/TITLE\t  Case", 0, VS_EDIT_TITLE, "Case"},
        {"/\xef\xbd\x8c\xef\xbc\xae", 0, VS_EDIT_NUMBERED, ""},
        {"/d:", 0, VS_EDIT_DELETE, ""},
        {"/?", 0, VS_EDIT_HELP, ""},
        {"/post", 0, VS_EDIT_SAVE, ""},
        {"/NEW", 0, VS_EDIT_CLEAR, ""},
        {"/CAN", 1, VS_EDIT_INVALID, NULL},
        {"", 1, VS_EDIT_SAVE, NULL},
        {" ", 1, VS_EDIT_INVALID, NULL},
        {"Y:", 1, VS_EDIT_INVALID, NULL},
        {"y", 1, VS_EDIT_SAVE, NULL},
        {"Q", 1, VS_EDIT_CANCEL, NULL},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char input[64];
        strcpy(input, cases[i].line);
        VsEditInput edit = vs_edit_parse(input, cases[i].confirming);
        assert(edit.action == cases[i].action);
        if (cases[i].parameter) {
            assert(edit.parameter && !strcmp(edit.parameter, cases[i].parameter));
        } else {
            assert(!edit.parameter && !strcmp(input, cases[i].line));
        }
    }
}

int main(void) {
    editor_commands();
    for (unsigned i = 1; i <= 255; i++) {
        if (i == ' ' || i == '\t') {
            continue;
        }
        char token[] = {'a', (char)i, 'z', '\t', 'a', (char)i, 'z', 0};
        VsCommand parsed = vs_command(token);
        if (i >= 128) {
            assert(!*parsed.key && parsed.argument == token);
        } else {
            unsigned expected = i >= 'a' && i <= 'z' ? i - 'a' + 'A' : i;
            assert(parsed.key[0] == 'A' && (unsigned char)parsed.key[1] == expected);
            assert(parsed.key[2] == 'Z' && !parsed.key[3] && parsed.argument == token + 4);
        }
        assert(token[4] == 'a' && (unsigned char)token[5] == i && token[6] == 'z');
    }
    char line[] = "  \xef\xbd\x8e\xef\xbc\xa1 MiXeD";
    VsCommand command = vs_command(line);
    assert(!strcmp(command.key, "NA") && !strcmp(command.argument, "MiXeD"));
    char invalid[] = "ABCDEFGHIJKLMNOP";
    assert(!*vs_command(invalid).key);
    VsDirect post = vs_direct("d;w;#1;Mixed Title;y");
    assert(post.kind == VS_DIRECT_BASE && !strcmp(post.board, "#1"));
    assert(!strcmp(post.title, "Mixed Title"));
    post = vs_direct("DW#15;Title;Y");
    assert(post.kind == VS_DIRECT_BASE && !strcmp(post.board, "#15"));
    post = vs_direct("\xef\xbd\x84;\xef\xbc\xb2;#12;2147483646;Y");
    assert(post.kind == VS_DIRECT_REPLY && post.parent == 2147483646u && !*post.title);
    assert(vs_direct("DJ;#2;1;Y;D;W;#3;wrong;Y").kind == VS_DIRECT_JUMP);
    assert(vs_direct("D;J;#2;1;Y").kind == VS_DIRECT_JUMP);
    assert(vs_direct("D;W;#1;Valid;Y;D;W;#2;more;Y").kind == VS_DIRECT_INVALID);
    assert(vs_direct("D;W;#1;incomplete").kind == VS_DIRECT_INVALID);
    assert(vs_direct("D;R;#1;2147483647;Y").kind == VS_DIRECT_INVALID);
    assert(vs_direct("D;R;#1;0;Y").kind == VS_DIRECT_INVALID);
    assert(vs_direct("D;W;#1;control\x01;Y").kind == VS_DIRECT_INVALID);
    puts("PASS VS command folding and bounded direct-write grammar");
    return 0;
}
