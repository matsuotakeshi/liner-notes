#include "link_adapter.h"
#include "link_core.h"
#include "link_repository.h"
#include <openssl/crypto.h>
#include <stdio.h>

/* Wire replies are keyed by Core outcomes. Unknown outcomes use the legacy action error. */
static const char *const errors[] = {
    [LINK_DENIED] = "ERR link denied",
    [LINK_REVOKED] = "ERR session revoked",
    [LINK_BOARD_STORAGE] = "ERR board policy storage",
    [LINK_EXTRAS_STORAGE] = "ERR extras storage",
    [LINK_MEMBER_STORAGE] = "ERR member storage unavailable",
    [LINK_STORAGE] = "ERR link storage; restart inspection required",
    [LINK_IDENTITY] = "ERR link identity",
    [LINK_POSTING_DENIED] = "ERR link posting denied",
    [LINK_REVISION] = "ERR link revision",
    [LINK_PREDECESSOR] = "ERR link missing predecessor",
    [LINK_UNAVAILABLE] = "ERR link article unavailable",
    [LINK_TITLE] = "ERR link title",
    [LINK_CONFLICT] = "ERR link checkpoint conflicts with immutable article",
    [LINK_PARENT] = "ERR link parent unavailable",
    [LINK_POST_LOGIN] = "ERR login required",
    [LINK_POST_VERSION] = "ERR member posting needs RTBOARD3",
    [LINK_POST_STORAGE] = "ERR storage unavailable",
    [LINK_POST_PARENT] = "ERR no parent",
    [LINK_POST_BODY] = "ERR body limit",
    [LINK_POST_FULL] = "ERR board full",
    [LINK_POST_DRAFT] = "ERR draft",
    [LINK_POST_CAPACITY] = "ERR legacy board capacity; compact to RTBOARD4 first",
    [LINK_POST_UNCERTAIN] = "ERR storage uncertain; restart inspection required",
};

static void reject(LinkOutcome outcome, BoardResult *r) {
    const char *message = "ERR link action";
    if ((unsigned)outcome < sizeof(errors) / sizeof(errors[0]) && errors[outcome]) {
        message = errors[outcome];
    }
    if (outcome == LINK_REVOKED) {
        r->revoked = 1;
    }
    OPENSSL_cleanse(r->text, sizeof(r->text));
    r->feedback.failed = 1;
    snprintf(r->text, sizeof(r->text), "%s\r\n", message);
}

static const char *wire_state(LinkState state) {
    switch (state) {
    case LINK_WITHDRAWN:
        return "WITHDRAWN";
    case LINK_HIDDEN:
        return "HIDDEN";
    default:
        return "LIVE";
    }
}

/* Core supplies visible fields. Only a single-item snapshot carries body bytes. */
static LinkOutcome render_page(const LinkPage *page, LinkQuery query, BoardResult *r) {
    size_t used = 0;
    size_t body_size = query == LINK_SNAPSHOT ? page->body_size : 0;
    for (unsigned i = 0; i < page->count; i++) {
        const LinkItem *item = &page->items[i];
        size_t available = sizeof(r->text) - used;
        int n =
            snprintf(r->text + used, available,
                     "LINK ITEM %u %u %llu %s %s %s %u\r\nAUTHOR %s\r\nTITLE %s\r\nBODY %zu\r\n%s",
                     item->id, item->parent, (unsigned long long)item->created,
                     wire_state(item->state), item->origin, item->key, item->revision, item->author,
                     item->title, body_size, body_size ? r->draft_body : "");
        if (n < 0 || (size_t)n >= available) {
            link_repository_fail();
            return LINK_STORAGE;
        }
        used += (size_t)n;
    }
    if (page->end) {
        snprintf(r->text + used, sizeof(r->text) - used, "LINK END\r\n");
    }
    return LINK_OK;
}

static LinkOutcome scan(const LinkActor *actor, const BoardRequest *q, LinkQuery query,
                        BoardResult *r) {
    LinkPage page;
    LinkOutcome outcome = link_core_scan(actor, q->board, query, q->cursor, &page, r->draft_body,
                                         sizeof(r->draft_body));
    if (outcome == LINK_OK) {
        outcome = render_page(&page, query, r);
    }
    OPENSSL_cleanse(r->draft_body, sizeof(r->draft_body));
    return outcome;
}

static LinkOutcome lookup(const LinkActor *actor, const BoardRequest *q, BoardResult *r) {
    LinkReference reference;
    LinkOutcome outcome =
        link_core_lookup(actor, q->board, q->link_origin, q->link_article, &reference);
    if (outcome == LINK_OK) {
        snprintf(r->text, sizeof(r->text), "LINK LOOKUP %u %u\r\n", reference.id,
                 reference.revision);
    }
    return outcome;
}

static LinkOutcome apply_event(const LinkActor *actor, const BoardRequest *q, BoardResult *r) {
    LinkEvent event = {.board = q->board,
                       .revision = q->cursor,
                       .parent = q->number,
                       .created = q->since,
                       .kind = (char)q->action,
                       .origin = q->link_origin,
                       .key = q->link_article,
                       .author = q->username,
                       .title = q->title,
                       .body = q->body};
    LinkApplied applied;
    LinkOutcome outcome = link_core_apply(actor, &event, &applied);
    if (outcome == LINK_OK) {
        if (applied.created) {
            r->selected = applied.reference.id;
        }
        snprintf(r->text, sizeof(r->text), "LINK APPLIED %u %u\r\n", applied.reference.id,
                 applied.reference.revision);
    }
    return outcome;
}

void board_link_execute(const BoardRequest *q, BoardResult *r) {
    LinkActor actor = {.user = q->user, .epoch = q->user_epoch, .grants = q->board_grants};
    LinkOutcome outcome;
    switch (q->action) {
    case 'S':
        outcome = scan(&actor, q, LINK_SNAPSHOT, r);
        break;
    case 'M':
        outcome = scan(&actor, q, LINK_METADATA, r);
        break;
    case 'B':
        outcome = scan(&actor, q, LINK_BATCH, r);
        break;
    case 'L':
        outcome = lookup(&actor, q, r);
        break;
    default:
        outcome = apply_event(&actor, q, r);
        break;
    }
    if (outcome != LINK_OK) {
        reject(outcome, r);
    }
}
