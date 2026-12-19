#define _POSIX_C_SOURCE 200809L
#include "board_traversal.h"
#include "board_request.h"
#include "article_core.h"
#include "date_filter.h"
#include "erika_k_core.h"
#include "member_core.h"
#include "mmm_notes.h"
#include "wwiv_core.h"
#include <stdio.h>
#include <string.h>

/* NULL requests a read. A non-NULL list with no targets resets only this profile. */
static void flat_list_request(const ArticleActor *actor, FlatScanProfile profile,
                              const MmmScanTargets *targets, BoardResult *r) {
    MmmScanList list;
    ArticleOutcome status = targets ? flat_scanlist_save(actor, profile, targets)
                                    : flat_scanlist(actor, profile, &list);
    if (status != ARTICLE_OK) {
        board_post_result(status, r);
    } else if (!targets) {
        OPERATION_PAGE(r, MMM_SCANLIST, mmm_scanlist, list);
    }
}

static void note_signature(const BoardRequest *q, BoardResult *r, const ArticleActor *actor) {
    MmmSignature signature;
    ArticleOutcome result = q->action == 'G'
                                ? mmm_signature_set(actor, q->scope, q->body, &signature)
                                : mmm_signature_get(actor, &signature);
    if (result != ARTICLE_OK) {
        board_post_result(result, r);
    } else {
        r->service_number = (uint32_t)signature.automatic;
        strcpy(r->draft_body, signature.body);
    }
}

/* Lowercase actions use BIG-Model's flat list, never the MMM list. */
static void note_scanlist(const BoardRequest *q, BoardResult *r, const ArticleActor *actor) {
    if (q->action == 'c' || q->action == 'd') {
        flat_list_request(actor, FLAT_SCAN_BIG_MODEL, NULL, r);
        return;
    }
    MmmScanList list;
    ArticleOutcome result = mmm_note_scanlist(actor, &list);
    if (result != ARTICLE_OK) {
        board_post_result(result, r);
    } else {
        OPERATION_PAGE(r, MMM_SCANLIST, mmm_scanlist, list);
    }
}

/* Return the window even if loading its optional list subsequently fails. */
static void begin_note_check(const BoardRequest *q, BoardResult *r, const ArticleActor *actor) {
    MemberActor member = {q->user, q->user_epoch};
    MemberCheckWindow window;
    MemberCheckKind kind = q->action == 'C' ? MEMBER_CHECK_MMM : MEMBER_CHECK_ARTICLES;
    MemberOutcome status = member_core_check_begin(&member, kind, "", &window);
    if (status != MEMBER_CORE_OK) {
        board_member_result(status, r);
        return;
    }
    r->since = window.since;
    r->until = window.until;
    if (q->scope) {
        note_scanlist(q, r, actor);
    }
}

static void save_note_checkpoint(const BoardRequest *q, BoardResult *r) {
    MemberActor member = {q->user, q->user_epoch};
    MemberOutcome status = q->action == 'T'
                               ? member_core_mmm_set(&member, q->until)
                               : member_core_check_commit(&member, MEMBER_CHECK_MMM, "", q->until);
    if (status != MEMBER_CORE_OK) {
        board_member_result(status, r);
        return;
    }
    r->feedback.checkpoint_saved = 1;
    r->since = q->until;
}

/* Ordered scans may skip a board that became unreadable. The skip flag is
 * number for filtered news, scope for ordered news and notes, absent for F. */
static ArticleOutcome note_articles(const BoardRequest *q, BoardResult *r,
                                    const ArticleActor *actor) {
    ArticlePage page;
    ArticleOutcome result;
    int skip_denied;
    switch (q->action) {
    case 'n':
        skip_denied = q->number != 0;
        result = article_news_filtered(actor, q->board, (ArticleScope)q->scope, q->cursor, q->since,
                                       q->until, q->notes_unread, &page);
        break;
    case 'S':
        skip_denied = q->scope != 0;
        result = article_news_filtered(actor, q->number, q->number ? ARTICLE_HERE : ARTICLE_ALL,
                                       q->cursor, q->since, q->until, q->notes_unread, &page);
        break;
    case 'F':
        skip_denied = 0;
        result = article_browse_board(actor, q->board, q->cursor, q->descending, &page);
        break;
    default:
        skip_denied = q->scope != 0;
        result = article_browse_notes(actor, q->board, q->number, q->cursor, q->descending,
                                      q->notes_unread, *q->title ? q->title : NULL, &page);
        break;
    }
    if (result == ARTICLE_BOARD_DENIED && skip_denied) {
        result = ARTICLE_OK;
    }
    if (result == ARTICLE_OK) {
        OPERATION_PAGE(r, ARTICLES, articles, page);
    }
    return result;
}

void board_note_execute(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = {q->user, q->user_epoch, q->board_grants};
    ArticleOutcome result;
    switch (q->action) {
    case 'g':
    case 'G':
        note_signature(q, r, &actor);
        return;
    case 'C':
    case 'c':
        begin_note_check(q, r, &actor);
        return;
    case 'K':
    case 'T':
        save_note_checkpoint(q, r);
        return;
    case 'D':
    case 'd':
        note_scanlist(q, r, &actor);
        return;
    case 'W':
        result = mmm_note_scanlist_save(&actor, &q->mmm_scanlist);
        break;
    case 'w':
        flat_list_request(&actor, FLAT_SCAN_BIG_MODEL, &q->mmm_scanlist, r);
        return;
    case 'B': {
        ArticleBoardsPage page;
        result = article_board_catalog(&actor, q->scope ? ARTICLE_BOARD_FLAT : ARTICLE_BOARD_TREE,
                                       q->number, q->cursor, &page);
        if (result == ARTICLE_OK) {
            OPERATION_PAGE(r, BOARDS, boards, page);
        }
        break;
    }
    case 'N': {
        uint32_t id;
        result = q->title[0] == '@' ? mmm_note_label_resolve(&actor, q->title + 1, &id)
                                    : article_board_named(&actor, q->title, &id);
        if (result == ARTICLE_OK) {
            r->service_number = id;
        }
        break;
    }
    case 'L': {
        char label[MMM_LABEL_MAX + 1];
        result = mmm_note_label(&actor, q->number, q->scope ? q->title : NULL, label);
        if (result == ARTICLE_OK) {
            r->service_number = q->number;
            strcpy(r->service_text, label);
            snprintf(r->text, sizeof(r->text), "BOARDLABEL %u %s\r\n", q->number,
                     *label ? label : "NONE");
        }
        break;
    }
    default:
        result = note_articles(q, r, &actor);
        break;
    }
    if (result != ARTICLE_OK) {
        board_post_result(result, r);
    }
}

/* Menu flags and the PDS date use separate sequencer keys.
 * Echo the new value only after the member service has saved it. */
static void wwiv_setting_result(const BoardRequest *q, BoardResult *r) {
    MemberActor member = {q->user, q->user_epoch};
    MemberCheckWindow window;
    MemberOutcome status = MEMBER_CORE_INVALID;
    uint64_t value;
    switch (q->action) {
    case WWIV_MENU_GET:
    case WWIV_FILE_DATE_GET:
        status = member_core_check_begin(
            &member, q->action == WWIV_MENU_GET ? MEMBER_CHECK_WWIV_MENU : MEMBER_CHECK_WWIV_FILES,
            "", &window);
        if (status == MEMBER_CORE_OK) {
            r->since = window.since;
        }
        break;
    case WWIV_MENU_SET:
        if (q->number <= 3) {
            status = member_core_sequencer_set(&member, MEMBER_CHECK_WWIV_MENU, q->number);
            if (status == MEMBER_CORE_OK) {
                r->since = q->number;
            }
        }
        break;
    case WWIV_FILE_DATE_SET:
        if (date_filter(q->title, &value)) {
            status = member_core_sequencer_set(&member, MEMBER_CHECK_WWIV_FILES, value);
            if (status == MEMBER_CORE_OK) {
                r->since = value;
            }
        }
        break;
    default:
        break;
    }
    if (status != MEMBER_CORE_OK) {
        board_member_result(status, r);
    }
}

void board_wwiv_execute(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = {q->user, q->user_epoch, q->board_grants};
    switch (q->action) {
    case WWIV_TITLES: {
        ArticlePage page;
        ArticleOutcome result = article_board_titles(&actor, q->board, q->cursor, q->title, &page);
        if (result != ARTICLE_OK) {
            /* A rejected title query has no service action in the existing reply. */
            board_post_result(result, r);
            return;
        }
        OPERATION_PAGE(r, ARTICLES, articles, page);
        break;
    }
    case WWIV_SCANLIST_GET:
        flat_list_request(&actor, FLAT_SCAN_WWIV, NULL, r);
        break;
    case WWIV_SCANLIST_SAVE:
        flat_list_request(&actor, FLAT_SCAN_WWIV, &q->mmm_scanlist, r);
        break;
    default:
        wwiv_setting_result(q, r);
        break;
    }
    r->service_action = q->action;
}

static void erika_mode(const BoardRequest *q, BoardResult *r) {
    MemberActor member = {q->user, q->user_epoch};
    MemberOutcome outcome = MEMBER_CORE_INVALID;
    if (q->action == ERIKA_MODE_LOAD) {
        MemberCheckWindow window;
        outcome = member_core_check_begin(&member, MEMBER_CHECK_ERIKA_MODE, "", &window);
        if (outcome == MEMBER_CORE_OK) {
            r->service_number = (uint32_t)(window.since & ERIKA_MODE_MASK);
        }
    } else if (q->action == ERIKA_MODE_SAVE && q->number <= ERIKA_MODE_MASK) {
        outcome = member_core_sequencer_set(&member, MEMBER_CHECK_ERIKA_MODE, q->number);
        if (outcome == MEMBER_CORE_OK) {
            r->service_number = q->number;
        }
    }
    if (outcome != MEMBER_CORE_OK) {
        board_member_result(outcome, r);
    }
}

void board_erika_execute(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = {q->user, q->user_epoch, q->board_grants};
    r->service_action = q->action;
    switch (q->action) {
    case ERIKA_APPEND_PAGE: {
        ArticlePage page;
        ArticleOutcome status = article_append_page(&actor, q->board, q->number, q->cursor, &page);
        if (status != ARTICLE_OK) {
            board_post_result(status, r);
            return;
        }
        OPERATION_PAGE(r, ARTICLES, articles, page);
        break;
    }
    case ERIKA_SCAN_LOAD:
        flat_list_request(&actor, FLAT_SCAN_ERIKA, NULL, r);
        break;
    case ERIKA_SCAN_SAVE:
        flat_list_request(&actor, FLAT_SCAN_ERIKA, &q->mmm_scanlist, r);
        break;
    default:
        erika_mode(q, r);
        break;
    }
}
