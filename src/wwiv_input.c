#include "wwiv_input.h"
#include <string.h>

WwivCommand wwiv_command(char *line) {
    WwivCommand command = {0};
    line += strspn(line, " \t");
    size_t length = strcspn(line, " \t");
    command.argument = line + length;
    command.argument += strspn(command.argument, " \t");
    if (length >= sizeof(command.key)) {
        command.key[0] = '\x01';
        return command;
    }
    for (size_t i = 0; i < length; i++) {
        char c = line[i];
        command.key[i] = c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;
    }
    return command;
}
