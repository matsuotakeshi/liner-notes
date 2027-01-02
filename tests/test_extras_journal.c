/* Real extras journal and indexes. Only the member directory and moderation
 * sequence are fixtures. Run in a disposable directory. */
#define _POSIX_C_SOURCE 200809L
#include "extras.h"
#include "members.h"
#include "event_frame.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t actions;

uint32_t moderation_count(void) {
    return actions;
}

const char *members_name(uint32_t id) {
    return id == 1 ? "owner" : id == 2 ? "other" : NULL;
}

uint32_t members_find(const char *name) {
    return !strcmp(name, "other") ? 2 : 0;
}

static void write_profile(void) {
    char text[EXTRA_TEXT_MAX + 2];
    memset(text, 'a', sizeof(text));
    text[sizeof(text) - 1] = 0;
    assert(!extras_set('B', 1, 1, text));
    text[EXTRA_TEXT_MAX] = 0;
    assert(extras_set('B', 1, 1, text));
    text[81] = 0;
    assert(!extras_set('H', 1, 1, text));
    text[80] = 0;
    assert(extras_set('H', 1, 1, text));

    const char keys[] = "ROIWK";
    for (unsigned i = 0; keys[i]; i++) {
        assert(extras_set(keys[i], 1, 1, keys + i));
        assert(!extras_set(keys[i], 1, 2, "wrong owner"));
        assert(!extras_set(keys[i], 3, 3, "unknown owner"));
    }
    assert(!extras_set('H', 1, 2, "wrong owner"));
    assert(!extras_set('B', 1, 2, "wrong owner"));
    assert(!extras_set('R', 1, 1, "bad\nvalue"));
    assert(!extras_set('X', 1, 1, "unknown field"));
    assert(!extras_set(0, 1, 1, "terminator"));
}

static void check_profile(void) {
    assert(strlen(extras_handle(1)) == 80);
    assert(strlen(extras_bio(1)) == EXTRA_TEXT_MAX);
    const char keys[] = "ROIWK";
    for (unsigned i = 0; keys[i]; i++) {
        assert(!strcmp(extras_field(1, i), keys + i));
    }
    assert(!*extras_field(1, 5) && !*extras_field(0, 0));
    assert(extras_profile_match(1, "IWK"));
    assert(!extras_profile_match(1, "aaa"));
    assert(!extras_profile_match(2, "IWK"));
}

static void check_history(void) {
    /* Profile writes and a repeated withdrawal must not shift article positions. */
    assert(extras_audit_count() == 3 && extras_removed(2));
    ExtrasArticleEdits edits = extras_article_edits(1);
    assert(!strcmp(edits.title, "title") && !strcmp(edits.author, "other"));

    const char kinds[] = "T-A-D-";
    uint32_t expected = 0;
    for (uint32_t i = 1; i <= 6; i++) {
        ModerationEntry entry;
        uint32_t sequence;
        assert(extras_audit_entry(i, &entry, &sequence));
        if (kinds[i - 1] == '-') {
            expected++;
            assert(sequence == expected);
        } else {
            assert(!sequence && entry.sequence == i && entry.kind == kinds[i - 1]);
            assert(entry.actor == 1 && entry.target == (entry.kind == 'D' ? 2u : 1u));
        }
    }
}

int main(int argc, char **argv) {
    if (argc != 2 || strcmp(argv[1], "--temporary-directory")) {
        return 1;
    }
    assert(extras_open("local", 2));
    assert(extras_descriptor() >= 0 && !extras_broken());
    assert(extras_set('T', 1, 1, "title"));
    actions = 1;
    write_profile();
    assert(extras_set('A', 1, 1, "other"));
    actions = 2;
    assert(extras_set('D', 2, 1, ""));
    assert(extras_set('D', 2, 1, ""));
    assert(!extras_set('T', 2, 1, "withdrawn"));
    actions = 3;
    check_profile();
    check_history();
    extras_close();

    assert(extras_descriptor() < 0 && !extras_audit_count());
    assert(extras_open("local", 2));
    check_profile();
    check_history();
    extras_close();
    puts("PASS: legacy profile ownership and mixed article history survive extras replay");
    return 0;
}
