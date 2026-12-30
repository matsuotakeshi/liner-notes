#include "traversal_protocol.h"
#include "article_core.h"
#include "bounded_text.h"
#include <stdio.h>
#include <string.h>

int check_traversal_mode(CheckTraversal *check, const char *mode) {
    if (!strcmp(mode, "AUTO")) {
        check->automatic = 1;
    } else if (!strcmp(mode, "MANUAL")) {
        check->automatic = 0;
    } else {
        return 0;
    }
    return 1;
}

unsigned check_traversal_select(CheckTraversal *c, const char *kind, uint32_t board) {
    c->key[0] = 0;
    c->scope = ARTICLE_ALL;
    c->board = board;
    if (!strcmp(kind, "MAIL")) {
        return CHECK_TARGET_MAIL;
    }
    if (!strcmp(kind, "FILES")) {
        return CHECK_TARGET_FILES;
    }
    static const char files[] = "FILES ";
    if (!strncmp(kind, files, sizeof(files) - 1)) {
        const char *path = kind + sizeof(files) - 1;
        if (!bounded_text_pipe_field(path, 48)) {
            return CHECK_TARGET_INVALID;
        }
        strcpy(c->key, path);
        return CHECK_TARGET_FILES;
    }

    if (!strcmp(kind, "ARTICLES") || !strcmp(kind, "ARTICLES ALL")) {
        return CHECK_TARGET_ARTICLES;
    }
    if (!strcmp(kind, "ARTICLES HERE")) {
        c->scope = ARTICLE_HERE;
    } else if (!strcmp(kind, "ARTICLES SUBTREE")) {
        c->scope = ARTICLE_SUBTREE;
    } else {
        return CHECK_TARGET_INVALID;
    }
    snprintf(c->key, sizeof(c->key), "%u:%u", board, (unsigned)c->scope);
    return CHECK_TARGET_ARTICLES;
}

void check_traversal_response(CheckTraversal *c, const char *text) {
    const char *end = strstr(text, "END NEXT ");
    unsigned next = 0;
    if (end) {
        sscanf(end, "END NEXT %u", &next);
    }
    check_traversal_page(c, end != NULL, next);
}
