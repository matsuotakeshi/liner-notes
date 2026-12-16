#ifndef LINER_BIG_MODEL_INPUT_H
#define LINER_BIG_MODEL_INPUT_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    int key;
    char *argument;
} BigModelCommand;
BigModelCommand big_model_command(char *line);
int big_model_date(const char *value, uint64_t *since);
int big_model_telegram_valid(const char *text);
void big_model_article_time(uint64_t timestamp, char date[9], char clock[9]);
unsigned big_model_number_width(uint32_t id);

#endif
