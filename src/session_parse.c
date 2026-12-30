#define _POSIX_C_SOURCE 200809L
#include "editor_core.h"
#include "batch_protocol.h"
#include "list_navigation_protocol.h"
#include "traversal_protocol.h"
#include "editor_commands.h"
#include "editor_view.h"
#include "classic_input.h"
#include "terminal_pager.h"
#include "connector_protocol.h"
#include "runtime_limits.h"
#include "app_limits.h"
#include "session_internal.h"
#include "article_core.h"
#include "bounded_text.h"
#include "command_word.h"
#include "content_limits.h"
#include "decimal_input.h"
#include "menu.h"
#include "chat.h"
#include "date_filter.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <openssl/crypto.h>

int session_impl_number_arg(const char *p, uint32_t *number, const char **rest) {
    return decimal_content_prefix(p, number, rest);
}

const char *session_impl_page_filter(const char *text, uint32_t maximum, uint32_t *cursor) {
    const char *tail;
    uint32_t value;
    if (!text || !session_impl_number_arg(text, &value, &tail) || *tail != ' ' || value > maximum) {
        return NULL;
    }
    *cursor = value;
    return tail + 1;
}

int session_impl_audit_number(const char *p, uint32_t *out) {
    return decimal_field(p, 1, out);
}

/* Keep the original strict single-space grammar, including the final
 * separator check. No request fields change if tokenization fails. */
static unsigned audit_tokens(char *text, char **tokens, unsigned capacity) {
    unsigned count = 0;
    for (;;) {
        if (count == capacity || !*text || *text == ' ') {
            return 0;
        }
        tokens[count++] = text;
        char *separator = strchr(text, ' ');
        if (!separator) {
            return count;
        }
        *separator = 0;
        text = separator + 1;
    }
}

static int audit_actor_name(const char *name) {
    if (strlen(name) > 32) {
        return 0;
    }
    for (const unsigned char *v = (const unsigned char *)name; *v; v++) {
        if (*v < 33 || *v > 126) {
            return 0;
        }
    }
    return 1;
}

/* ACTOR and ACTORID share a single selector slot, independent of ARTICLE. */
static int audit_actor_filter(BoardRequest *q, const char *key, const char *value) {
    if (!strcmp(key, "ACTORID")) {
        return session_impl_audit_number(value, &q->audit_actor) && q->audit_actor <= MEMBER_MAX;
    }
    if (strcmp(key, "ACTOR") || !audit_actor_name(value)) {
        return 0;
    }
    strcpy(q->title, value);
    return 1;
}

int session_impl_audit_arguments(const char *args, BoardRequest *q) {
    if (!strcmp(args, "ALL")) {
        return 1;
    }
    char copy[256];
    if (strlen(args) >= sizeof(copy)) {
        return 0;
    }
    strcpy(copy, args);
    char *tokens[8];
    unsigned count = audit_tokens(copy, tokens, sizeof(tokens) / sizeof(tokens[0]));
    if (!count) {
        return 0;
    }
    unsigned i = 0;
    if (strcmp(tokens[0], "ARTICLE") && strcmp(tokens[0], "ACTOR") &&
        strcmp(tokens[0], "ACTORID")) {
        if (!session_impl_audit_number(tokens[0], &q->number)) {
            return 0;
        }
        i++;
    }
    int actor_set = 0;
    for (; i < count; i += 2) {
        if (i + 1 == count) {
            return 0;
        }
        const char *key = tokens[i], *value = tokens[i + 1];
        if (!strcmp(key, "ARTICLE")) {
            if (q->audit_article || !session_impl_audit_number(value, &q->audit_article) ||
                q->audit_article > CONTENT_ID_MAX) {
                return 0;
            }
            continue;
        }
        if (actor_set || !audit_actor_filter(q, key, value)) {
            return 0;
        }
        actor_set = 1;
    }
    return 1;
}

void session_impl_audit_command(const Ui *ui, uint32_t cursor, char *out, size_t size) {
    size_t n = (size_t)snprintf(out, size, "AUDIT");
    if (cursor) {
        n += (size_t)snprintf(out + n, size - n, " %u", cursor);
    }
    if (ui->audit_article) {
        n += (size_t)snprintf(out + n, size - n, " ARTICLE %u", ui->audit_article);
    }
    if (ui->audit_actor) {
        snprintf(out + n, size - n, " ACTORID %u", ui->audit_actor);
    }
}

int session_impl_safe_text(const char *p) {
    return bounded_text_line(p, SIZE_MAX);
}

int session_impl_scan_direction(const char *arg, int *descending, const char **filter) {
    if (command_exact_argument(arg, "DESC", filter)) {
        *descending = 1;
    } else if (command_exact_argument(arg, "ASC", filter)) {
        *descending = 0;
    } else {
        return 0;
    }
    return 1;
}

int session_impl_find_arguments(const char *arg, BoardRequest *q) {
    const char *author;
    if (command_exact_argument(arg, "ALL", &author) && author) {
        q->scope = ARTICLE_ALL;
    } else if (command_exact_argument(arg, "HERE", &author) && author) {
        q->scope = ARTICLE_HERE;
    } else if (command_exact_argument(arg, "SUBTREE", &author) && author) {
        q->scope = ARTICLE_SUBTREE;
    } else {
        return 0;
    }

    const char *separator = strchr(author, ' ');
    if (!separator || separator == author) {
        return 0;
    }
    size_t length = (size_t)(separator - author);
    const char *title = separator + 1;
    if (length >= sizeof(q->username) || !*title || !bounded_text_line(title, BOARD_TITLE)) {
        return 0;
    }
    memcpy(q->username, author, length);
    q->username[length] = 0;
    strcpy(q->title, title);
    return 1;
}
