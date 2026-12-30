#define _POSIX_C_SOURCE 200809L
#include "board_traversal.h"
#include "board_subscriptions.h"
#include "board_request.h"
#include "command_word.h"
#include "catalog.h"
#include <string.h>
#include "members.h"
#include "moderation.h"
#include <stdio.h>
#include "wani_core.h"
#include "catalog_core.h"
#include "wani_bbs_input.h"

static int wani_pattern(const char *patterns, const char *name, uint32_t id) {
    char number[16];
    snprintf(number, sizeof(number), "#%u", id);
    while (*patterns) {
        patterns += strspn(patterns, " ,\t");
        size_t length = strcspn(patterns, " ,\t");
        if (!length || length > 80) {
            break;
        }
        char pattern[81];
        memcpy(pattern, patterns, length);
        pattern[length] = 0;
        if (wani_match(pattern, name) || (*pattern == '#' && !strcmp(pattern, number))) {
            return 1;
        }
        patterns += length;
    }
    return 0;
}

/* WANI consumes article rows even when the unread index returns note roots.
 * The root author's name and creation time belong to the note, not its latest reply. */
static ArticleOutcome unread_roots(const BoardRequest *q, const ArticleActor *actor,
                                   ArticlePage *page) {
    ArticleNotesPage notes;
    ArticleOutcome outcome =
        article_notes_window(actor, q->board, q->cursor, q->since, q->until, &notes);
    if (outcome != ARTICLE_OK) {
        return outcome;
    }
    /* Notes and article pages have independent capacities. Never publish a partial index. */
    if (notes.count > sizeof(notes.rows) / sizeof(notes.rows[0]) ||
        notes.count > sizeof(page->rows) / sizeof(page->rows[0])) {
        return ARTICLE_STORAGE;
    }
    memset(page, 0, sizeof(*page));
    page->next = notes.next;
    for (unsigned i = 0; i < notes.count; i++) {
        const ArticleNoteRow *note = &notes.rows[i];
        ArticleSummary *row = &page->rows[i];
        *row = note->summary;
        row->created = note->created;
        memcpy(row->author, note->author, sizeof(note->author));
    }
    page->count = notes.count;
    return ARTICLE_OK;
}

static ArticleOutcome browse_page(const BoardRequest *q, const ArticleActor *actor,
                                  ArticlePage *page) {
    if (q->scope == WANI_BROWSE_FLAT) {
        return article_browse_board(actor, q->board, q->cursor, q->descending, page);
    }
    if (q->scope == WANI_BROWSE_NEWS) {
        return article_news_filtered(actor, q->board, ARTICLE_HERE, q->cursor, q->since, q->until,
                                     q->notes_unread, page);
    }
    if (q->scope == WANI_BROWSE_ROOTS && q->notes_unread) {
        return unread_roots(q, actor, page);
    }
    uint32_t root = q->scope == WANI_BROWSE_PAGES ? q->number : 0;
    return article_browse_notes(actor, q->board, root, q->cursor, q->descending, q->notes_unread,
                                *q->title ? q->title : NULL, page);
}

/* An exact name can be shorter than the two-byte abbreviation minimum.
 * Check the parent only after access has been revalidated for this ID. */
static CommandNameMatch board_name_match(const BoardRequest *q, uint32_t id, const char *title) {
    if (q->number && catalog_parent(id) != q->number) {
        return COMMAND_NAME_DIFFERENT;
    }
    size_t length = strlen(q->title);
    CommandNameMatch match = command_match_name(q->title, length, title);
    if (match == COMMAND_NAME_PREFIX && length < 2) {
        return COMMAND_NAME_DIFFERENT;
    }
    return match;
}

/* A prefix remains provisional until the entire authorized search succeeds.
 * Scans use the same access checks but omit menus and password boards. */
static ArticleOutcome query_boards(const BoardRequest *q, const ArticleActor *actor,
                                   BoardResult *r) {
    int resolve = q->action == WANI_RESOLVE;
    MmmScanList list = {0};
    uint32_t prefix = 0;
    for (uint32_t id = 1; id <= CATALOG_MAX; id++) {
        if (!catalog_exists(id)) {
            continue;
        }
        ArticleBoardEntry entry;
        /* Name resolution also visits menus and granted password boards. */
        ArticleOutcome outcome = resolve ? article_enter_board(actor, id, &entry)
                                         : board_scan_target(actor, id, &entry);
        if (outcome == ARTICLE_BOARD_DENIED) {
            continue;
        }
        if (outcome != ARTICLE_OK) {
            return outcome;
        }
        if (resolve) {
            CommandNameMatch match = board_name_match(q, id, entry.title);
            if (match == COMMAND_NAME_EXACT) {
                r->service_number = id;
                return ARTICLE_OK;
            }
            if (!prefix && match == COMMAND_NAME_PREFIX) {
                prefix = id;
            }
            continue;
        }
        if (*q->title && !wani_pattern(q->title, entry.title, id)) {
            continue;
        }
        if (!board_scan_append(&list, id, &entry)) {
            return ARTICLE_INVALID_QUERY;
        }
    }
    if (resolve) {
        if (!prefix) {
            return ARTICLE_BOARD_DENIED;
        }
        r->service_number = prefix;
    } else {
        OPERATION_PAGE(r, MMM_SCANLIST, mmm_scanlist, list);
    }
    return ARTICLE_OK;
}

static void wani_queries(const BoardRequest *q, BoardResult *r) {
    if (!q->user) {
        board_post_result(ARTICLE_LOGIN_REQUIRED, r);
        return;
    }
    ArticleActor actor = {q->user, q->user_epoch, q->board_grants};
    ArticleOutcome outcome;
    if (q->action == WANI_BROWSE) {
        ArticlePage page;
        outcome = browse_page(q, &actor, &page);
        if (outcome == ARTICLE_OK) {
            OPERATION_PAGE(r, ARTICLES, articles, page);
        }
    } else {
        outcome = query_boards(q, &actor, r);
    }
    if (outcome != ARTICLE_OK) {
        board_post_result(outcome, r);
    }
}

/** Read-side views and subscription changes both require a live scan target.
 * Only subscription changes require a member after the target check. */
static void access_board_setting(const BoardRequest *q, BoardResult *r, const ArticleActor *actor) {
    ArticleBoardEntry entry;
    ArticleOutcome result = board_scan_target(actor, q->number, &entry);
    if (result != ARTICLE_OK) {
        board_post_result(result, r);
        return;
    }
    if (q->action == WANI_VIEW_GET) {
        if (!board_wani_view_get(q->number, &r->service_number)) {
            r->feedback.failed = 1;
        }
        return;
    }
    if (!q->user || !board_subscription_save(SUBSCRIPTIONS_WANI, q->user, q->number,
                                             q->action == WANI_SUBSCRIBE)) {
        r->feedback.failed = 1;
    }
}

static void list_subscriptions(const BoardRequest *q, BoardResult *r, const ArticleActor *actor) {
    if (!q->user || members_pending(q->user) ||
        moderation_session_revoked(q->user, q->user_epoch)) {
        r->feedback.failed = 1;
        return;
    }
    if (!board_subscription_list(SUBSCRIPTIONS_WANI, actor, r)) {
        r->feedback.failed = 1;
    }
}

/** Layout changes use catalog management rights, including the site-wide default. */
static void save_view(const BoardRequest *q, BoardResult *r) {
    CatalogActor manager = {q->user, q->user_epoch};
    CatalogOutcome permission =
        q->number ? catalog_core_manage(&manager, q->number) : catalog_core_admin(&manager);
    if (permission != CATALOG_CORE_OK) {
        if (permission == CATALOG_CORE_REVOKED) {
            r->revoked = 1;
        }
        r->feedback.failed = 1;
        return;
    }
    if (!board_wani_view_save(q->number, q->scope)) {
        r->feedback.failed = 1;
    }
}

static void configure_sequence(const BoardRequest *q, BoardResult *r) {
    MemberActor member = {q->user, q->user_epoch};
    MemberCheckWindow window;
    MemberOutcome outcome;
    if (q->action == WANI_SEQUENCE_GET) {
        outcome = member_core_check_begin(&member, MEMBER_CHECK_WANI, "", &window);
        if (outcome == MEMBER_CORE_OK) {
            r->since = window.since;
            r->until = window.until;
        }
    } else if (q->action == WANI_SEQUENCE_SET) {
        outcome = member_core_sequencer_set(&member, MEMBER_CHECK_WANI, q->until);
    } else {
        outcome = member_core_check_commit(&member, MEMBER_CHECK_WANI, "", q->until);
    }
    board_member_failed(outcome, r);
}

void board_wani_execute(const BoardRequest *q, BoardResult *r) {
    if (q->action >= WANI_BROWSE && q->action <= WANI_SCAN_TARGETS) {
        wani_queries(q, r);
        return;
    }
    ArticleActor article = {q->user, q->user_epoch, q->board_grants};
    if (q->action == WANI_WITHDRAW || q->action == WANI_RETITLE) {
        ArticleOutcome outcome = article_wani_change(&article, q->board, q->number, q->cursor == 1,
                                                     q->action == WANI_RETITLE ? q->title : NULL);
        if (outcome != ARTICLE_OK) {
            board_post_result(outcome, r);
        }
        return;
    }
    r->service_action = q->action;
    if (q->action == WANI_VIEW_GET || q->action == WANI_SUBSCRIBE ||
        q->action == WANI_UNSUBSCRIBE) {
        access_board_setting(q, r, &article);
    } else if (q->action == WANI_VIEW_SET) {
        save_view(q, r);
    } else if (q->action == WANI_SUBSCRIPTIONS) {
        list_subscriptions(q, r, &article);
    } else if (q->action >= WANI_SEQUENCE_GET && q->action <= WANI_SEQUENCE_ADVANCE) {
        configure_sequence(q, r);
    } else {
        r->feedback.failed = 1;
    }
}
