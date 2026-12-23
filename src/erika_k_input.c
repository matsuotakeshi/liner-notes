#include "erika_k_input.h"
#include "decimal_input.h"
#include "command_word.h"
#include <string.h>

ErikaCommand erika_k_command(char *line) {
    ErikaCommand command = {0};
    command.argument = command_word_upper(line, command.key, sizeof(command.key));
    return command;
}

const char *erika_k_file_alias(const char *key, int in_filer) {
    static const struct {
        const char *key, *action;
        enum { FILE_DIRECT, FILE_LOCAL } scope;
    } aliases[] = {
        {"FJ", "cd", FILE_DIRECT},        {"FX", "list", FILE_DIRECT},
        {"FR", "info", FILE_DIRECT},      {"FW", "put", FILE_DIRECT},
        {"BAT", "batch", FILE_DIRECT},    {"FIND", "find", FILE_LOCAL},
        {"MORE", "more", FILE_LOCAL},     {"ADD", "add", FILE_LOCAL},
        {"GET", "get", FILE_LOCAL},       {"TEXT", "text", FILE_LOCAL},
        {"UNLOCK", "unlock", FILE_LOCAL},
    };
    for (size_t i = 0; i < sizeof(aliases) / sizeof(*aliases); i++) {
        if ((in_filer || aliases[i].scope == FILE_DIRECT) && !strcmp(key, aliases[i].key)) {
            return aliases[i].action;
        }
    }
    return NULL;
}

int erika_k_number(const char *text, uint32_t *value) {
    return decimal_field(text, 0, value);
}
