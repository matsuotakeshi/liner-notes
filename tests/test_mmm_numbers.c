#include "mmm_input.h"
#include <assert.h>
#include <stddef.h>
#include <string.h>

#ifdef NDEBUG
#error "Numeric contract checks require assertions"
#endif

/**
 * @brief Pin both the success flag and writes made before rejecting trailing text.
 * @note The sentinel distinguishes rejected prefixes from a valid prefix plus junk.
 */
static void check_numbers(void) {
    static const struct {
        const char *text;
        int accepted;
        uint32_t value;
    } cases[] = {
        {"0001", 1, 1},
        {"", 0, 99},
        {"0", 0, 99},
        {"000", 0, 99},
        {" 1", 0, 99},
        {"-1", 0, 99},
        {"+1", 0, 99},
        {"12x", 0, 12},
        {"12 ", 0, 12},
        {"4294967295", 1, UINT32_MAX},
        {"4294967295x", 0, UINT32_MAX},
        {"4294967296", 0, 99},
        {"18446744073709551616", 0, 99},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        uint32_t value = 99;
        int accepted = mmm_number(cases[i].text, &value);
        assert(accepted == cases[i].accepted);
        assert(value == cases[i].value);
    }
}

/**
 * @brief Check the borrowed tail and endpoints even when a range is rejected.
 * @note An absent numeric prefix leaves the default range and the original tail.
 */
static void check_ranges(void) {
    static const struct {
        const char *text;
        uint32_t lines;
        int accepted;
        uint32_t first;
        uint32_t last;
        int complement;
        size_t offset;
    } cases[] = {
        {"", 3, 1, 1, 3, 0, 0},
        {"12x", 20, 1, 12, 12, 0, 2},
        {"! 2 , $ word new", 3, 1, 2, 3, 1, 8},
        {",2\tend", 3, 1, 1, 2, 0, 3},
        {"2,", 3, 1, 2, 3, 0, 2},
        {"3,2", 3, 0, 3, 2, 0, 3},
        {"4x", 3, 0, 4, 4, 0, 1},
        {"$", 0, 0, 0, 0, 0, 1},
        {"4294967295!", UINT32_MAX, 1, UINT32_MAX, UINT32_MAX, 0, 10},
        {"4294967296", 3, 1, 1, 3, 0, 0},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        uint32_t first = 99;
        uint32_t last = 99;
        int complement = -1;
        const char *tail = NULL;
        int accepted = mmm_range(cases[i].text, cases[i].lines, &first, &last, &complement, &tail);
        assert(accepted == cases[i].accepted);
        assert(first == cases[i].first);
        assert(last == cases[i].last);
        assert(complement == cases[i].complement);
        assert(cases[i].offset <= strlen(cases[i].text));
        assert(tail == cases[i].text + cases[i].offset);
    }
}

/** @brief Preserve the distinction between a numeric field and an entire number. */
static void check_number_fields(void) {
    static const struct {
        const char *text;
        uint32_t number;
        const char *tail;
    } cases[] = {
        {"1", 1, ""},
        {"00000000001\t Mixed  Text \t", 1, "Mixed  Text \t"},
        {"4294967295  confirm", UINT32_MAX, "confirm"},
        {"42\t \tConfirm", 42, "Confirm"},
        {"4 \t ", 4, ""},
        {" 1 text", 0, NULL},
        {"1x text", 0, NULL},
        {"1\ntext", 0, NULL},
        {"#1 text", 0, NULL},
        {"4294967296 text", 0, NULL},
        {"0 confirm", 0, NULL},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char line[64];
        assert(strlen(cases[i].text) < sizeof(line));
        strcpy(line, cases[i].text);
        const char *tail = mmm_split_verb(line);
        uint32_t number;
        assert(mmm_number(line, &number) == (cases[i].tail != NULL));
        uint32_t parsed = 99;
        const char *rest = mmm_number_tail(cases[i].text, MMM_FIELD_NUMBER, &parsed);
        if (!cases[i].tail) {
            assert(!rest && parsed == 99);
        } else {
            assert(rest == cases[i].text + (tail - line));
            assert(parsed == cases[i].number && !strcmp(rest, cases[i].tail));
        }
        if (cases[i].tail) {
            assert(number == cases[i].number && !strcmp(tail, cases[i].tail));
        }
    }
}

/** @brief A board prefix and the MASH wire digit limit apply only to their own commands. */
static void check_number_modes(void) {
    uint32_t id = 99;
    assert(!mmm_number_tail("##1 name", MMM_FIELD_BOARD, &id));
    assert(!mmm_number_tail("#1 name", MMM_FIELD_MASH_WIRE, &id));
    assert(!mmm_number_tail("00000000001 text", MMM_FIELD_MASH_WIRE, &id));
    assert(id == 99);
    const char *label = mmm_number_tail("#00000000001\t Ab.C", MMM_FIELD_BOARD, &id);
    assert(label && !strcmp(label, "Ab.C") && id == 1);
    const char *empty = mmm_number_tail("42", MMM_FIELD_BOARD, &id);
    assert(empty && !*empty && id == 42);
    const char *text = mmm_number_tail("0000000002  Send Me", MMM_FIELD_MASH_WIRE, &id);
    assert(text && !strcmp(text, "Send Me") && id == 2);
}

int main(void) {
    check_numbers();
    check_number_fields();
    check_number_modes();
    check_ranges();
    return 0;
}
