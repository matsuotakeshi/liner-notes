#include "message_flow_core.h"
#include "app_limits.h"
#include <string.h>

void gather_flow_read_submitted(GatherFlow *g, int read_only, int accepted) {
    int mode = read_only ? GATHER_READ_ONLY : GATHER_READ_THEN_EDIT;
    g->pending = accepted ? mode : GATHER_IDLE;
}

void gather_flow_post_submitted(GatherFlow *g, int accepted) {
    g->pending = accepted ? GATHER_POSTING : GATHER_IDLE;
}

static GatherEffect finish_reading(GatherFlow *g) {
    if (g->mode == GATHER_READ_ONLY) {
        g->mode = GATHER_IDLE;
        return GATHER_CLOSED;
    }
    g->lines = 0;
    return GATHER_EDIT;
}

/** A page consumes navigation keys without appending them to the draft. */
static GatherEffect gather_page_input(GatherFlow *g, GatherInput input) {
    if (input == GATHER_INPUT_FINISH || input == GATHER_INPUT_QUIT) {
        g->cursor = 0;
        return finish_reading(g);
    }
    return input == GATHER_INPUT_NEXT ? GATHER_NEXT_PAGE : GATHER_NO_EFFECT;
}

/** Append a validated line and CRLF atomically with respect to capacity errors. */
static int gather_append_line(char *body, size_t capacity, const char *text) {
    static const char ending[] = "\r\n";
    size_t used = strlen(body);
    size_t size = strlen(text);
    if (used >= capacity || capacity - used < sizeof(ending) ||
        size > capacity - used - sizeof(ending)) {
        return 0;
    }
    memcpy(body + used, text, size);
    memcpy(body + used + size, ending, sizeof(ending));
    return 1;
}

GatherEffect gather_flow_input(GatherFlow *g, GatherInput input, const char *text, int line_valid,
                               char *body, size_t capacity) {
    if (input == GATHER_INPUT_CANCEL) {
        g->mode = GATHER_IDLE;
        g->cursor = 0;
        g->lines = 0;
        return GATHER_ABORTED;
    }
    if (g->cursor) {
        return gather_page_input(g, input);
    }
    if (input != GATHER_INPUT_FINISH) {
        if (!line_valid || !gather_append_line(body, capacity, text)) {
            return GATHER_INVALID;
        }
        g->lines++;
        if (g->lines < GATHER_MAX_LINES) {
            return GATHER_NO_EFFECT;
        }
    }
    if (!g->lines) {
        g->mode = GATHER_IDLE;
        return GATHER_EMPTY;
    }
    return GATHER_POST;
}

GatherEffect gather_flow_complete(GatherFlow *g, GatherResponse response, uint32_t next) {
    if (!g->pending) {
        return GATHER_NO_EFFECT;
    }
    int mode = g->pending;
    g->pending = GATHER_IDLE;
    if (response == GATHER_RESPONSE_PAGE) {
        g->cursor = next;
        g->mode = mode;
        return next ? GATHER_NO_EFFECT : finish_reading(g);
    }
    if (response == GATHER_RESPONSE_SAVED) {
        g->mode = GATHER_IDLE;
        g->lines = 0;
        return GATHER_SAVED;
    }
    return GATHER_FAILED;
}
int sysop_mail_ready(const SysopMailFlow *m, uint64_t now) {
    return now >= m->after;
}
int sysop_mail_title_valid(const char *title) {
    if (!title || !*title || strlen(title) > 80) {
        return 0;
    }
    for (const unsigned char *p = (const unsigned char *)title; *p; p++) {
        if (*p < 32 || *p == 127) {
            return 0;
        }
    }
    return 1;
}
void sysop_mail_submitted(SysopMailFlow *m, int accepted) {
    m->pending = !!accepted;
}
SysopMailEffect sysop_mail_complete(SysopMailFlow *m, int sent, uint64_t now) {
    if (!m->pending) {
        return SYSOP_MAIL_NONE;
    }
    m->pending = 0;
    if (!sent) {
        return SYSOP_MAIL_RETRY;
    }
    m->after = now + 30000;
    return SYSOP_MAIL_SENT;
}
