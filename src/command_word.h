#ifndef LINER_COMMAND_WORD_H
#define LINER_COMMAND_WORD_H

/** @file
 * @brief Locate a command and its arguments. Each UI interprets its own keys.
 */
#include <string.h>

typedef struct {
    char *word;
    size_t length;
    char *argument;
} CommandWord;

/** Borrow spans of a NUL-terminated line. Only space and tab separate words.
 * An absent word or argument points at the terminating NUL.
 */
static inline CommandWord command_word_scan(char *line) {
    char *word = line + strspn(line, " \t");
    size_t length = strcspn(word, " \t");
    char *end = word + length;
    return (CommandWord){word, length, end + strspn(end, " \t")};
}

/** Split a writable line in place, replacing only the first separator after
 * the word. Both returned pointers borrow the original storage.
 */
static inline CommandWord command_word_split(char *line) {
    CommandWord token = command_word_scan(line);
    if (token.word[token.length]) {
        token.word[token.length] = '\0';
    }
    return token;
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
    for (size_t i = 0; i < token.length; i++) {
        char c = token.word[i];
        key[i] = c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;
    }
    return token.argument;
}

#endif
