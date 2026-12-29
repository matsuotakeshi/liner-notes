#ifndef LINER_WANI_BBS_INPUT_H
#define LINER_WANI_BBS_INPUT_H

#include <stdint.h>

typedef struct {
    char *word, *argument;
} WaniCommand;
WaniCommand wani_command(char *);
int wani_equal(const char *, const char *);

typedef enum {
    WANI_SCAN_FLAT,
    WANI_SCAN_NOTES,
    WANI_SCAN_INDEX,
    WANI_SCAN_FALLBACK
} WaniScanKind;

typedef struct {
    WaniScanKind kind;
    int subscribed;
    const char *targets;
} WaniScanInput;

/**
 * @brief Parse the options of read or open without changing session state.
 * @param args Writable arguments. Splitting options modifies the separators.
 * @param open_notes Nonzero for open, which also accepts one of -s, -i or -x.
 * @param out Receives a borrowed target string only on success.
 * @return One on valid syntax. The caller checks target text before submission.
 */
int wani_scan_input(char *args, int open_notes, WaniScanInput *out);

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
