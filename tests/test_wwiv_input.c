#include "wwiv_input.h"
#include <assert.h>
#include <string.h>

int main(void) {
    char input[] = " \tst   Mixed Case 日本語";
    WwivCommand command = wwiv_command(input);
    assert(!strcmp(command.key, "ST"));
    assert(!strcmp(command.argument, "Mixed Case 日本語"));
    assert(!strcmp(input, " \tst   Mixed Case 日本語"));
    char pds[] = "d 42";
    command = wwiv_command(pds);
    assert(!strcmp(command.key, "D") && !strcmp(command.argument, "42"));
    char question[] = "?";
    assert(!strcmp(wwiv_command(question).key, "?"));
    char empty[] = "  ";
    command = wwiv_command(empty);
    assert(!*command.key && !*command.argument);
    char too_long[] = "XXXXXXXXXXXXXXXX note";
    command = wwiv_command(too_long);
    assert(command.key[0] == '\x01' && !strcmp(command.argument, "note"));
    return 0;
}
