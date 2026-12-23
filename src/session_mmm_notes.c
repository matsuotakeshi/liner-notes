/* MMM-family board selection and note commands. The adapter chooses the
 * dialect and checks active prompts first. The worker owns all access checks. */
#include "session_mmm_internal.h"
#include "date_filter.h"
#include "net_cock_core.h"
#include "wani_core.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>

int mmm_submit_board_page(Session *s, uint32_t parent, uint32_t cursor, int flat, MmmJob job) {
    OperationRequest *q = mmm_scoped_request(s, BOARD_NOTE_VIEW, 'B', parent, flat);
    if (!q) {
        return 0;
    }
    q->cursor = cursor;
    return mmm_submit(s, q, job);
}

void mmm_ui_boards(Session *s, uint32_t cursor) {
    MmmUi *m = mmm_state(s);
    MmmBoardListing listing = mmm_board_listing(s);
    if (mmm_submit_board_page(s, m->parent, cursor, listing.flat, JOB_BOARDS)) {
        m->screen = NOTES_SCREEN;
        m->row_count = m->next = 0;
        m->listed_groups = 0;
    }
}

void mmm_ui_board(Session *s, uint32_t id) {
    if (mmm_simple_operation(s, 'j', 0, id, JOB_BOARD)) {
        mmm_state(s)->board_target = id;
    }
}

void mmm_ui_board_menu(Session *s, uint32_t id) {
    if (!id) {
        /* A formatted zero used to be a name, never the current board. */
        mmm_ui_enter_board(s, "#0", OPEN_BOARD_MENU);
        return;
    }
    mmm_state(s)->action = OPEN_BOARD_MENU;
    mmm_ui_board(s, id);
}

/* Names, labels and titles have distinct input rules. Only copy a field
 * once the command has checked its own byte limit and syntax. */
static OperationRequest *titled_request(Session *s, char op, int action, uint32_t number, int scope,
                                        const char *title) {
    OperationRequest *q = mmm_scoped_request(s, op, action, number, scope);
    if (q) {
        strcpy(q->title, title);
    }
    return q;
}

OperationRequest *mmm_board_lookup_request(Session *s, const char *name,
                                           MmmBoardDirectory directory, uint32_t parent) {
    if (!*name || !mmm_ui_text_valid(name, BOARD_TITLE)) {
        mmm_bad_service_command(s);
        return NULL;
    }
    switch (directory) {
    case MMM_NET_DIRECTORY:
        return titled_request(s, BOARD_NET_COCK, NET_LOOKUP, 0, 0, name);
    case MMM_WANI_DIRECTORY:
        return titled_request(s, BOARD_WANI, WANI_RESOLVE, parent, 0, name);
    default:
        return NULL;
    }
}

void mmm_ui_enter_board(Session *s, const char *name, MmmBoardAction action) {
    MmmUi *m = mmm_state(s);
    m->action = action;
    uint32_t id;
    if (!*name) {
        mmm_ui_board(s, s->core.board);
        return;
    }
    if (mmm_board_number(name, &id)) {
        mmm_ui_board(s, id);
        return;
    }
    if (strlen(name) > BOARD_TITLE) {
        session_display_menu_or_notice(s, DISPLAY_DIALOG_INVALID_BOARD, NULL);
        return;
    }
    mmm_submit(s, titled_request(s, BOARD_NOTE_VIEW, 'N', 0, 0, name), JOB_NAMED);
}

void mmm_ui_prepare_post(Session *s, uint32_t parent) {
    if (mmm_simple_operation(s, 'e', 0, parent, JOB_PREPARE)) {
        mmm_state(s)->post_parent = parent;
    }
}

void mmm_reset_board_path(MmmUi *m) {
    m->parent = 0;
    m->depth = 0;
}

/* Reset the path even if the first page request cannot be submitted. */
void mmm_ui_root_boards(Session *s) {
    mmm_reset_board_path(mmm_state(s));
    mmm_ui_boards(s, 0);
}

int mmm_pop_board_parent(MmmUi *m) {
    if (!m->depth) {
        return 0;
    }
    m->parent = m->ancestors[--m->depth];
    return 1;
}

void mmm_ui_subboards(Session *s, uint32_t parent) {
    MmmUi *m = mmm_state(s);
    if (parent != m->parent && m->depth < sizeof(m->ancestors) / sizeof(m->ancestors[0])) {
        m->ancestors[m->depth++] = m->parent;
        m->parent = parent;
    }
    mmm_ui_boards(s, 0);
}

/* Both open and readnews resolve the board through the same authorized request. */
void mmm_open_board(Session *s, MmmOpen command) {
    static const MmmBoardAction actions[] = {OPEN_INDEX, OPEN_BASE, OPEN_NEW, OPEN_NEW_OR_INDEX};
    MmmUi *m = mmm_state(s);
    m->continuous = command.continuous;
    m->stream_paused = 0;
    m->stream_all = command.all;
    m->stream_is_board = command.continuous;
    if (command.mode == MMM_OPEN_ARTICLE) {
        m->target = command.article;
    }
    mmm_ui_enter_board(s, command.board, command.continuous ? OPEN_NEW : actions[command.mode]);
    if (!s->core.pending && m->input != INPUT_BOARD_PASSWORD) {
        m->continuous = m->stream_is_board = 0;
    }
}

int mmm_open_new_only(const MmmUi *m) {
    return m->action == OPEN_NEW || m->action == OPEN_NEW_OR_INDEX;
}

void mmm_ui_note_draft_command(Session *s, const char *arg) {
    if (!*arg) {
        mmm_simple_operation(s, 'd', 0, 0, JOB_NOTE_DRAFT_STATUS);
    } else if (!strcmp(arg, "resume")) {
        mmm_simple_operation(s, 'o', 0, 0, JOB_NOTE_DRAFT);
    } else if (!strcmp(arg, "drop confirm")) {
        mmm_simple_operation(s, 'd', 0, 0, JOB_NOTE_DRAFT_DROP);
    } else {
        mmm_bad_service_command(s);
    }
}

void mmm_withdraw_confirmed(Session *s, uint32_t id) {
    OperationRequest *q = mmm_scoped_request(s, 'Z', EXTRA_WITHDRAW, id, 0);
    if (q) {
        q->cursor = 1;
        mmm_submit(s, q, JOB_NOTE_CHANGE);
    }
}

static void note_change(Session *s, const char *arg, int withdraw) {
    uint32_t id;
    const char *value = mmm_number_tail(arg, MMM_FIELD_NUMBER, &id);
    if (!value || !*value || !mmm_ui_text_valid(value, BOARD_TITLE) ||
        (withdraw && strcmp(value, "confirm"))) {
        mmm_bad_service_command(s);
        return;
    }
    if (withdraw) {
        mmm_withdraw_confirmed(s, id);
        return;
    }
    mmm_submit(s, titled_request(s, 'Z', EXTRA_RETITLE, id, 0, value), JOB_NOTE_CHANGE);
}

int mmm_save_scanlist(Session *s, char *arg, MmmJob job) {
    OperationRequest *q = mmm_request(s, BOARD_NOTE_VIEW);
    if (!q) {
        return 1;
    }
    int valid = 0;
    if (job == JOB_SCANLIST_SAVE) {
        q->action = 'W';
        valid = mmm_scanlist_update(arg, &q->mmm_scanlist);
    } else if (job == JOB_BIG_MODEL_LIST_SAVE) {
        q->action = 'w';
        valid = !strcasecmp(arg, "reset") || (*arg && mmm_scanlist_parse(arg, &q->mmm_scanlist));
    }
    if (!valid) {
        free(q);
        return 0;
    }
    mmm_submit(s, q, job);
    return 1;
}

static void scanlist_command(Session *s, char *arg) {
    if (!*arg) {
        mmm_simple_operation(s, BOARD_NOTE_VIEW, 'D', 0, JOB_SCANLIST);
    } else if (!mmm_save_scanlist(s, arg, JOB_SCANLIST_SAVE)) {
        mmm_bad_service_command(s);
    }
}

static void boardlabel_command(Session *s, const char *arg) {
    if (!s->core.admin) {
        session_display_menu_or_notice(s, DISPLAY_DIALOG_ADMIN_REQUIRED, NULL);
        return;
    }
    uint32_t id;
    const char *label = mmm_number_tail(arg, MMM_FIELD_BOARD, &id);
    if (!label || strlen(label) > MMM_LABEL_MAX) {
        mmm_bad_service_command(s);
        return;
    }
    mmm_submit(s, titled_request(s, BOARD_NOTE_VIEW, 'L', id, *label != 0, label), JOB_LABEL);
}

static void begin_new_scan(Session *s, const char *arg) {
    if (*arg && strcmp(arg, "-n")) {
        mmm_bad_service_command(s);
        return;
    }
    mmm_start_new_scan(s, *arg != 0);
}

void mmm_sequencer_command(Session *s, const char *arg) {
    /* Exact MASH -? already displayed its own help before trimming. */
    if (!strcmp(arg, "-?")) {
        mmm_command_usage(s, MMM_SEQUENCER);
        return;
    }
    MmmUi *m = mmm_state(s);
    if (!*arg) {
        mmm_simple_operation(s, BOARD_NOTE_VIEW, 'C', 0, JOB_SEQUENCE);
        return;
    }
    uint64_t stamp = 0;
    if (strcmp(arg, "reset") && !date_filter(arg, &stamp)) {
        mmm_bad_service_command(s);
        return;
    }
    m->session_since = stamp;
    m->sequence_override = 1;
    const DisplayMenuView view = {.reading = {.sequence_at = stamp, .session_sequence = 1}};
    session_display_menu_or_notice(s, DISPLAY_SCAN_SEQUENCE_NOTICE, &view);
}

int mmm_notes_command(Session *s, MmmInput input) {
    MmmUi *m = mmm_state(s);
    switch (input.command) {
    case MMM_NOTES:
        mmm_ui_root_boards(s);
        break;
    case MMM_GO:
        if (*input.argument) {
            mmm_ui_enter_board(s, input.argument, OPEN_BOARD_MENU);
        } else {
            mmm_shared_help(s, "go");
        }
        break;
    case MMM_OPEN: {
        MmmOpen board;
        m->topics = 0;
        if (mmm_open_parse(input.argument, &board)) {
            mmm_open_board(s, board);
        } else {
            mmm_bad_service_command(s);
        }
        break;
    }
    case MMM_POST:
        mmm_ui_enter_board(s, input.argument, OPEN_POST);
        break;
    case MMM_DRAFT:
        mmm_ui_note_draft_command(s, input.argument);
        break;
    case MMM_RETITLE:
    case MMM_WITHDRAW:
        note_change(s, input.argument, input.command == MMM_WITHDRAW);
        break;
    case MMM_SCANLIST:
        scanlist_command(s, input.argument);
        break;
    case MMM_BOARDLABEL:
        boardlabel_command(s, input.argument);
        break;
    case MMM_NEW:
        begin_new_scan(s, input.argument);
        break;
    case MMM_SEQUENCER:
        mmm_sequencer_command(s, input.argument);
        break;
    default:
        return 0;
    }
    return 1;
}
