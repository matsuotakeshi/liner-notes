#include "wani_bbs_input.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    char input[] = " \tW   Keep mixed case and spaces";
    WaniCommand cmd = wani_command(input);
    assert(!strcmp(cmd.word, "W") && !strcmp(cmd.argument, "Keep mixed case and spaces"));
    char tabs[] = "\tOpEn\t \t-i Work ";
    cmd = wani_command(tabs);
    assert(cmd.word == tabs + 1 && cmd.argument == tabs + 8);
    assert(!memcmp(tabs, "\tOpEn\0 \t-i Work ", sizeof(tabs)));
    char blank[] = " \t ";
    cmd = wani_command(blank);
    assert(cmd.word == blank + 3 && cmd.argument == cmd.word && !*cmd.argument);
    assert(wani_equal("Read", "rEaD") && !wani_equal("read", "reader"));
    assert(wani_match("comp.*", "COMP.FreeBSD") && !wani_match("comp.*", "Compatible"));
    assert(wani_match("F?ee*", "FreeBSD") && !wani_match("F?ee?", "FreeBSD"));
    uint32_t first, last;
    assert(wani_range("=,$", 8, 120, &first, &last) && first == 8 && last == 120);
    assert(wani_range("100,", 8, 120, &first, &last) && first == 100 && last == 120);
    assert(wani_range(",30", 8, 120, &first, &last) && first == 1 && last == 30);
    assert(wani_range("5", 8, 120, &first, &last) && first == 5 && last == 5);
    assert(wani_range("0001,4294967295", 8, 120, &first, &last));
    assert(first == 1 && last == UINT32_MAX);
    assert(!wani_range("9,0", 8, 120, &first, &last));
    assert(!wani_range("9,4294967296", 8, 120, &first, &last));
    assert(!wani_range("9,20 ", 8, 120, &first, &last));
    assert(first == 1 && last == UINT32_MAX);
    assert(!wani_range("0", 8, 120, &first, &last));
    assert(!wani_range("4294967296,", 8, 120, &first, &last));
    assert(!wani_range("1,foo", 8, 120, &first, &last));
    puts("PASS WANI-BBS command case, wildcard matching and range boundaries");
    return 0;
}
