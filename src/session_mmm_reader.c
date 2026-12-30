/* MMM and MASH reader input and shared note browse requests. The selected
 * adapter owns key dispatch. The worker owns access checks and read receipts. */
#include "session_mmm_internal.h"
#include <stdio.h>
#include <string.h>

void mmm_index_page(Session *s, uint32_t cursor) {
    if (mmm_simple_operation(s, 'O', 0, cursor, JOB_INDEX)) {
        mmm_state(s)->page_start = cursor;
    }
}

int mmm_find_board_articles(Session *s, MmmFindField field, const char *term, uint32_t cursor,
                            MmmJob job) {
    if (!term || !*term || (field != MMM_FIND_TEXT && field != MMM_FIND_AUTHOR)) {
        return 0;
    }
    const char *author = field == MMM_FIND_AUTHOR ? term : "*";
    const char *query = field == MMM_FIND_TEXT ? term : "*";
    OperationRequest *q;
    if (strlen(author) >= sizeof(q->username) || strlen(query) >= sizeof(q->title)) {
        return 0;
    }
    q = mmm_request(s, 'Z');
    if (!q) {
        return 0;
    }
    q->action = EXTRA_FIND;
    q->scope = ARTICLE_HERE;
    q->cursor = cursor;
    strcpy(q->username, author);
    strcpy(q->title, query);
    return mmm_submit(s, q, job);
}

/* A missing thread root still requires the selected board. Only the separate
 * global read operation may follow an ID to an unrelated board. */
static OperationRequest *scoped_article_request(Session *s, uint32_t root) {
    enum { READ_SELECTED_BOARD = 1, READ_SELECTED_THREAD = 2 };
    OperationRequest *q = mmm_request(s, 'Z');
    if (q) {
        q->action = EXTRA_DIRECT;
        q->scope = root ? READ_SELECTED_THREAD : READ_SELECTED_BOARD;
        q->cursor = root;
    }
    return q;
}

int mmm_read_board_article(Session *s, uint32_t id, uint32_t root, MmmJob job) {
    OperationRequest *q = scoped_article_request(s, root);
    if (!q) {
        return 0;
    }
    q->number = id;
    return mmm_submit(s, q, job);
}

OperationRequest *mmm_scan_article_request(Session *s, uint32_t board) {
    OperationRequest *q = scoped_article_request(s, 0);
    if (q) {
        q->role_board = s->core.board;
        q->board = board;
    }
    return q;
}

int mmm_read_global_article(Session *s, uint32_t id, MmmJob job) {
    return mmm_simple_operation(s, 'Z', EXTRA_DIRECT, id, job);
}

OperationRequest *mmm_browse_request(Session *s, MmmBrowse purpose, MmmBrowseRange range) {
    OperationRequest *q =
        mmm_scoped_request(s, BOARD_NOTE_VIEW, mmm_flat_browse(purpose) ? 'F' : 0, range.root, 0);
    if (q) {
        q->cursor = range.start;
        q->descending = range.descending;
        q->notes_unread = range.unread;
    }
    return q;
}

void mmm_continue_browse(Session *s, uint32_t cursor) {
    const MmmUi *m = mmm_view(s);
    const MmmBrowseRange range = {
        .root = m->browse_root,
        .start = cursor,
        .descending = m->descending,
        .unread = m->unread,
    };
    OperationRequest *q = mmm_browse_request(s, m->browse, range);
    if (!q) {
        return;
    }
    if (m->search_responses || m->search_next) {
        strcpy(q->title, m->search);
    }
    mmm_submit(s, q, JOB_BROWSE);
}

void mmm_ui_browse(Session *s, MmmBrowse purpose, MmmBrowseRange range) {
    MmmUi *m = mmm_state(s);
    m->browse = purpose;
    m->browse_root = range.root;
    m->descending = range.descending;
    m->unread = range.unread;
    m->number_seen = 0;
    mmm_continue_browse(s, range.start);
}

/* Explicit note jumps clear the unread filter. Reaching the end of a
 * thread during unread traversal carries it to the next base instead. */
void mmm_next_note(Session *s, int unread) {
    uint32_t next = mmm_view(s)->root + 1;
    mmm_ui_browse(s, BROWSE_READ, (MmmBrowseRange){.start = next, .unread = unread != 0});
}

static void read_search(Session *s, uint32_t start) {
    MmmUi *m = mmm_state(s);
    /* Zero starts at the newest index entry, but zero in search_next means stopped. */
    m->search_next = start ? start : UINT32_MAX;
    mmm_ui_browse(s, BROWSE_READ,
                  (MmmBrowseRange){
                      .root = m->search_responses ? m->root : 0, .start = start, .descending = 1});
}

void mmm_reader_search(Session *s, const char *text) {
    MmmUi *m = mmm_state(s);
    m->input = INPUT_NONE;
    if (!*text || strlen(text) >= sizeof(m->search)) {
        return;
    }
    strcpy(m->search, text);
    if (m->screen == INDEX_SCREEN) {
        read_search(s, 0);
    } else if (m->article > 1) {
        read_search(s, m->article - 1);
    } else {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_EARLIER_EMPTY, NULL);
    }
}

void mmm_reader_number(Session *s, const char *text) {
    MmmUi *m = mmm_state(s);
    MmmPrompt input = m->input;
    m->input = INPUT_NONE;
    char joined[16];
    if (input == INPUT_RESPONSE) {
        if (strlen(text) > 9) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_INVALID_NUMBER, NULL);
            return;
        }
        snprintf(joined, sizeof(joined), "%u%s", m->first_digit, text);
        text = joined;
    }
    if (!mmm_number(text, &m->target)) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_INVALID_NUMBER, NULL);
        return;
    }
    mmm_stop_search(m);
    if (input == INPUT_NOTE) {
        mmm_ui_browse(s, BROWSE_EXACT, (MmmBrowseRange){.start = m->target});
    } else {
        mmm_ui_browse(s, BROWSE_RESPONSE, (MmmBrowseRange){.root = m->root});
    }
}

static void index_key(Session *s, MmmReadKey input) {
    MmmUi *m = mmm_state(s);
    MmmReadAction action = input.action;
    if (action == MMM_READ_POST) {
        mmm_ui_prepare_post(s, 0);
    } else if (action == MMM_READ_BASE || action == MMM_READ_REFRESH) {
        mmm_index_page(s, action == MMM_READ_BASE ? 0 : m->page_start);
    } else if (action == MMM_READ_UNREAD || action == MMM_READ_UNREAD_ALL) {
        mmm_ui_browse(s, BROWSE_READ, (MmmBrowseRange){.unread = 1});
    } else if (action == MMM_READ_NUMBER && input.digit <= m->row_count) {
        mmm_ui_read_article(s, m->rows[input.digit - 1]);
    } else if (action == MMM_READ_NEXT && m->next) {
        mmm_index_page(s, m->next);
    } else if (action == MMM_READ_PREVIOUS) {
        uint32_t start = m->page_start > 1 ? m->page_start - 1 : 1;
        mmm_ui_browse(s, BROWSE_INDEX, (MmmBrowseRange){.start = start, .descending = 1});
    } else if (action == MMM_READ_LAST) {
        mmm_ui_browse(s, BROWSE_INDEX, (MmmBrowseRange){.descending = 1});
    }
}

static void article_key(Session *s, MmmReadKey input) {
    MmmUi *m = mmm_state(s);
    MmmReadAction action = input.action;
    if (action == MMM_READ_PARENT && mmm_is_mash(s)) {
        if (m->note_parent) {
            mmm_ui_read_article(s, m->note_parent);
        } else {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_BASE_NOTE, NULL);
        }
    } else if (action == MMM_READ_POST) {
        uint32_t parent = mmm_is_mash(s) ? m->article : m->root;
        mmm_ui_prepare_post(s, parent);
    } else if (action == MMM_READ_SAVE && m->article) {
        mmm_read_global_article(s, m->article, JOB_PFILE_APPEND);
    } else if (action == MMM_READ_INDEX) {
        mmm_index_page(s, m->page_start);
    } else if (action == MMM_READ_BASE || action == MMM_READ_REFRESH) {
        mmm_ui_read_article(s, action == MMM_READ_BASE ? m->root : m->article);
    } else if (action == MMM_READ_UNREAD || action == MMM_READ_UNREAD_ALL) {
        uint32_t root = action == MMM_READ_UNREAD_ALL ? 0 : m->root;
        mmm_ui_browse(s, BROWSE_READ,
                      (MmmBrowseRange){.root = root, .start = m->article + 1, .unread = 1});
    } else if (action == MMM_READ_NEXT_NOTE) {
        mmm_next_note(s, 0);
    } else if (action == MMM_READ_LAST) {
        mmm_ui_browse(s, BROWSE_READ, (MmmBrowseRange){.root = m->root, .descending = 1});
    } else if (action == MMM_READ_TITLES || action == MMM_READ_NEXT) {
        MmmBrowse purpose = action == MMM_READ_TITLES ? BROWSE_TITLES : BROWSE_READ;
        mmm_ui_browse(s, purpose, (MmmBrowseRange){.root = m->root, .start = m->article + 1});
    } else if (action == MMM_READ_PREVIOUS && m->article != m->root) {
        mmm_ui_browse(s, BROWSE_READ,
                      (MmmBrowseRange){.root = m->root, .start = m->article - 1, .descending = 1});
    } else if ((action == MMM_READ_PREVIOUS_NOTE || action == MMM_READ_PREVIOUS) && m->root > 1) {
        mmm_ui_browse(s, BROWSE_READ, (MmmBrowseRange){.start = m->root - 1, .descending = 1});
    } else if (action == MMM_READ_NUMBER) {
        m->first_digit = input.digit;
        m->input = INPUT_RESPONSE;
        session_impl_queue_text(s, "\r\n");
    }
}

/** Non-search input ends the current search, even when the key is unrecognized. */
static void reader_key(Session *s, MmmReadKey input, int index) {
    MmmUi *m = mmm_state(s);
    MmmReadAction action = input.action;
    mmm_stop_search(m);
    if (action == MMM_READ_QUIT) {
        m->screen = m->topics ? MAIN_SCREEN : BOARD_SCREEN;
        m->topics = 0;
        mmm_menu(s, 1);
    } else if (action == MMM_READ_HELP) {
        mmm_shared_help(s, "");
    } else if (action == MMM_READ_NOTE) {
        m->input = INPUT_NOTE;
    } else if (index) {
        index_key(s, input);
    } else {
        article_key(s, input);
    }
}

void mmm_reader_key(Session *s, unsigned char ch) {
    MmmUi *m = mmm_state(s);
    int index = m->screen == INDEX_SCREEN;
    MmmReadKey input = mmm_read_key(ch, index);
    if (input.action == MMM_READ_FIND || input.action == MMM_READ_FIND_RESPONSE) {
        m->search_responses = input.action == MMM_READ_FIND_RESPONSE;
        m->input = INPUT_FIND;
    } else if (input.action == MMM_READ_REPEAT || input.action == MMM_READ_REPEAT_RESPONSE) {
        if (m->search_next && m->search_responses == (input.action == MMM_READ_REPEAT_RESPONSE)) {
            read_search(s, m->search_next);
        } else {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_TITLE_END, NULL);
        }
    } else {
        reader_key(s, input, index);
    }
}
