#define _POSIX_C_SOURCE 200809L
#include "big_model_input.h"
#include "chat_core.h"
#include "command_word.h"
#include "date_display.h"
#include "date_filter.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

BigModelCommand big_model_command(char *line) {
    CommandWord token = command_field_scan(line, " \t");
    int key = token.length == 1 ? toupper((unsigned char)*line) : 0;
    return (BigModelCommand){key, token.argument};
}

int big_model_date(const char *value, uint64_t *since) {
    if (strlen(value) == 8) {
        char date[11];
        snprintf(date, sizeof(date), "%s%.8s", value[0] >= '7' ? "19" : "20", value);
        return date_filter(date, since);
    }
    return date_filter(value, since);
}

int big_model_telegram_valid(const char *text) {
    if (!chat_core_text_valid(text)) {
        return 0;
    }
    unsigned length = 0;
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        if ((*p & 0xc0) != 0x80 && ++length > 21) {
            return 0;
        }
    }
    return 1;
}

void big_model_article_time(uint64_t timestamp, char date[9], char clock[9]) {
    memcpy(date, "--/--/--", 9);
    memcpy(clock, "--:--:--", 9);
    struct tm civil;
    if (date_display_known(timestamp, &civil)) {
        strftime(date, 9, "%y-%m-%d", &civil);
        strftime(clock, 9, "%H:%M:%S", &civil);
    }
}

unsigned big_model_number_width(uint32_t id) {
    unsigned digits = 1;
    while (id >= 10) {
        digits++;
        id /= 10;
    }
    return digits < 5 ? 5 : digits;
}
