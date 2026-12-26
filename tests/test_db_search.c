#define _POSIX_C_SOURCE 200809L
#include "db_index.h"
#include <assert.h>

static void check_changes(DbIndex *index) {
    char title[] = "quoted \"title\"";
    char body[] = "sample tail";
    db_search_set(index, 1, title, body, 6);
    memset(title, 'X', sizeof(title) - 1);
    memset(body, 'Y', sizeof(body) - 1);
    assert(db_search_next(index, 1, "\"title\"", 0) == 1);
    assert(db_search_next(index, 1, "sample", 0) == 1);
    assert(db_search_next(index, 1, "tail", 0) == 0);

    db_search_set(index, 2, "別の記事", "sample", 6);
    assert(db_search_next(index, 2, "sample", 0) == 2);
    assert(db_search_next(index, 1, "sample", 1) == 1);
    assert(db_search_next(index, 2, "sample", 1) == 2);
    assert(db_search_next(index, 7, "記事", 0) == 7);
    assert(db_search_next(index, 1, "別の記事", 0) == 2);
    assert(db_search_next(index, 1, "Sample", 0) == 0);

    db_search_title(index, 1, "replacement");
    assert(db_search_next(index, 1, "quoted", 0) == 0);
    assert(db_search_next(index, 2, "replacement", 1) == 1);
    db_search_title(index, 2, "replacement");
    assert(db_search_next(index, 2, "replacement", 1) == 2);
    assert(db_search_next(index, 1, "replacement", 0) == 1);
    assert(db_search_next(index, 1, "別の記事", 0) == 0);
}

int main(void) {
    DbIndex articles = {0};
    DbIndex mail = {0};
    db_open(&mail, NULL, "", sizeof(uint32_t));
    db_search_open(&mail);
    db_search_set(&mail, 1, "private", "inbox", 5);
    for (unsigned pass = 0; pass < 2; pass++) {
        db_open(&articles, NULL, "", sizeof(uint32_t));
        db_search_open(&articles);
        check_changes(&articles);
        assert(db_search_next(&articles, 1, "private", 0) == 0);
        assert(db_search_next(&mail, 1, "private", 0) == 1);
        assert(db_search_next(&mail, 1, "sample", 0) == 0);

        db_search_open(&articles);
        assert(db_search_next(&articles, 1, "replacement", 0) == 0);
        check_changes(&articles);
        db_close(&articles);
        assert(db_search_next(&mail, 1, "inbox", 0) == 1);
    }
    db_close(&mail);
    puts("PASS: separate article and mail indexes, retitle, both directions, rebuild and reopen");
    return 0;
}
