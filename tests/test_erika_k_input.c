#include "erika_k_input.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void file_aliases(void) {
    const char *direct[][2] = {{"FJ", "cd"}, {"FX", "list"}, {"FR", "info"},
                               {"FW", "put"}, {"BAT", "batch"}};
    const char *local[][2] = {{"FIND", "find"}, {"MORE", "more"}, {"ADD", "add"},
                              {"GET", "get"},   {"TEXT", "text"}, {"UNLOCK", "unlock"}};
    for (size_t i = 0; i < sizeof(direct) / sizeof(*direct); i++) {
        for (int in_filer = 0; in_filer <= 1; in_filer++) {
            const char *alias = erika_k_file_alias(direct[i][0], in_filer);
            assert(alias && !strcmp(alias, direct[i][1]));
        }
    }
    for (size_t i = 0; i < sizeof(local) / sizeof(*local); i++) {
        assert(!erika_k_file_alias(local[i][0], 0));
        const char *alias = erika_k_file_alias(local[i][0], 1);
        assert(alias && !strcmp(alias, local[i][1]));
    }
    assert(!erika_k_file_alias("F", 1) && !erika_k_file_alias("FXS", 1));
    assert(!erika_k_file_alias("FKILL", 1) && !erika_k_file_alias("FM", 1));
}

int main(void) {
    file_aliases();
    char line[] = " \tbR  125 Mixed case";
    ErikaCommand c = erika_k_command(line);
    assert(!strcmp(c.key, "BR") && !strcmp(c.argument, "125 Mixed case"));
    assert(!strcmp(line, " \tbR  125 Mixed case"));
    char long_word[] = "ABCDEFGHIJKLMNOP Delete";
    assert(erika_k_command(long_word).key[0] == '\x01');
    char empty[] = " \t";
    assert(!*erika_k_command(empty).key);
    char edge[] = " \tabcdefghijklmno\t  MiXeD ";
    c = erika_k_command(edge);
    assert(!strcmp(c.key, "ABCDEFGHIJKLMNO") && c.argument == edge + 20);
    assert(!strcmp(edge, " \tabcdefghijklmno\t  MiXeD "));
    c = erika_k_command(long_word);
    assert(!c.key[1] && c.argument == long_word + 17 && !strcmp(c.argument, "Delete"));
    uint32_t value;
    value = 99;
    assert(!erika_k_number("", &value) && value == 99);
    assert(!erika_k_number("12x", &value) && value == 99);
    assert(erika_k_number("00", &value) && value == 0);
    assert(erika_k_number("4294967295", &value) && value == UINT32_MAX);
    assert(!erika_k_number("4294967296", &value) && value == UINT32_MAX);
    assert(!erika_k_number("1 2", &value) && !erika_k_number("-2", &value));
    puts("PASS Erika-K command folding, immutable arguments and numeric bounds");
}
