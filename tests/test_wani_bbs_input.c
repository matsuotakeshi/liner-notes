#include "wani_bbs_input.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* Only directory aliases fold case. Long forms must reach the shared parser unchanged. */
static void directory_shortcuts(void) {
    assert(!strcmp(wani_mail_alias("L"), "inbox"));
    assert(!strcmp(wani_mail_alias("m"), "send"));
    assert(!strcmp(wani_mail_alias("R"), "read"));
    assert(!strcmp(wani_mail_alias("D"), "delete"));
    assert(!strcmp(wani_mail_alias("K"), "killmail"));
    assert(!strcmp(wani_mail_alias("k"), "k"));
    assert(!strcmp(wani_file_alias("l"), "list"));
    assert(!strcmp(wani_file_alias("R"), "info"));
    assert(!strcmp(wani_file_alias("W"), "put"));
    assert(!strcmp(wani_file_alias("x"), "get"));
    assert(!strcmp(wani_file_alias("F"), "find"));
    const char *unchanged[] = {"", "Km", "l1", "read", "FiNd"};
    for (size_t i = 0; i < sizeof(unchanged) / sizeof(*unchanged); i++) {
        assert(wani_mail_alias(unchanged[i]) == unchanged[i]);
        assert(wani_file_alias(unchanged[i]) == unchanged[i]);
    }
}

int main(void) {
    directory_shortcuts();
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
