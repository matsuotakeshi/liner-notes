#ifndef LINER_WANI_BBS_INPUT_H
#define LINER_WANI_BBS_INPUT_H

#include <stdint.h>

typedef struct {
    char *word, *argument;
} WaniCommand;
WaniCommand wani_command(char *);
int wani_equal(const char *, const char *);
/** Map one directory shortcut after contextual commands have been handled.
 * Return a constant service name or the unchanged borrowed word. Only uppercase
 * K maps to killmail. The caller still validates arguments and confirmation.
 */
const char *wani_mail_alias(const char *word);
/** File-area equivalent of wani_mail_alias. */
const char *wani_file_alias(const char *word);
int wani_match(const char *pattern, const char *name);
int wani_range(const char *, uint32_t current, uint32_t last, uint32_t *first,
               uint32_t *last_in_range);

#endif
