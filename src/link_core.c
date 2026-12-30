#include "link_core.h"
#include "bounded_text.h"
#include "hex_lower.h"
#include "utf8_scalar.h"
#include "link_repository.h"
#include "members.h"
#include "moderation.h"
#include "catalog.h"
#include "board_policy.h"
#include "extras.h"
#include "content_limits.h"
#include "store_limits.h"
#include <stdio.h>
#include <string.h>
#include <openssl/evp.h>
#include <openssl/crypto.h>

int link_content_hash(const char *body, char out[65]) {
    unsigned char digest[32];
    unsigned size = 0;
    if (!EVP_Digest(body, strlen(body), digest, &size, EVP_sha256(), NULL) || size != 32) {
        return 0;
    }
    hex_lower_encode(out, digest, size);
    return 1;
}
static LinkOutcome storage(void) {
    link_repository_fail();
    return LINK_STORAGE;
}
static LinkOutcome admit(const LinkActor *actor, uint32_t board) {
    LinkOutcome health = link_repository_health();
    if (health != LINK_OK) {
        return health;
    }
    if (!actor) {
        return LINK_DENIED;
    }
    policy_context(actor->grants);
    if (actor->user && moderation_session_revoked(actor->user, actor->epoch)) {
        return LINK_REVOKED;
    }
    if (!link_repository_enabled(board, actor->user) || !members_name(actor->user) ||
        !catalog_read(board, actor->user)) {
        return LINK_DENIED;
    }
    return LINK_OK;
}

static void clear_scan_body(char *body, size_t capacity) {
    if (body && capacity) {
        OPENSSL_cleanse(body, capacity);
    }
}

/* Keep the synchronization metadata of a hidden or withdrawn item, but
 * never request its body. Only a live snapshot needs caller storage. */
static int prepare_scan_item(LinkItem *item, LinkQuery query, char *body, size_t capacity,
                             size_t *body_size) {
    if (item->state != LINK_LIVE) {
        item->title[0] = 0;
        return 1;
    }
    if (query != LINK_SNAPSHOT) {
        return 1;
    }
    return body && capacity && link_repository_body(item->id, body, capacity, body_size);
}

LinkOutcome link_core_scan(const LinkActor *actor, uint32_t board, LinkQuery query, uint32_t start,
                           LinkPage *out, char *body, size_t capacity) {
    clear_scan_body(body, capacity);
    if (!out) {
        return LINK_ACTION;
    }
    memset(out, 0, sizeof(*out));
    LinkOutcome result = admit(actor, board);
    if (result != LINK_OK) {
        return result;
    }
    if (query != LINK_METADATA && query != LINK_SNAPSHOT && query != LINK_BATCH) {
        return LINK_ACTION;
    }
    uint32_t id = start ? start : 1;
    unsigned limit = query == LINK_BATCH ? sizeof(out->items) / sizeof(out->items[0]) : 1;
    for (unsigned n = 0; n < limit; n++) {
        LinkItem item = {0};
        int found = link_repository_next(board, id, &item);
        if (found < 0) {
            goto failure;
        }
        if (!found) {
            out->end = 1;
            return LINK_OK;
        }
        if (!prepare_scan_item(&item, query, body, capacity, &out->body_size)) {
            goto failure;
        }
        out->items[out->count++] = item;
        id = item.id + 1;
    }
    return LINK_OK;
failure:
    memset(out, 0, sizeof(*out));
    clear_scan_body(body, capacity);
    return storage();
}
static LinkOutcome lookup(uint32_t board, const char *origin, const char *key, LinkReference *out) {
    if (!hex_lower_valid_field(origin, 64) || !hex_lower_valid_field(key, 64)) {
        return LINK_IDENTITY;
    }
    int done = 1;
    if (!link_repository_lookup(board, origin, key, out, &done) || !done) {
        memset(out, 0, sizeof(*out));
        return storage();
    }
    return LINK_OK;
}
LinkOutcome link_core_lookup(const LinkActor *actor, uint32_t board, const char *origin,
                             const char *key, LinkReference *out) {
    if (!out) {
        return LINK_ACTION;
    }
    memset(out, 0, sizeof(*out));
    LinkOutcome result = admit(actor, board);
    return result == LINK_OK ? lookup(board, origin, key, out) : result;
}

/* Validate the original fields before creating any withdrawal placeholder.
 * Empty required titles have a separate result from missing field pointers. */
static LinkOutcome validate_event_fields(const LinkEvent *input) {
    if (!input->title || !input->body || !input->author || !bounded_text_fits(input->author, 32) ||
        !bounded_text_fits(input->body, CONTENT_BODY)) {
        return LINK_ACTION;
    }
    int valid_title = bounded_text_line(input->title, 80);
    if ((input->kind == 'P' || input->kind == 'T' || input->kind == 'C') &&
        (!valid_title || !*input->title)) {
        return LINK_TITLE;
    }
    if (!bounded_text_line(input->author, 32) || !valid_title || !input->created ||
        input->created > 253402300799ULL) {
        return LINK_ACTION;
    }
    return bounded_text_multiline(input->body, CONTENT_BODY) ? LINK_OK : LINK_ACTION;
}

/* Only a new revision reaches these checks. A replay returns the stored
 * reference after the same access checks as a new event. */
static LinkOutcome validate_successor(const LinkEvent *input, LinkReference ref) {
    int checkpoint = input->kind == 'C' || input->kind == 'W';
    if ((!checkpoint && input->revision != ref.revision + 1) ||
        (!ref.id && input->kind != 'P' && !checkpoint) || (ref.id && input->kind == 'P')) {
        return LINK_PREDECESSOR;
    }
    if (!input->kind || !strchr("PTDCW", input->kind)) {
        return LINK_ACTION;
    }
    if (ref.id && ((link_repository_removed(ref.id) && input->kind != 'W') ||
                   !link_repository_on_board(ref.id, input->board))) {
        return LINK_UNAVAILABLE;
    }
    return validate_event_fields(input);
}

static void format_alias(const LinkEvent *event, char *alias, size_t capacity) {
    size_t author_size = utf8_prefix_bytes(event->author, strlen(event->author), 22);
    snprintf(alias, capacity, "@%.8s:%.*s", event->origin, (int)author_size, event->author);
}

/* Before recording intent, resolve the local target. Use validate-only
 * posting for new articles. Existing checkpoints must match the stored article. */
static LinkOutcome preflight_target(const LinkActor *actor, const LinkEvent *event,
                                    const char *alias, const char *hash, uint32_t *id) {
    if (!*id) {
        if (event->parent && !link_repository_on_board(event->parent, event->board)) {
            return LINK_PARENT;
        }
        return link_repository_post(actor, event, alias, 1, id);
    }
    if (event->kind == 'C') {
        int match = link_repository_matches(*id, event, alias, hash);
        if (match < 0) {
            return storage();
        }
        if (!match) {
            return LINK_CONFLICT;
        }
    }
    return LINK_OK;
}

/* Validate creation before recording intent. Publish the reference only
 * after the actual post (if needed) and recovery have both succeeded. */
static LinkOutcome apply_successor(const LinkActor *actor, const LinkEvent *input,
                                   LinkReference ref, LinkApplied *out) {
    LinkEvent event = *input;
    int create = !ref.id;
    if (create && event.kind == 'W') {
        event.title = "Withdrawn";
        event.body = "[Article withdrawn at origin]\r\n";
    }
    char alias[33], hash[65];
    if (!link_content_hash(event.body, hash)) {
        return storage();
    }
    format_alias(&event, alias, sizeof(alias));
    LinkOutcome result = preflight_target(actor, &event, alias, hash, &ref.id);
    if (result != LINK_OK) {
        return result;
    }
    if (!link_repository_intent(actor, &event, ref.id, alias, hash)) {
        return storage();
    }
    if (create) {
        uint32_t committed = 0;
        if (link_repository_post(actor, &event, alias, 0, &committed) != LINK_OK ||
            committed != ref.id) {
            return storage();
        }
    }
    if (!link_repository_recover()) {
        return storage();
    }
    out->reference.id = ref.id;
    out->reference.revision = event.revision;
    out->created = create;
    return LINK_OK;
}

LinkOutcome link_core_apply(const LinkActor *actor, const LinkEvent *input, LinkApplied *out) {
    if (!out) {
        return LINK_ACTION;
    }
    memset(out, 0, sizeof(*out));
    if (!input) {
        return LINK_ACTION;
    }
    LinkOutcome result = admit(actor, input->board);
    if (result != LINK_OK) {
        return result;
    }
    LinkReference ref = {0};
    result = lookup(input->board, input->origin, input->key, &ref);
    if (result != LINK_OK) {
        return result;
    }
    if (!catalog_write(input->board, actor->user) || policy_menu(input->board) ||
        link_repository_version() != 4) {
        return LINK_POSTING_DENIED;
    }
    if (!input->revision || input->revision > CONTENT_ID_MAX) {
        return LINK_REVISION;
    }
    if (ref.id && input->revision <= ref.revision) {
        out->reference = ref;
        return LINK_OK;
    }
    result = validate_successor(input, ref);
    if (result != LINK_OK) {
        return result;
    }
    return apply_successor(actor, input, ref, out);
}
