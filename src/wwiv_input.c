#include "wwiv_input.h"
#include "command_word.h"

WwivCommand wwiv_command(char *line) {
    WwivCommand command = {0};
    command.argument = command_word_upper(line, command.key, sizeof(command.key));
    return command;
}
