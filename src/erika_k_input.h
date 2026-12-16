#ifndef LINER_ERIKA_K_INPUT_H
#define LINER_ERIKA_K_INPUT_H

#include <stdint.h>

typedef struct {
    char key[16];
    char *argument;
} ErikaCommand;
ErikaCommand erika_k_command(char *line);
int erika_k_number(const char *text, uint32_t *value);

#endif
