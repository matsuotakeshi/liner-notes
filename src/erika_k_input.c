#include "erika_k_input.h"
#include "decimal_input.h"
#include "command_word.h"

ErikaCommand erika_k_command(char *line) {
    ErikaCommand command = {0};
    command.argument = command_word_upper(line, command.key, sizeof(command.key));
    return command;
}

int erika_k_number(const char *text, uint32_t *value) {
    return decimal_field(text, 0, value);
}
