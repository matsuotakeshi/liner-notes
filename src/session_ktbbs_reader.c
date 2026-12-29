/* KTBBS article navigation. The current question and the last displayed page
 * belong to this session. Every selection still goes through the MMM requests. */
#include "session_mmm_internal.h"
#include "command_word.h"
#include "ktbbs_input.h"
#include <string.h>

static void browse(Session *s, MmmBrowse kind, uint32_t start, int reverse) {
    mmm_stop_search(mmm_state(s));
    mmm_ui_browse(s, kind, (MmmBrowseRange){.start = start, .descending = reverse});
}

static void find_page(Session *s, uint32_t cursor) {
    const KtbbsUi *k = ktbbs_view(s);
    MmmFindField field = k->find_author ? MMM_FIND_AUTHOR : MMM_FIND_TEXT;
    mmm_find_board_articles(s, field, k->find_text, cursor, JOB_KTBBS_FIND);
}

void ktbbs_reader_answer(Session *s, KtbbsQuestion question, const char *line) {
    KtbbsUi *k = ktbbs_state(s);
    uint32_t id = 0;
    switch (question) {
    case KT_LIST_START:
    case KT_READ_START:
        if (*line && !ktbbs_id(line, &id)) {
            return;
        }
        k->question = KT_READY;
        k->reverse = !id;
        k->find_active = 0;
        k->title_mode = question == KT_READ_START;
        browse(s, k->title_mode ? BROWSE_KTBBS_TITLE : BROWSE_FLAT_LIST, id, k->reverse);
        break;
    case KT_READ_ID:
    case KT_REPLY_ID:
        if (!ktbbs_id(line, &id)) {
            return;
        }
        k->question = KT_READY;
        k->selected_title = k->title_mode = 0;
        k->reverse = 0;
        if (question == KT_READ_ID) {
            mmm_ui_read_article(s, id);
        } else {
            mmm_ui_prepare_post(s, id);
        }
        break;
    case KT_SEARCH_KIND:
        if (strcmp(line, "1") && strcmp(line, "2")) {
            return;
        }
        k->find_author = *line == '1';
        k->question = KT_SEARCH_TEXT;
        break;
    case KT_SEARCH_TEXT:
        if (!*line || !mmm_ui_text_valid(line, k->find_author ? 32 : 80)) {
            return;
        }
        strcpy(k->find_text, line);
        k->find_active = 1;
        k->question = KT_READY;
        find_page(s, 0);
        break;
    default:
        break;
    }
}

void ktbbs_continue_index(Session *s) {
    const KtbbsUi *k = ktbbs_view(s);
    uint32_t next = k->shared.next;
    if (!next) {
        session_display_menu_or_notice(s, DISPLAY_KT_ARTICLE_END, NULL);
    } else if (k->find_active) {
        find_page(s, next);
    } else {
        browse(s, BROWSE_FLAT_LIST, next, k->reverse);
    }
}

void ktbbs_render_articles(Session *s, const ArticlePage *page, int title_only) {
    KtbbsUi *k = ktbbs_state(s);
    MmmUi *m = &k->shared;
    int preview = title_only && page->count;
    m->next = page->next;
    m->screen = preview ? OPEN_SCREEN : INDEX_SCREEN;
    k->selected_title = preview ? page->rows[0].id : 0;
    if (k->selected_title) {
        m->article = k->selected_title;
        m->note_parent = 0;
    }
    /* Keep the row map for the entire page even in single-title mode. */
    DisplayListRow rows[DISPLAY_LIST_MAX];
    mmm_map_article_page(m, page, rows);
    size_t displayed = preview ? 1 : page->count;
    if (!session_display_emit_list(s, DISPLAY_ARTICLE_ROWS,
                                   (DisplayListView){.titles_only = title_only, .next = page->next},
                                   rows, displayed)) {
        session_display_unavailable(s);
    }
}

int ktbbs_catalog_result(Session *s, MmmJob job, const OperationPage *page) {
    if (job != JOB_KTBBS_FIND && job != JOB_KTBBS_STATUS) {
        return 0;
    }
    if (!page || page->kind != OPERATION_PAGE_ARTICLES) {
        return 1;
    }
    const ArticlePage *articles = &page->data.articles;
    if (job == JOB_KTBBS_FIND) {
        ktbbs_render_articles(s, articles, 0);
    } else {
        const DisplayMenuView view = {.row_count = articles->total};
        session_display_menu_or_notice(s, DISPLAY_KT_ARTICLE_COUNT, &view);
    }
    return 1;
}

int ktbbs_keys(const Session *s) {
    const KtbbsUi *k = ktbbs_view(s);
    return s->core.user && k->question == KT_READY && k->shared.input == INPUT_NONE &&
           k->shared.screen == OPEN_SCREEN;
}

/* N and P follow the current reading order. The ten-ID jumps are absolute. */
static void step_reader(Session *s, const KtbbsUi *k, unsigned char key) {
    uint32_t id = k->shared.article;
    if (!id) {
        return;
    }
    int reverse = k->reverse;
    unsigned step = 1;
    if (key == 'P') {
        reverse = !reverse;
    } else if (key == '+' || key == '-') {
        reverse = key == '-';
        step = 10;
    }
    if (reverse && id <= step) {
        session_display_menu_or_notice(s, DISPLAY_KT_FIRST_ARTICLE, NULL);
        return;
    }
    browse(s, k->title_mode ? BROWSE_KTBBS_TITLE : BROWSE_FLAT_BODY,
           reverse ? id - step : id + step, reverse);
}

void ktbbs_key(Session *s, unsigned char ch) {
    KtbbsUi *k = ktbbs_state(s);
    MmmUi *m = &k->shared;
    unsigned char key = command_ascii_upper(ch);
    int back = key == '0' || key == 4;
    int advance = key == ' ' || key == '\r' || key == '\n';

    /* While paging, the same keys act on the body, never on the article list. */
    if (k->page.body) {
        if (back) {
            mmm_clear_article_page(s);
        } else if (advance) {
            mmm_next_article_page(s);
        }
    } else if (back) {
        k->selected_title = 0;
        m->screen = BOARD_SCREEN;
        ktbbs_menu(s, 1);
    } else if (key == '?' || key == 'H') {
        ktbbs_help(s, "read");
    } else if (key == 'D' && !k->selected_title && m->note_parent) {
        mmm_ui_read_article(s, m->note_parent);
    } else if (key == 'R' && m->article) {
        mmm_ui_prepare_post(s, m->article);
    } else if (advance && k->selected_title) {
        k->selected_title = 0;
        mmm_ui_read_article(s, m->article);
    } else if (advance || key == 'N' || key == 'P' || key == '+' || key == '-') {
        step_reader(s, k, key);
    }
    mmm_prompt(s);
}
