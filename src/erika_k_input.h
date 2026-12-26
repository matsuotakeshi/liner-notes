#ifndef LINER_ERIKA_K_INPUT_H
#define LINER_ERIKA_K_INPUT_H

#include <stdint.h>

typedef struct {
    char key[16];
    char *argument;
} ErikaCommand;
ErikaCommand erika_k_command(char *line);
/** Map a folded key to a shared file command, or NULL outside its scope. */
const char *erika_k_file_alias(const char *key, int in_filer);
int erika_k_number(const char *text, uint32_t *value);

#endif
