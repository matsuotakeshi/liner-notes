#ifndef LINER_COMMAND_WORD_H
#define LINER_COMMAND_WORD_H

/** @file
 * @brief Locate a command and its arguments. Each UI interprets its own keys.
 */
#include <string.h>

/** Fold only ASCII letters. Keep the remaining bytes independent of LC_CTYPE. */
static inline unsigned char command_ascii_upper(unsigned char c) {
    return c >= 'a' && c <= 'z' ? (unsigned char)(c - 'a' + 'A') : c;
}

static inline unsigned char command_ascii_lower(unsigned char c) {
    return c >= 'A' && c <= 'Z' ? (unsigned char)(c - 'A' + 'a') : c;
}

typedef enum { COMMAND_NAME_DIFFERENT, COMMAND_NAME_PREFIX, COMMAND_NAME_EXACT } CommandNameMatch;

/**
 * @brief Compare a verb span with a command name, folding only ASCII letters.
 * @param word Borrowed non-NULL input. The argument may follow the verb.
 * @param length Number of verb bytes, excluding any separator and terminator.
 * @param name Borrowed non-NULL, NUL-terminated name.
 * @return Exact match, strict prefix (including an empty prefix), or mismatch.
 *         The caller decides whether to accept abbreviations.
 */
static inline CommandNameMatch command_match_name(const char *word, size_t length,
                                                  const char *name) {
    for (size_t i = 0; i < length; i++) {
        if (!name[i] || command_ascii_upper((unsigned char)word[i]) !=
                            command_ascii_upper((unsigned char)name[i])) {
            return COMMAND_NAME_DIFFERENT;
        }
    }
    return name[length] ? COMMAND_NAME_PREFIX : COMMAND_NAME_EXACT;
}

/** Fold exactly count bytes. The spans must be identical or disjoint.
 * The caller decides whether the span includes the terminating NUL. */
static inline void command_upper_bytes(char *dst, const char *src, size_t count) {
    for (size_t i = 0; i < count; i++) {
        dst[i] = (char)command_ascii_upper((unsigned char)src[i]);
    }
}

/**
 * @brief Match a case-sensitive verb at byte zero, followed by space or NUL.
 * @param line Original input, never modified.
 * @param key Exact verb, without a separator.
 * @param argument Optional output. Borrow everything after the first space,
 *                 including further spaces. A bare verb gives NULL.
 * @return 1 on match, 0 without changing the output on mismatch.
 */
static inline int command_exact_argument(const char *line, const char *key, const char **argument) {
    while (*key) {
        if (*line != *key) {
            return 0;
        }
        line++;
        key++;
    }
    if (*line && *line != ' ') {
        return 0;
    }
    if (argument) {
        *argument = *line ? line + 1 : NULL;
    }
    return 1;
}

/** Match an uppercase ASCII key at byte zero. Only literal spaces separate
 * the borrowed argument. A bare key returns the terminator, a mismatch NULL.
 * Unlike command_word_scan, this syntax accepts neither leading space nor tabs
 * as separators. Do not fold the argument or trim trailing text. */
static inline const char *command_space_argument(const char *line, const char *key) {
    while (*key) {
        if (command_ascii_upper((unsigned char)*line) != (unsigned char)*key) {
            return NULL;
        }
        line++;
        key++;
    }
    return !*line || *line == ' ' ? line + strspn(line, " ") : NULL;
}

/**
 * @brief Copy one literal key and borrow its optional value.
 * @param text Unmodified input. Only the first literal space is a separator.
 * @param key Destination disjoint from text. Case conversion belongs to the caller.
 * @param capacity Key buffer size including the terminator.
 * @param value Receives NULL for a bare key or the suffix, possibly empty.
 * @return One for a nonempty key that fits, zero with both outputs unchanged otherwise.
 */
static inline int command_key_value(const char *text, char *key, size_t capacity,
                                    const char **value) {
    size_t length = strcspn(text, " ");
    if (!length || length >= capacity) {
        return 0;
    }
    memcpy(key, text, length);
    key[length] = 0;
    *value = text[length] ? text + length + 1 : NULL;
    return 1;
}

/** The caller selects a writable NUL-terminated field, not the whole input line. */
static inline void command_lowercase(char *field) {
    for (unsigned char *p = (unsigned char *)field; *p; p++) {
        *p = command_ascii_lower(*p);
    }
}

typedef struct {
    char *word;
    size_t length;
    char *argument;
} CommandWord;

/** Locate a field at byte zero without changing the line. A leading separator
 * yields an empty field. Skip separators only between the field and argument. */
static inline CommandWord command_field_scan(char *line, const char *separators) {
    size_t length = strcspn(line, separators);
    char *end = line + length;
    return (CommandWord){line, length, end + strspn(end, separators)};
}

/** Terminate just the field in a writable line. Both pointers borrow its storage. */
static inline CommandWord command_field_split(char *line, const char *separators) {
    CommandWord token = command_field_scan(line, separators);
    if (line[token.length]) {
        line[token.length] = '\0';
    }
    return token;
}

/** Command grammars that ignore leading spaces and tabs start at the first word. */
static inline CommandWord command_word_scan(char *line) {
    return command_field_scan(line + strspn(line, " \t"), " \t");
}

static inline CommandWord command_word_split(char *line) {
    return command_field_split(line + strspn(line, " \t"), " \t");
}

/** Copy the ASCII-folded word into a separate zeroed key of at least two bytes.
 * Keep the invalid-key marker for overlong words, never a valid prefix.
 * Return the borrowed argument without changing any byte of the input.
 */
static inline char *command_word_upper(char *line, char *key, size_t capacity) {
    CommandWord token = command_word_scan(line);
    if (token.length >= capacity) {
        key[0] = '\x01';
        return token.argument;
    }
    command_upper_bytes(key, token.word, token.length);
    return token.argument;
}

#endif
