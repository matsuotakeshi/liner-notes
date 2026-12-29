#ifndef LINER_KTBBS_INPUT_H
#define LINER_KTBBS_INPUT_H

#include <stdint.h>

typedef struct {
    int key;
    const char *argument;
} KtbbsInput;

/* Read one command at a prompt. Never call this for passwords or body text. */
KtbbsInput ktbbs_input(const char *line);
int ktbbs_id(const char *text, uint32_t *number);
/**
 * @brief Translate a displayed row number to a zero-based index.
 * @param text Borrowed input, with the same optional # as ktbbs_id.
 * @param count Number of rows on the current page.
 * @param index Receives an index only for a valid selection.
 * @return One on success. The caller handles direct article IDs separately.
 */
int ktbbs_row_index(const char *text, unsigned count, unsigned *index);
int ktbbs_date(const char *text, char normalized[11]);

#endif
