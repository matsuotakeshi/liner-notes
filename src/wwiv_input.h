#ifndef LINER_WWIV_INPUT_H
#define LINER_WWIV_INPUT_H

typedef struct {
    char key[16];
    char *argument;
} WwivCommand;

/* Fold only the command word. The caller owns the unchanged argument bytes. */
WwivCommand wwiv_command(char *line);

#endif
