#include "erika_k_input.h"
#include "decimal_input.h"
#include <string.h>

ErikaCommand erika_k_command(char *line) {
    ErikaCommand command = {0};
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

int erika_k_number(const char *text, uint32_t *value) {
    return decimal_field(text, 0, value);
}
