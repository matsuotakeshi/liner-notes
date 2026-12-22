#include "session_mmm_internal.h"
#include "session_big_model.h"
#include "session_wani_bbs.h"
#include "session_net_cock.h"
#include "session_vs.h"
#include "session_wwiv.h"
#include "session_erika_k.h"
#include "menu.h"
#include "mmm_input.h"
#include "zmodem_host.h"
#include "form_flow_core.h"
#include "registration_policy.h"
#include "member_fields.h"
#include "vault_commands.h"
#include "chat.h"
#include "batch_protocol.h"
#include "date_filter.h"
#include <openssl/crypto.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

MmmUi *mmm_state(Session *s) {
    return s->ui_binding.state;
}
const MmmUi *mmm_view(const Session *s) {
    return s->ui_binding.state;
}
const char *mmm_local(const Session *s, const char *en, const char *ja) {
    return mmm_view(s)->language == LANGUAGE_JA ? ja : en;
}
int mmm_is_mash(const Session *s) {
    return s->ui_binding.active == session_ui_mash();
}

/* These callbacks belong to the same UI state. Resolve them together, but
 * never cache a selection across a command that could switch the active UI. */
typedef struct {
    const SessionUiAdapter *adapter;
    int (*ready)(const Session *);
    int (*prompt)(Session *);
    void (*menu)(Session *, int);
    void (*line)(Session *, char *);
    /* Optional contributions to the transport snapshot, independent of ready. */
    int (*secret)(const Session *);
    int (*automatic)(const Session *);
    int (*hold_input)(const Session *);
    /* Optional lifecycle hooks. Each dialect owns its private cursor state. */
    void (*enter_member)(Session *);
    void (*refresh)(Session *);
    void (*stop_scan)(Session *);
    void (*tick)(Session *);
} MmmProfileOps;

static const MmmProfileOps *profile_ops(const Session *s);

void mmm_prompt(Session *s) {
    const MmmUi *m = mmm_view(s);
    if (s->core.pending || s->core.closing || !s->core.active || s->connection.door ||
        s->connection.zmodem || s->connection.zmodem_start || m->conference_automatic ||
        (m->continuous && m->screen == NEW_SCREEN))
        return;
    if (m->application.step && m->input != INPUT_PASSWORD) {
        const char *field = application_form_field(&m->application);
        if (!field)
            session_display_menu_or_notice(s, DISPLAY_REGISTER_REVIEW, NULL);
        else {
            const DisplayListRow row = {.title = field};
            session_display_menu_or_notice(s, DISPLAY_REGISTER_FIELD,
                                           &(DisplayMenuView){.row = &row});
        }
        return;
    }
    const MmmProfileOps *ops = profile_ops(s);
    if (ops && ops->prompt(s)) {
        return;
    }
    static const DisplayScreen inputs[] = {[INPUT_LOGIN] = DISPLAY_SHARED_ID,
                                           [INPUT_PASSWORD] = DISPLAY_AUTH_PASSWORD_PROMPT,
                                           [INPUT_BOARD_PASSWORD] = DISPLAY_SHARED_BOARD_PASSWORD,
                                           [INPUT_TITLE] = DISPLAY_SHARED_TITLE,
                                           [INPUT_BODY] = DISPLAY_SHARED_BODY,
                                           [INPUT_EDITOR] = DISPLAY_SHARED_EDITOR,
                                           [INPUT_NOTE] = DISPLAY_SHARED_NOTE,
                                           [INPUT_FIND] = DISPLAY_SHARED_FIND,
                                           [INPUT_FILE_PASSWORD] = DISPLAY_SHARED_FILE_PASSWORD};
    if (m->input == INPUT_RESPONSE) {
        const DisplayListRow row = {.number = m->first_digit};
        session_display_menu_or_notice(s, DISPLAY_SHARED_RESPONSE, &(DisplayMenuView){.row = &row});
        return;
    }
    if (m->input != INPUT_NONE) {
        if ((unsigned)m->input < sizeof(inputs) / sizeof(*inputs))
            session_display_menu_or_notice(s, inputs[m->input], NULL);
        return;
    }
    if (!s->core.user) {
        session_display_menu_or_notice(s, DISPLAY_SHARED_LOGIN_PROMPT, NULL);
        return;
    }
    mmm_screen_prompt(s);
}

void mmm_menu(Session *s, int requested) {
    const MmmProfileOps *ops = profile_ops(s);
    if (ops) {
        ops->menu(s, requested);
        return;
    }
    if (!s->core.user) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_LOGIN_REQUIRED, NULL);
        return;
    }
    if (mmm_view(s)->screen == MAIN_SCREEN && mmm_custom_main(s))
        return;
    if (mmm_custom_submenu(s, mmm_view(s)->screen))
        return;
    if (mmm_original_profile(s) && mmm_framed_menu(s))
        return;
    if (mmm_view(s)->screen == MANAGE_SCREEN || mmm_view(s)->screen == TALK_SCREEN) {
        mmm_service_menu(s);
    } else {
        session_impl_queue_text(s, message_text(mmm_view(s)->language, MSG_MENU_UNAVAILABLE));
    }
}

static void help(Session *s, const char *topic) {
    (void)topic;
    mmm_menu(s, 1);
    if (s->core.user && mmm_original_profile(s)) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MMM_HELPNAV, NULL);
        return;
    }
    if (s->core.user && mmm_is_mash(s) && mmm_view(s)->screen == MAIN_SCREEN) {
        session_display_menu_or_notice(s, DISPLAY_DIALOG_MASH_MANUAL, NULL);
    }
    if (s->core.user && (mmm_view(s)->screen == MAIN_SCREEN || mmm_view(s)->screen == NOTES_SCREEN))
        session_display_menu_or_notice(s, DISPLAY_DIALOG_SERVICE_COMMANDS, NULL);
    if (s->core.user)
        session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_HELP, NULL);
    if (s->core.admin || s->core.sigop)
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MANAGE_HELP, NULL);
}

OperationRequest *mmm_request(Session *s, char op) {
    OperationRequest *q = calloc(1, sizeof(*q));
    if (!q) {
        session_display_menu_or_notice(s, DISPLAY_DIALOG_REQUEST_UNAVAILABLE, NULL);
        return NULL;
    }
    q->op = op;
    q->board = s->core.board;
    return q;
}

int mmm_submit(Session *s, OperationRequest *q, MmmJob job) {
    if (!q)
        return 0;
    const int password_change = q->op == 'k' && (wani_active(s) || net_cock_active(s));
    SessionOperationStatus result = session_submit(s, q);
    OPENSSL_cleanse(q, sizeof(*q));
    free(q);
    if (result == SESSION_OPERATION_ACCEPTED) {
        mmm_state(s)->job = job;
        return 1;
    }
    if (password_change)
        session_display_menu_or_notice(s,
                                       result == SESSION_OPERATION_THROTTLED
                                           ? DISPLAY_AUTH_PASSWORD_RETRY
                                           : DISPLAY_AUTH_PASSWORD_CHANGE_FAILED,
                                       NULL);
    else if (result == SESSION_OPERATION_THROTTLED)
        session_display_menu_or_notice(s, DISPLAY_DIALOG_TRY_AGAIN, NULL);
    else
        session_display_menu_or_notice(s, DISPLAY_DIALOG_REQUEST_UNAVAILABLE, NULL);
    return 0;
}

int mmm_submit_board_page(Session *s, uint32_t parent, uint32_t cursor, int flat, MmmJob job) {
    OperationRequest *q = mmm_request(s, BOARD_NOTE_VIEW);
    if (!q) {
        return 0;
    }
    q->action = 'B';
    q->number = parent;
    q->cursor = cursor;
    q->scope = flat;
    return mmm_submit(s, q, job);
}

void mmm_ui_boards(Session *s, uint32_t cursor) {
    MmmUi *m = mmm_state(s);
    int flat = (ktbbs_active(s) || wwiv_active(s) || (erika_active(s) && erika_view(s)->map)) &&
               !m->parent;
    if (mmm_submit_board_page(s, m->parent, cursor, flat, JOB_BOARDS)) {
        m->screen = NOTES_SCREEN;
        m->row_count = m->next = 0;
        m->listed_groups = 0;
    }
}

void mmm_index_page(Session *s, uint32_t cursor) {
    if (mmm_simple_operation(s, 'O', 0, cursor, JOB_INDEX)) {
        mmm_state(s)->page_start = cursor;
    }
}

void mmm_ui_board(Session *s, uint32_t id) {
    if (mmm_simple_operation(s, 'j', 0, id, JOB_BOARD)) {
        mmm_state(s)->board_target = id;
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
    if (mmm_number(*name == '#' ? name + 1 : name, &id)) {
        mmm_ui_board(s, id);
        return;
    }
    if (strlen(name) > 80) {
        session_display_menu_or_notice(s, DISPLAY_DIALOG_INVALID_BOARD, NULL);
        return;
    }
    OperationRequest *q = mmm_request(s, BOARD_NOTE_VIEW);
    if (!q)
        return;
    q->action = 'N';
    strcpy(q->title, name);
    mmm_submit(s, q, JOB_NAMED);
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

void mmm_ui_read_article(Session *s, uint32_t id) {
    if (ktbbs_active(s)) {
        mmm_read_board_article(s, id, 0, JOB_READ);
    } else {
        mmm_simple_operation(s, 'R', 0, id, JOB_READ);
    }
}

void mmm_continue_browse(Session *s, uint32_t cursor) {
    const MmmUi *m = mmm_view(s);
    OperationRequest *q = mmm_request(s, BOARD_NOTE_VIEW);
    if (!q) {
        return;
    }
    q->number = m->browse_root;
    q->cursor = cursor;
    q->descending = m->descending;
    q->notes_unread = m->unread;
    if (m->browse >= BROWSE_FLAT_LIST) {
        q->action = 'F';
    }
    if (m->search_responses || m->search_next) {
        strcpy(q->title, m->search);
    }
    mmm_submit(s, q, JOB_BROWSE);
}

void mmm_ui_browse(Session *s, MmmBrowse purpose, uint32_t root, uint32_t start, int down,
                   int unread) {
    MmmUi *m = mmm_state(s);
    m->browse = purpose;
    m->browse_root = root;
    m->descending = down;
    m->unread = unread;
    m->number_seen = 0;
    mmm_continue_browse(s, start);
}

static void read_search(Session *s, int response, uint32_t start) {
    MmmUi *m = mmm_state(s);
    m->search_responses = response;
    m->search_next = start ? start : UINT32_MAX;
    mmm_ui_browse(s, BROWSE_READ, response ? m->root : 0, start, 1, 0);
}

void mmm_ui_prepare_post(Session *s, uint32_t parent) {
    if (mmm_simple_operation(s, 'e', 0, parent, JOB_PREPARE)) {
        mmm_state(s)->post_parent = parent;
    }
}

_Static_assert((int)MMM_PFILE_MAX == (int)ZHOST_PERSONAL_MAX, "Personal file limits differ");

/* Zero denotes text. The offset keeps an empty binary file available for -get. */
static size_t personal_size(const MmmUi *m) {
    return m->binary_size_plus_one ? m->binary_size_plus_one - 1 : strlen(m->pfile);
}

/* Only a completed replacement changes the transfer format. */
static int replace_personal_file(MmmUi *m, const char *data, size_t size, int binary) {
    if (!mmm_pfile_replace(m, data, size)) {
        return 0;
    }
    m->binary_size_plus_one = binary ? size + 1 : 0;
    return 1;
}

static const char *personal_source(const Session *s, size_t *size) {
    const MmmUi *m = mmm_view(s);
    if (!m->binary_size_plus_one) {
        return NULL;
    }
    *size = personal_size(m);
    return m->pfile;
}

static int personal_receive(Session *s, const char *text, size_t size) {
    int binary = s->connection.zmodem_receive == ZHOST_RECEIVE_BINARY;
    if (!text || size > MMM_PFILE_MAX || (!binary && memchr(text, 0, size))) {
        return 0;
    }
    return replace_personal_file(mmm_state(s), text, size, binary);
}

int mmm_pfile_require_text(Session *s) {
    if (mmm_view(s)->binary_size_plus_one) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_BINARY, NULL);
        return 0;
    }
    return 1;
}

void mmm_pfile_append(Session *s, const char *text, size_t size) {
    if (!mmm_pfile_require_text(s)) {
        return;
    }
    MmmUi *m = mmm_state(s);
    size_t used = personal_size(m);
    if (size > MMM_PFILE_MAX - used) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_FULL, NULL);
        return;
    }
    memcpy(m->pfile + used, text, size);
    m->pfile[used + size] = 0;
    session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_SAVED, NULL);
}

static void personal_usage(Session *s, const MmmUi *m) {
    const DisplayListRow row = {.size = (uint32_t)personal_size(m)};
    const DisplayMenuView usage = {.row = &row, .list = {.size_limit = MMM_PFILE_MAX}};
    session_display_menu_or_notice(s, DISPLAY_PERSONAL_FILE_USAGE, &usage);
    session_display_menu_or_notice(s,
                                   m->binary_size_plus_one ? DISPLAY_GUIDE_PERSONAL_BINARY
                                                           : DISPLAY_GUIDE_PERSONAL_COMMANDS,
                                   NULL);
}

static void personal_file(Session *s, const char *arg) {
    MmmUi *m = mmm_state(s);
    if (!*arg) {
        personal_usage(s, m);
    } else if (!strcmp(arg, "-b") || !strncmp(arg, "-b ", 3)) {
        mmm_pfile_receive(s, arg[2] ? arg + 3 : "");
    } else if (!strcmp(arg, "-bin") || !strcmp(arg, "-get")) {
        int sending = !strcmp(arg, "-get");
        if (s->connection.transfer_protocol || (sending && !m->binary_size_plus_one)) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_BINARY_USAGE, NULL);
            return;
        }
        mmm_ui_transfer(s, sending ? ZHOST_SEND_BINARY : ZHOST_RECEIVE_BINARY, 0, "");
    } else if (!strcmp(arg, "-d confirm")) {
        replace_personal_file(m, NULL, 0, 0);
        session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_CLEARED, NULL);
    } else if (!mmm_pfile_require_text(s)) {
        return;
    } else if (!strcmp(arg, "-t")) {
        session_impl_queue_text(s, m->pfile);
    } else if (!strcmp(arg, "-e")) {
        mmm_pfile_edit(m);
    } else {
        mmm_bad_service_command(s);
    }
}

static void signature_command(Session *s, const char *arg) {
    if (!*arg || !strcmp(arg, "-t") || !strcmp(arg, "-e")) {
        mmm_simple_operation(s, BOARD_NOTE_VIEW, 'g', 0,
                             !strcmp(arg, "-e") ? JOB_SIGNATURE_EDIT : JOB_SIGNATURE);
        return;
    }
    int mode = !strcmp(arg, "-a")           ? 'a'
               : !strcmp(arg, "-n")         ? 'n'
               : !strcmp(arg, "-d confirm") ? 'g'
                                            : 0;
    if (!mode) {
        mmm_bad_service_command(s);
        return;
    }
    OperationRequest *q = mmm_request(s, BOARD_NOTE_VIEW);
    if (q) {
        q->action = 'G';
        q->scope = mode;
        mmm_submit(s, q, JOB_SIGNATURE);
    }
}

static void send_password(Session *s, const char *text) {
    MmmUi *m = mmm_state(s);
    char op = m->input == INPUT_BOARD_PASSWORD ? '(' : m->auth_op;
    m->input = INPUT_NONE;
    if (!strcmp(text, "/CANCEL")) {
        application_form_clear(&m->application);
        return;
    }
    size_t n = strlen(text);
    if (n < 8 || n > 128) {
        session_display_menu_or_notice(s, DISPLAY_DIALOG_PASSWORD_LENGTH, NULL);
        return;
    }
    OperationRequest *q = mmm_request(s, op);
    if (!q)
        return;
    strcpy(q->password, text);
    if (op == '(') {
        q->action = 'U';
        q->number = m->board_target;
        q->cursor = m->lock;
    } else {
        strcpy(q->username, m->login);
        if (op == 'g')
            strcpy(q->body, m->application.body);
        application_form_clear(&m->application);
    }
    mmm_submit(s, q, op == '(' ? JOB_UNLOCK : JOB_AUTH);
}

void mmm_ui_auth_start(Session *s, const char *name, AuthenticationMode mode) {
    MmmUi *m = mmm_state(s);
    if (!s->core.member_mode) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_SERVICE_DISABLED, NULL);
        return;
    }
    int automatic = mode == AUTH_REGISTER && members_auto_ids();
    if (mode == AUTH_REGISTER && members_registration_mode() == 2) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_REG_CLOSED, NULL);
        return;
    }
    if ((!*name && !automatic) || strlen(name) > 32 || strpbrk(name, " \t")) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_ACCOUNT_ID, NULL);
        return;
    }
    if (automatic)
        session_display_menu_or_notice(s, DISPLAY_GUIDE_REG_AUTO, NULL);
    strcpy(m->login, automatic ? "" : name);
    m->auth_op = mode == AUTH_REGISTER ? 'g' : 'a';
    if (mode == AUTH_REGISTER && members_detailed_form())
        application_form_begin(&m->application);
    else
        m->input = INPUT_PASSWORD;
}

static void application_value(Session *s, const char *line) {
    MmmUi *m = mmm_state(s);
    const char *key = application_form_field(&m->application);
    int id = key ? profile_field(key) : -1;
    ApplicationInput kind = !strcmp(line, "/CANCEL")                     ? APPLICATION_CANCEL
                            : (!strcmp(line, "y") || !strcmp(line, "Y")) ? APPLICATION_CONFIRM
                            : (!strcmp(line, "e") || !strcmp(line, "E")) ? APPLICATION_RESTART
                                                                         : APPLICATION_VALUE;
    ApplicationEffect result = application_form_input(
        &m->application, kind, line, id < 0 || profile_text_valid((unsigned)id, line));
    if (result == APPLICATION_PASSWORD)
        m->input = INPUT_PASSWORD;
    if (result == APPLICATION_REVIEW)
        session_impl_queue_text(s, m->application.body);
    if (result == APPLICATION_INVALID)
        session_display_menu_or_notice(s, DISPLAY_DIALOG_INVALID_APPLICATION_FIELD, NULL);
}

static void return_to_parent(Session *s) {
    MmmUi *m = mmm_state(s);
    m->row_count = 0;
    m->next = 0;
    if (m->screen == MASH_OTHERS_SCREEN)
        m->screen = MAIN_SCREEN;
    else if (m->screen == BOARD_SCREEN)
        mmm_ui_boards(s, 0);
    else if (mmm_pop_board_parent(m)) {
        mmm_ui_boards(s, 0);
    } else
        m->screen = MAIN_SCREEN;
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

void mmm_ui_choose_profile(Session *s, char *arg) {
    const SessionUiConfig *c = &s->ui_binding.config;
    if (!*arg) {
        if (mmm_original_profile(s))
            session_ui_list_choices_with(s, mmm_ui_choice_panel);
        else
            session_ui_list_choices(s, 1);
        return;
    }
    for (char *p = arg; *p; p++)
        if (*p >= 'A' && *p <= 'Z')
            *p = (char)(*p + 'a' - 'A');
    if (!strcmp(arg, "cancel"))
        return;
    int reset = !strcmp(arg, "reset");
    const char *name = reset ? c->adapters[c->default_index]->name : session_ui_choice_name(s, arg);
    SessionUiSelection result = session_ui_choose(s, name);
    if (result == SESSION_UI_SELECTED || result == SESSION_UI_UNCHANGED) {
        if (s->core.user && !session_ui_save_choice(s, reset ? "" : name))
            session_display_menu_or_notice(s, DISPLAY_GUIDE_UI_STORAGE, NULL);
    } else
        session_display_menu_or_notice(s, DISPLAY_GUIDE_UI_UNAVAILABLE, NULL);
}

/* Both open and readnews resolve the board through the same authorized request. */
static void open_board(Session *s, MmmOpen command) {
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
    if (!*arg)
        mmm_simple_operation(s, 'd', 0, 0, JOB_NOTE_DRAFT_STATUS);
    else if (!strcmp(arg, "resume"))
        mmm_simple_operation(s, 'o', 0, 0, JOB_NOTE_DRAFT);
    else if (!strcmp(arg, "drop confirm"))
        mmm_simple_operation(s, 'd', 0, 0, JOB_NOTE_DRAFT_DROP);
    else
        mmm_bad_service_command(s);
}

void mmm_withdraw_confirmed(Session *s, uint32_t id) {
    OperationRequest *q = mmm_request(s, 'Z');
    if (q) {
        q->action = EXTRA_WITHDRAW;
        q->number = id;
        q->cursor = 1;
        mmm_submit(s, q, JOB_NOTE_CHANGE);
    }
}

static void note_change(Session *s, const char *arg, int withdraw) {
    uint32_t id;
    const char *value = mmm_number_tail(arg, MMM_FIELD_NUMBER, &id);
    if (!value || !*value || !mmm_ui_text_valid(value, 80) ||
        (withdraw && strcmp(value, "confirm"))) {
        mmm_bad_service_command(s);
        return;
    }
    if (withdraw) {
        mmm_withdraw_confirmed(s, id);
        return;
    }
    OperationRequest *q = mmm_request(s, 'Z');
    if (q) {
        q->action = EXTRA_RETITLE;
        q->number = id;
        strcpy(q->title, value);
        mmm_submit(s, q, JOB_NOTE_CHANGE);
    }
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
    OperationRequest *q = mmm_request(s, BOARD_NOTE_VIEW);
    if (q) {
        q->action = 'L';
        q->number = id;
        q->scope = *label != 0;
        strcpy(q->title, label);
        mmm_submit(s, q, JOB_LABEL);
    }
}

static void open_mail(Session *s) {
    MmmUi *m = mmm_state(s);
    m->screen = MAIL_SCREEN;
    m->service_next = 0;
    mmm_menu(s, 1);
    mmm_mail_list(s, MAIL_LIST_INBOX, 0);
}

void mmm_ui_open_setup(Session *s) {
    mmm_state(s)->screen = TERM_SCREEN;
    mmm_menu(s, 1);
    mmm_simple_operation(s, BOARD_PREFERENCES, 0, BOARD_PREF_LOAD, JOB_PREF);
}

static void command(Session *s, char *text);

static void open_root_boards(Session *s) {
    MmmUi *m = mmm_state(s);
    m->parent = 0;
    m->depth = 0;
    mmm_ui_boards(s, 0);
}

static void number_menu(Session *s, uint32_t n) {
    MmmUi *m = mmm_state(s);
    if (!s->core.user) {
        return;
    }
    if (mmm_is_mash(s) && (m->screen == MAIN_SCREEN || m->screen == MASH_OTHERS_SCREEN)) {
        const char *entry = mash_menu_command(m->screen == MASH_OTHERS_SCREEN, n);
        if (entry) {
            char line[24];
            snprintf(line, sizeof(line), "%s", entry);
            command(s, line);
        } else if (n == 11 && m->screen == MAIN_SCREEN) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_MASH_SITE_MENU, NULL);
        } else {
            mmm_bad_service_command(s);
        }
        return;
    }
    if (m->screen == NOTES_SCREEN && n <= m->row_count) {
        m->action = OPEN_BOARD_MENU;
        mmm_ui_board(s, m->rows[n - 1]);
    } else if (m->screen == BOARD_SCREEN && n == 1) {
        mmm_index_page(s, 0);
    } else if (m->screen == BOARD_SCREEN && n == 2) {
        mmm_ui_prepare_post(s, 0);
    } else if (m->screen == BOARD_SCREEN && n == 3) {
        mmm_ui_subboards(s, s->core.board);
    } else {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MASH_NUMBER, NULL);
    }
}

static int mash_shortcut(Session *s, MashCommand shortcut) {
    MmmUi *m = mmm_state(s);
    switch (shortcut) {
    case MASH_BBS:
    case MASH_MAP:
        open_root_boards(s);
        break;
    case MASH_SETUP:
        mmm_ui_open_setup(s);
        break;
    case MASH_MY_PROFILE:
        mmm_profile(s, "");
        break;
    case MASH_WHO:
    case MASH_CHAT:
        if (board_feature_enabled("chat")) {
            mmm_chat_control(s, shortcut == MASH_WHO ? MMM_CHAT_ONLINE : MMM_CHAT_JOIN);
        } else {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_CHAT_DISABLED, NULL);
        }
        break;
    case MASH_OTHERS:
        m->screen = MASH_OTHERS_SCREEN;
        mmm_menu(s, 1);
        break;
    case MASH_BYE:
        mmm_off(s, 0);
        break;
    case MASH_VERSION:
        session_display_version(s);
        break;
    case MASH_MANUAL:
        session_display_menu_or_notice(s, DISPLAY_DIALOG_MASH_NAVIGATION, NULL);
        break;
    case MASH_COMMANDS:
        session_display_menu_or_notice(s, DISPLAY_MASH_COMMAND_LIST, NULL);
        break;
    default:
        return 0;
    }
    return 1;
}

static void mash_usage(Session *s, MashCommand cmd) {
    static const DisplayScreen usage[] = {
        [MASH_BBS] = DISPLAY_GUIDE_USAGE_MASH_BBS,
        [MASH_SETUP] = DISPLAY_GUIDE_USAGE_MASH_SETUP,
        [MASH_PROFILES] = DISPLAY_GUIDE_USAGE_MASH_PROFILES,
        [MASH_MY_PROFILE] = DISPLAY_GUIDE_USAGE_MASH_MY_PROFILE,
        [MASH_WHO] = DISPLAY_GUIDE_USAGE_MASH_WHO,
        [MASH_MAP] = DISPLAY_GUIDE_USAGE_MASH_MAP,
        [MASH_MANUAL] = DISPLAY_GUIDE_USAGE_MASH_MANUAL,
        [MASH_COMMANDS] = DISPLAY_GUIDE_USAGE_MASH_COMMANDS,
        [MASH_OTHERS] = DISPLAY_GUIDE_USAGE_MASH_OTHERS,
        [MASH_NEWS] = DISPLAY_GUIDE_USAGE_MASH_NEWS,
        [MASH_SEQUENCER] = DISPLAY_GUIDE_USAGE_MASH_SEQUENCER,
        [MASH_BYE] = DISPLAY_GUIDE_USAGE_MASH_BYE,
        [MASH_WIRE] = DISPLAY_GUIDE_USAGE_MASH_WIRE,
        [MASH_SYSOP] = DISPLAY_GUIDE_USAGE_MASH_SYSOP,
        [MASH_VERSION] = DISPLAY_GUIDE_USAGE_MASH_VERSION,
        [MASH_CHAT] = DISPLAY_GUIDE_USAGE_MASH_CHAT,
    };
    session_display_menu_or_notice(s, usage[cmd], NULL);
}

static void sequencer_command(Session *s, const char *arg);

static int mash_command(Session *s, const char *text) {
    MashInput input = mash_parse(text);
    if (input.command == MASH_UNKNOWN) {
        return 0;
    }
    const char *arg = input.argument;
    if (!strcmp(arg, "-?")) {
        mash_usage(s, input.command);
        return 1;
    }
    MmmUi *m = mmm_state(s);
    switch (input.command) {
    case MASH_PROFILES:
        if (*arg) {
            mmm_profile(s, arg);
        } else {
            m->screen = TERM_SCREEN;
            session_display_menu_or_notice(s, DISPLAY_GUIDE_MASH_PROFILE, NULL);
        }
        return 1;
    case MASH_NEWS: {
        MmmOpen news;
        if (mash_news_open(arg, &news)) {
            m->topics = 1;
            open_board(s, news);
            return 1;
        }
        break;
    }
    case MASH_SEQUENCER: {
        char sequence[MASH_SEQUENCE_BYTES + 1];
        if (mash_sequence_argument(arg, sequence)) {
            sequencer_command(s, sequence);
            return 1;
        }
        break;
    }
    case MASH_SYSOP:
        if (board_feature_enabled("chat")) {
            mmm_sysop_call(s, arg);
            return 1;
        }
        break;
    case MASH_WIRE: {
        uint32_t id;
        const char *message = mmm_number_tail(arg, MMM_FIELD_MASH_WIRE, &id);
        if (message && chat_text_valid(message) && board_feature_enabled("chat")) {
            mmm_telegram_send(s, mmm_telegram_select(s, id), message);
            return 1;
        }
        break;
    }
    default:
        if (!*arg) {
            return mash_shortcut(s, input.command);
        }
        break;
    }
    mmm_bad_service_command(s);
    return 1;
}

/* MASH shortcuts in chat and services take precedence over the shared grammar. */
static int active_service_line(Session *s, char *text) {
    MmmUi *m = mmm_state(s);
    if (mmm_is_mash(s)) {
        switch (m->screen) {
        case CHAT_SCREEN:
            if (!strcmp(text, "/w")) {
                mmm_chat_control(s, MMM_CHAT_ONLINE);
                return 1;
            }
            if ((*text == '!' || *text == '$') && mash_command(s, text)) {
                return 1;
            }
            break;
        case MAIN_SCREEN:
        case MASH_OTHERS_SCREEN:
        case NOTES_SCREEN:
        case BOARD_SCREEN:
            if (mash_command(s, text)) {
                return 1;
            }
            break;
        default:
            break;
        }
    }
    return m->screen != MASH_OTHERS_SCREEN && mmm_service_line(s, text);
}

static void command_usage(Session *s, MmmCommand cmd) {
    static const DisplayScreen usage[] = {
        [MMM_LOGIN] = DISPLAY_GUIDE_USAGE_MMM_LOGIN,
        [MMM_REGISTER] = DISPLAY_GUIDE_USAGE_MMM_REGISTER,
        [MMM_OFF] = DISPLAY_GUIDE_USAGE_MMM_OFF,
        [MMM_UI] = DISPLAY_GUIDE_USAGE_MMM_UI,
        [MMM_LOGOUT] = DISPLAY_GUIDE_USAGE_MMM_LOGOUT,
        [MMM_NOTES] = DISPLAY_GUIDE_USAGE_MMM_NOTES,
        [MMM_GO] = DISPLAY_GUIDE_USAGE_MMM_GO,
        [MMM_OPEN] = DISPLAY_GUIDE_USAGE_MMM_OPEN,
        [MMM_POST] = DISPLAY_GUIDE_USAGE_MMM_POST,
        [MMM_MAIL] = DISPLAY_GUIDE_USAGE_MMM_MAIL,
        [MMM_FILER] = DISPLAY_GUIDE_USAGE_MMM_FILER,
        [MMM_CHAT] = DISPLAY_GUIDE_USAGE_MMM_CHAT,
        [MMM_TERM] = DISPLAY_GUIDE_USAGE_MMM_TERM,
        [MMM_PROFILE] = DISPLAY_GUIDE_USAGE_MMM_PROFILE,
        [MMM_GAMES] = DISPLAY_GUIDE_USAGE_MMM_GAMES,
        [MMM_NEW] = DISPLAY_GUIDE_USAGE_MMM_NEW,
        [MMM_SEQUENCER] = DISPLAY_GUIDE_USAGE_MMM_SEQUENCER,
        [MMM_SCANLIST] = DISPLAY_GUIDE_USAGE_MMM_SCANLIST,
        [MMM_BOARDLABEL] = DISPLAY_GUIDE_USAGE_MMM_BOARDLABEL,
        [MMM_DRAFT] = DISPLAY_GUIDE_USAGE_MMM_DRAFT,
        [MMM_RETITLE] = DISPLAY_GUIDE_USAGE_MMM_RETITLE,
        [MMM_WITHDRAW] = DISPLAY_GUIDE_USAGE_MMM_WITHDRAW,
        [MMM_MANAGE] = DISPLAY_GUIDE_USAGE_MMM_MANAGE,
        [MMM_PFILE] = DISPLAY_GUIDE_USAGE_MMM_PFILE,
        [MMM_SIGNATURE] = DISPLAY_GUIDE_USAGE_MMM_SIGNATURE,
        [MMM_TALK] = DISPLAY_GUIDE_USAGE_MMM_TALK,
    };
    session_display_menu_or_notice(s, usage[cmd], NULL);
}

static void begin_new_scan(Session *s, const char *arg) {
    if (*arg && strcmp(arg, "-n")) {
        mmm_bad_service_command(s);
        return;
    }
    mmm_start_new_scan(s, *arg != 0);
}

static void sequencer_command(Session *s, const char *arg) {
    /* Exact MASH -? already displayed its own help before trimming. */
    if (!strcmp(arg, "-?")) {
        command_usage(s, MMM_SEQUENCER);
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

static int notes_command(Session *s, MmmInput input) {
    MmmUi *m = mmm_state(s);
    switch (input.command) {
    case MMM_NOTES:
        open_root_boards(s);
        break;
    case MMM_GO:
        if (*input.argument) {
            mmm_ui_enter_board(s, input.argument, OPEN_BOARD_MENU);
        } else {
            help(s, "go");
        }
        break;
    case MMM_OPEN: {
        MmmOpen board;
        m->topics = 0;
        if (mmm_open_parse(input.argument, &board)) {
            open_board(s, board);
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
        sequencer_command(s, input.argument);
        break;
    default:
        return 0;
    }
    return 1;
}

static int open_service(Session *s, MmmInput input) {
    MmmUi *m = mmm_state(s);
    switch (input.command) {
    case MMM_UI:
        mmm_ui_choose_profile(s, input.argument);
        break;
    case MMM_MAIL:
        open_mail(s);
        break;
    case MMM_FILER:
        m->screen = FILER_SCREEN;
        m->service_next = 0;
        mmm_file_enter(s, *input.argument ? input.argument : m->file_path);
        break;
    case MMM_CHAT:
        mmm_chat_control(s, MMM_CHAT_JOIN);
        break;
    case MMM_TERM:
        mmm_ui_open_setup(s);
        break;
    case MMM_PROFILE:
        mmm_profile(s, input.argument);
        break;
    case MMM_GAMES:
        mmm_games(s, 0);
        break;
    case MMM_MANAGE:
        if (s->core.admin || s->core.sigop) {
            m->screen = MANAGE_SCREEN;
            mmm_menu(s, 1);
        } else {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_MANAGE_DENIED, NULL);
        }
        break;
    case MMM_TALK:
        mmm_conference_enter(s, input.argument);
        break;
    case MMM_PFILE:
        personal_file(s, input.argument);
        break;
    case MMM_SIGNATURE:
        signature_command(s, input.argument);
        break;
    default:
        return 0;
    }
    return 1;
}

static MmmInputMode command_mode(const Session *s) {
    if (!s->core.user) {
        return MMM_INPUT_GUEST;
    }
    if (mmm_view(s)->screen == MAIN_SCREEN && !mmm_is_mash(s)) {
        return MMM_INPUT_MAIN;
    }
    return MMM_INPUT_MEMBER;
}

static void command(Session *s, char *text) {
    MmmUi *m = mmm_state(s);
    if (s->core.user && active_service_line(s, text)) {
        return;
    }
    MmmInput input = mmm_parse(text, command_mode(s));
    if (input.usage && input.command > MMM_AMBIGUOUS) {
        command_usage(s, input.command);
        return;
    }
    if (s->core.user && (m->screen == NOTES_SCREEN) && (!strcmp(text, "L") || !strcmp(text, "l"))) {
        if (m->next) {
            mmm_ui_boards(s, m->next);
        } else {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_BOARD_END, NULL);
        }
        return;
    }
    switch (input.command) {
    case MMM_MENU:
        if (m->screen == NOTES_SCREEN) {
            mmm_ui_boards(s, 0);
        } else {
            mmm_menu(s, 1);
        }
        break;
    case MMM_HELP:
        help(s, "");
        break;
    case MMM_HOME:
        m->screen = MAIN_SCREEN;
        m->parent = 0;
        m->depth = 0;
        mmm_menu(s, 1);
        break;
    case MMM_UP:
        return_to_parent(s);
        break;
    case MMM_NUMBER:
        number_menu(s, input.number);
        break;
    case MMM_LOGIN:
    case MMM_REGISTER:
        if (s->core.user) {
            session_display_menu_or_notice(s, DISPLAY_DIALOG_LOG_OUT_FIRST, NULL);
            break;
        }
        if (input.command == MMM_LOGIN && !*input.argument) {
            m->input = INPUT_LOGIN;
        } else {
            mmm_ui_auth_start(s, input.argument,
                              input.command == MMM_REGISTER ? AUTH_REGISTER : AUTH_LOGIN);
        }
        break;
    case MMM_OFF:
        if (!*input.argument || !strcmp(input.argument, "-n")) {
            mmm_off(s, *input.argument != 0);
        } else {
            mmm_bad_service_command(s);
        }
        break;
    case MMM_LOGOUT:
        if (session_logout(s)) {
            mmm_menu(s, 1);
        }
        break;
    case MMM_AMBIGUOUS:
        session_display_menu_or_notice(s, DISPLAY_GUIDE_COMMAND_AMBIGUOUS, NULL);
        break;
    default:
        if (open_service(s, input) || notes_command(s, input)) {
            return;
        }
        if (!s->core.user) {
            mmm_menu(s, 1);
        } else {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_COMMAND_UNKNOWN, NULL);
        }
    }
}

void mmm_ui_shared_command(Session *s, char *text) {
    command(s, text);
}

static void reset_adapter_state(Session *s, Language language) {
    OPENSSL_cleanse(mmm_state(s), s->ui_binding.active->state_size);
    mmm_state(s)->language = language;
}

void mmm_ui_shared_logout(Session *s) {
    char cmd[] = "logout";
    Language language = mmm_view(s)->language;
    mmm_ui_shared_command(s, cmd);
    /* These adapters also discard state populated by the signed-out menu. */
    if (!s->core.user)
        reset_adapter_state(s, language);
}

/* LN commands and UI switching share private input guards, not screen eligibility. */
static int adapter_input_ready(const Session *s) {
    const MmmProfileOps *ops = profile_ops(s);
    return !ops || ops->ready(s);
}

static MmmExtensionArea extension_area(const Session *s) {
    const MmmUi *m = mmm_view(s);
    if (!s->core.user || m->input != INPUT_NONE || m->application.step) {
        return MMM_LN_NONE;
    }
    switch (m->screen) {
    case MAIN_SCREEN:
        return adapter_input_ready(s) ? MMM_LN_MAIN : MMM_LN_NONE;
    case MAIL_SCREEN:
        return adapter_input_ready(s) ? MMM_LN_MAIL : MMM_LN_NONE;
    case FILER_SCREEN:
        return adapter_input_ready(s) ? MMM_LN_FILES : MMM_LN_NONE;
    default:
        return MMM_LN_NONE;
    }
}

void mmm_extensions_hint(Session *s) {
    if (extension_area(s) != MMM_LN_NONE) {
        session_display_menu_or_notice(s, DISPLAY_LN_HINT, NULL);
    }
}

static void extension_menu(Session *s, MmmExtensionArea area) {
    if (mmm_original_profile(s)) {
        mmm_extensions_panel(s);
        return;
    }
    DisplayScreen menu = area == MMM_LN_MAIL    ? DISPLAY_LN_MAIL
                         : area == MMM_LN_FILES ? DISPLAY_LN_VAULT
                                                : DISPLAY_LN_GENERAL;
    session_display_menu_or_notice(s, menu, NULL);
}

static int extension_chat(Session *s, MmmExtension input) {
    if (!board_feature_enabled("chat")) {
        return 0;
    }
    if (input.action == MMM_LN_ONLINE) {
        mmm_chat_control(s, MMM_CHAT_ONLINE);
    } else if (input.action == MMM_LN_CALL) {
        return mmm_chat_message(s, MMM_CHAT_CALL, input.argument);
    } else if (input.action == MMM_LN_RECEIVE_ON || input.action == MMM_LN_RECEIVE_OFF) {
        mmm_set_telegram_reception(s, input.action == MMM_LN_RECEIVE_ON);
    } else {
        return 0;
    }
    return 1;
}

/* Only unmatched input falls through to the selected adapter. */
static int common_extensions(Session *s, char *line) {
    MmmExtensionArea area = extension_area(s);
    MmmExtension input = mmm_extension_parse(line, area);
    int handled = 1;
    switch (input.action) {
    case MMM_LN_UNMATCHED:
        return 0;
    case MMM_LN_MENU:
        extension_menu(s, area);
        break;
    case MMM_LN_MAIL_COMMAND:
        handled = mmm_ui_mail_command(s, input.verb, input.argument);
        break;
    case MMM_LN_FILE_COMMAND:
        handled = mmm_ui_filer_command(s, input.verb, input.argument);
        break;
    case MMM_LN_SIGNATURE:
        signature_command(s, input.argument);
        break;
    case MMM_LN_PROFILE:
        mmm_profile(s, input.argument);
        break;
    case MMM_LN_TALK:
        mmm_conference_enter(s, input.argument);
        break;
    case MMM_LN_GAMES:
        mmm_games(s, 0);
        break;
    case MMM_LN_MANAGE:
        if (s->core.admin || s->core.sigop) {
            mmm_state(s)->screen = MANAGE_SCREEN;
            mmm_manage_menu(s);
        } else {
            handled = 0;
        }
        break;
    case MMM_LN_ONLINE:
    case MMM_LN_CALL:
    case MMM_LN_RECEIVE_ON:
    case MMM_LN_RECEIVE_OFF:
        handled = extension_chat(s, input);
        break;
    case MMM_LN_INVALID:
        handled = 0;
        break;
    }
    if (!handled) {
        mmm_bad_service_command(s);
    }
    return 1;
}

static void unlock_file(Session *s, const char *text) {
    MmmUi *m = mmm_state(s);
    m->input = INPUT_NONE;
    if (!strcmp(text, "/CANCEL")) {
        return;
    }
    if (!*text || !mmm_ui_text_valid(text, 128)) {
        mmm_bad_service_command(s);
        return;
    }
    OperationRequest *q = mmm_request(s, 'Y');
    if (q) {
        q->action = VAULT_CMD_UNLOCK;
        snprintf(q->body, sizeof(q->body), "%s|%s", *m->requested_path ? m->requested_path : "-",
                 text);
        mmm_submit(s, q, JOB_FILE_UNLOCK);
    }
}

static void read_number(Session *s, const char *text) {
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
    m->search_next = 0;
    m->search_responses = 0;
    mmm_ui_browse(s, input == INPUT_NOTE ? BROWSE_EXACT : BROWSE_RESPONSE,
                  input == INPUT_NOTE ? 0 : m->root, input == INPUT_NOTE ? m->target : 0, 0, 0);
}

static void command_line(Session *s, char *text) {
    MmmUi *m = mmm_state(s);
    if (m->application.step) {
        application_value(s, text);
        return;
    }
    if (common_extensions(s, text)) {
        return;
    }
    if (s->core.user &&
        (m->screen == MAIN_SCREEN || m->screen == BOARD_SCREEN || m->screen == KTBBS_EXT_SCREEN ||
         m->screen == BIG_MODEL_EXT_SCREEN) &&
        !wani_active(s) && !net_cock_active(s) && !vs_active(s) && session_topic_command(s, text)) {
        return;
    }
    const MmmProfileOps *ops = profile_ops(s);
    if (ops) {
        ops->line(s, text);
    } else {
        command(s, text);
    }
}

static void line(Session *s, char *text, size_t size) {
    (void)size;
    MmmUi *m = mmm_state(s);
    if (wwiv_active(s) && wwiv_secret(s)) {
        wwiv_password(s, text);
        mmm_prompt(s);
        return;
    }
    if (erika_active(s) && erika_secret(s)) {
        erika_password(s, text);
        mmm_prompt(s);
        return;
    }
    switch (m->input) {
    case INPUT_PASSWORD:
    case INPUT_BOARD_PASSWORD:
        send_password(s, text);
        break;
    case INPUT_FILE_PASSWORD:
        unlock_file(s, text);
        break;
    case INPUT_LOGIN:
        m->input = INPUT_NONE;
        mmm_ui_auth_start(s, text, AUTH_LOGIN);
        break;
    case INPUT_TITLE:
    case INPUT_BODY:
    case INPUT_EDITOR:
    case INPUT_KTBBS_CONFIRM:
        mmm_editor_line(s, text);
        break;
    case INPUT_NOTE:
    case INPUT_RESPONSE:
        read_number(s, text);
        break;
    case INPUT_FIND:
        m->input = INPUT_NONE;
        if (*text && strlen(text) <= 80) {
            strcpy(m->search, text);
            if (m->screen == INDEX_SCREEN || m->article > 1) {
                read_search(s, m->search_responses, m->screen == INDEX_SCREEN ? 0 : m->article - 1);
            } else {
                session_display_menu_or_notice(s, DISPLAY_GUIDE_EARLIER_EMPTY, NULL);
            }
        }
        break;
    default:
        command_line(s, text);
        break;
    }
    /* A command may have selected a different UI and released this state. */
    if (s->ui_binding.state == m) {
        mmm_prompt(s);
    }
}

static int stream_keys(const MmmUi *m) {
    return m->screen == NEW_SCREEN && (m->continuous || m->stream_paused);
}

static int keys(const Session *s) {
    const MmmUi *m = mmm_view(s);
    return s->core.user && m->input == INPUT_NONE &&
           (m->screen == INDEX_SCREEN || m->screen == OPEN_SCREEN || stream_keys(m));
}

/* KTBBS asks whether to continue. MMM and MASH use the reader's pause
 * commands. Neither path may advance the cursor or acknowledge an article. */
static void stream_key(Session *s, unsigned char ch, int ktbbs) {
    enum { STREAM_CTRL_C = 3, STREAM_CTRL_D = 4, STREAM_XON = 17, STREAM_XOFF = 19 };
    MmmUi *m = mmm_state(s);
    int pause = ktbbs ? (ch == 'c' || ch == 'C' || ch == STREAM_CTRL_C)
                      : (ch != ' ' && ch != STREAM_XON && ch != STREAM_XOFF);
    int resume = ktbbs ? (ch == 'y' || ch == 'Y') : (ch == 'c' || ch == 'C');
    int quit = ktbbs ? (ch == 'n' || ch == 'N' || ch == '0')
                     : (ch == 'q' || ch == '/' || ch == STREAM_CTRL_D);
    if (m->continuous && pause) {
        mmm_stream_pause(s);
    } else if (m->stream_paused && resume) {
        m->stream_paused = 0;
        m->continuous = 1;
    } else if (m->stream_paused && quit) {
        m->stream_paused = 0;
        if (!ktbbs) {
            m->stream_is_board = 0;
            m->topics = 0;
        }
        m->screen = MAIN_SCREEN;
        mmm_menu(s, !ktbbs);
    }
    mmm_prompt(s);
}

static void index_key(Session *s, MmmReadKey input) {
    MmmUi *m = mmm_state(s);
    if (input.action == MMM_READ_NUMBER && input.digit <= m->row_count) {
        mmm_ui_read_article(s, m->rows[input.digit - 1]);
    } else if (input.action == MMM_READ_NEXT && m->next) {
        mmm_index_page(s, m->next);
    } else if (input.action == MMM_READ_PREVIOUS) {
        uint32_t start = m->page_start > 1 ? m->page_start - 1 : 1;
        mmm_ui_browse(s, BROWSE_INDEX, 0, start, 1, 0);
    } else if (input.action == MMM_READ_LAST) {
        mmm_ui_browse(s, BROWSE_INDEX, 0, 0, 1, 0);
    }
}

static void article_key(Session *s, MmmReadKey input) {
    MmmUi *m = mmm_state(s);
    MmmReadAction action = input.action;
    if (action == MMM_READ_NEXT_NOTE) {
        mmm_ui_browse(s, BROWSE_READ, 0, m->root + 1, 0, 0);
    } else if (action == MMM_READ_LAST) {
        mmm_ui_browse(s, BROWSE_READ, m->root, 0, 1, 0);
    } else if (action == MMM_READ_TITLES) {
        mmm_ui_browse(s, BROWSE_TITLES, m->root, m->article + 1, 0, 0);
    } else if (action == MMM_READ_NEXT) {
        mmm_ui_browse(s, BROWSE_READ, m->root, m->article + 1, 0, 0);
    } else if (action == MMM_READ_PREVIOUS && m->article != m->root) {
        mmm_ui_browse(s, BROWSE_READ, m->root, m->article - 1, 1, 0);
    } else if ((action == MMM_READ_PREVIOUS_NOTE || action == MMM_READ_PREVIOUS) && m->root > 1) {
        mmm_ui_browse(s, BROWSE_READ, 0, m->root - 1, 1, 0);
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
    m->search_next = 0;
    m->search_responses = 0;
    if (action == MMM_READ_QUIT) {
        m->screen = m->topics ? MAIN_SCREEN : BOARD_SCREEN;
        m->topics = 0;
        mmm_menu(s, 1);
    } else if (action == MMM_READ_HELP) {
        help(s, "");
    } else if (action == MMM_READ_PARENT && mmm_is_mash(s)) {
        if (m->note_parent) {
            mmm_ui_read_article(s, m->note_parent);
        } else {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_BASE_NOTE, NULL);
        }
    } else if (action == MMM_READ_POST) {
        uint32_t parent = mmm_is_mash(s) ? m->article : m->root;
        mmm_ui_prepare_post(s, index ? 0 : parent);
    } else if (action == MMM_READ_SAVE && m->article) {
        mmm_simple_operation(s, 'Z', EXTRA_DIRECT, m->article, JOB_PFILE_APPEND);
    } else if (action == MMM_READ_NOTE) {
        m->input = INPUT_NOTE;
    } else if (action == MMM_READ_INDEX) {
        mmm_index_page(s, m->page_start);
    } else if (action == MMM_READ_UNREAD || action == MMM_READ_UNREAD_ALL) {
        uint32_t root = index || action == MMM_READ_UNREAD_ALL ? 0 : m->root;
        mmm_ui_browse(s, BROWSE_READ, root, index ? 0 : m->article + 1, 0, 1);
    } else if (action == MMM_READ_BASE || action == MMM_READ_REFRESH) {
        if (index) {
            mmm_index_page(s, action == MMM_READ_BASE ? 0 : m->page_start);
        } else {
            mmm_ui_read_article(s, action == MMM_READ_BASE ? m->root : m->article);
        }
    } else if (index) {
        index_key(s, input);
    } else {
        article_key(s, input);
    }
}

static void key(Session *s, unsigned char ch) {
    MmmUi *m = mmm_state(s);
    if (stream_keys(m)) {
        stream_key(s, ch, 0);
        return;
    }
    int index = m->screen == INDEX_SCREEN;
    MmmReadKey input = mmm_read_key(ch, index);
    if (input.action == MMM_READ_FIND || input.action == MMM_READ_FIND_RESPONSE) {
        m->search_responses = input.action == MMM_READ_FIND_RESPONSE;
        m->input = INPUT_FIND;
    } else if (input.action == MMM_READ_REPEAT || input.action == MMM_READ_REPEAT_RESPONSE) {
        if (m->search_next && m->search_responses == (input.action == MMM_READ_REPEAT_RESPONSE)) {
            read_search(s, m->search_responses, m->search_next);
        } else {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_TITLE_END, NULL);
        }
    } else {
        reader_key(s, input, index);
    }
    mmm_prompt(s);
}

static SessionUiSnapshot snapshot(const Session *s) {
    const MmmUi *m = mmm_view(s);
    const MmmProfileOps *ops = profile_ops(s);
    return (SessionUiSnapshot){
        .language = m->language,
        .menu = 1,
        .hold_input = ops && ops->hold_input && ops->hold_input(s),
        .secret = m->input == INPUT_PASSWORD || m->input == INPUT_BOARD_PASSWORD ||
                  m->input == INPUT_FILE_PASSWORD || (ops && ops->secret && ops->secret(s)),
        .editing = (m->input >= INPUT_TITLE && m->input <= INPUT_EDITOR) ||
                   m->input == INPUT_KTBBS_CONFIRM,
        .chatting = m->chatting,
        .chat_pending = m->job == JOB_CHAT,
        .automatic = ops && ops->automatic && ops->automatic(s)};
}

static void enter(Session *s, int initial, int interactive, Language language) {
    (void)interactive;
    MmmUi *m = mmm_state(s);
    m->language = language;
    m->screen = MAIN_SCREEN;
    m->topics = 0;
    s->core.structured = 1;
    if (s->core.user && !m->login_at) {
        time_t started = time(NULL);
        m->login_at = started > 0 ? (uint64_t)started : 0;
    }
    if (initial) {
        char greeting[64];
        snprintf(greeting, sizeof(greeting), "RTBBS-PROBE %lu\r\n", s->core.id);
        session_impl_queue_text(s, greeting);
        if (erika_active(s)) {
            session_display_station(s, DISPLAY_BANNER, banner_text());
            session_display_station(s, DISPLAY_WELCOME, login_text(0));
        }
    }
    const MmmProfileOps *ops = profile_ops(s);
    if (s->core.user && ops && ops->enter_member) {
        ops->enter_member(s);
    } else {
        mmm_menu(s, 1);
        mmm_prompt(s);
    }
}

static int can_leave(const Session *s) {
    const MmmUi *m = mmm_view(s);
    return m->screen == MAIN_SCREEN && m->input == INPUT_NONE && !m->application.step &&
           adapter_input_ready(s);
}

static void cleanup(Session *s, int reason, int notify_revocation) {
    Language language = mmm_view(s)->language;
    mmm_clear_article_page(s);
    reset_adapter_state(s, language);
    if (reason == 1 && notify_revocation)
        session_display_menu_or_notice(s, DISPLAY_DIALOG_SESSION_REVOKED, NULL);
}

static void noop(Session *s) {
    (void)s;
}
static void scan_stop(Session *s) {
    const MmmProfileOps *ops = profile_ops(s);
    if (ops && ops->stop_scan) {
        ops->stop_scan(s);
    }
}

static void refresh_board_list(Session *s) {
    MmmUi *m = mmm_state(s);
    mmm_clear_article_page(s);
    const MmmProfileOps *ops = profile_ops(s);
    if (ops && ops->refresh) {
        ops->refresh(s);
    }
    if (m->screen == NOTES_SCREEN || m->screen == INDEX_SCREEN) {
        m->row_count = m->next = 0;
    }
    if (m->screen == NEW_SCREEN) {
        m->row_count = 0;
    }
}
static int unsupported_line(Session *s, char *line, size_t size) {
    (void)s;
    (void)line;
    (void)size;
    return 0;
}
static int unsupported_binary(Session *s, unsigned char ch, uint64_t now) {
    (void)s;
    (void)ch;
    (void)now;
    return -1;
}
static void prepare(Session *s, OperationRequest *q) {
    q->board = s->core.board;
}
static int preferences(const Session *s, OperationRequest *q) {
    (void)s;
    (void)q;
    return 0;
}
static uint64_t signature(const Session *s) {
    (void)s;
    return 0;
}
static void chat_kick(Session *s) {
    mmm_state(s)->chatting = 0;
    session_display_menu_or_notice(s, DISPLAY_DIALOG_CHAT_CLOSED, NULL);
}
static NotificationAudience mail_audience(const Session *s) {
    const MmmUi *m = mmm_view(s);
    NotificationAudience audience = session_notification_audience(s);
    audience.interactive = 1;
    /* MMM also defers mail while a transfer is being started. */
    audience.blocked |= (s->connection.zmodem_start ? NOTICE_TRANSFER : 0) |
                        (m->input != INPUT_NONE ? NOTICE_INPUT : 0) |
                        (m->chatting ? NOTICE_CHAT : 0) | (m->continuous ? NOTICE_SCAN : 0);
    return audience;
}

static void mail_preference(Session *s, uint32_t id, int deny, uint32_t revision) {
    notification_mail_preference(&mmm_state(s)->notifications, s->core.user, id, deny, revision);
}
static void mail_arrived(Session *s, uint32_t id) {
    NotificationAudience audience = mail_audience(s);
    notification_mail_arrived(&mmm_state(s)->notifications, &audience, id);
}
static void transfer_finish(Session *s, int ok, unsigned id, uint64_t size, int recovery) {
    if (s->connection.zmodem_receive == ZHOST_RECEIVE_BINARY ||
        s->connection.zmodem_receive == ZHOST_SEND_BINARY) {
        DisplayScreen result = !ok ? DISPLAY_GUIDE_PERSONAL_BINARY_FAILED
                               : s->connection.zmodem_receive == ZHOST_SEND_BINARY
                                   ? DISPLAY_GUIDE_PERSONAL_SENT
                                   : DISPLAY_GUIDE_PERSONAL_BINARY;
        session_display_menu_or_notice(s, result, NULL);
        mmm_prompt(s);
        return;
    }
    if (s->connection.zmodem_receive == ZHOST_RECEIVE_PERSONAL) {
        if (!session_display_emit_transfer(
                s, ok ? DISPLAY_TRANSFER_PERSONAL_RECEIVED : DISPLAY_TRANSFER_PERSONAL_FAILED,
                NULL))
            session_display_unavailable(s);
        mmm_prompt(s);
        return;
    }
    DisplayScreen screen =
        ok ? DISPLAY_TRANSFER_COMPLETE : session_display_transfer_error(recovery);
    if (!session_display_emit_transfer(s, screen,
                                       &(DisplayTransferView){.number = id, .bytes = size}))
        session_display_unavailable(s);
    MmmUi *m = mmm_state(s);
    int close = m->close_after_batch;
    m->close_after_batch = 0;
    if (close && batch_download_complete(&m->files, ok)) {
        session_core_close(&s->core);
    }
    mmm_prompt(s);
}
static void transfer_receipt(Session *s, uint32_t file) {
    batch_downloaded(&mmm_state(s)->files, file);
}
void door_finish(Session *s) {
    if (mmm_view(s)->screen == GAMES_SCREEN)
        mmm_games(s, 0);
    mmm_prompt(s);
}
void mmm_stream_pause(Session *s) {
    MmmUi *m = mmm_state(s);
    if (!m->continuous)
        return;
    m->continuous = 0;
    m->stream_paused = 1;
    if (!ktbbs_active(s))
        session_display_menu_or_notice(s, DISPLAY_GUIDE_SCAN_PAUSED, NULL);
}

void mmm_stream_step(Session *s) {
    MmmUi *m = mmm_state(s);
    if (m->stream_seen) {
        OperationRequest *q = mmm_request(s, 's');
        if (q) {
            q->board = m->stream_seen_board;
            q->number = m->stream_seen;
            if (mmm_submit(s, q, JOB_STREAM_SEEN))
                return;
        }
        mmm_stream_pause(s);
        return;
    }
    if (!m->continuous)
        return;
    if (m->stream_at < m->row_count) {
        if (mmm_simple_operation(s, 'Z', EXTRA_DIRECT, m->rows[m->stream_at], JOB_STREAM_READ)) {
            m->stream_at++;
            return;
        }
        mmm_stream_pause(s);
    } else if (m->stream_next) {
        mmm_new_page(s, m->stream_next);
    } else if (!m->stream_is_board && mmm_scan_advance(&m->scan)) {
        mmm_new_page(s, 0);
    } else {
        m->continuous = m->stream_is_board = m->topics = 0;
        m->screen = MAIN_SCREEN;
        session_display_menu_or_notice(s, DISPLAY_GUIDE_SCAN_FINISHED, NULL);
        mmm_prompt(s);
    }
}

static void tick(Session *s, uint64_t now) {
    (void)now;
    const MmmUi *m = mmm_view(s);
    if (!s->core.pending && m->screen == NEW_SCREEN && (m->continuous || m->stream_seen) &&
        session_output_drained(s)) {
        mmm_stream_step(s);
    }
    if (!s->core.pending && m->screen == TALK_SCREEN && m->conference_automatic &&
        session_output_drained(s)) {
        mmm_conference_tick(s);
    }
    const MmmProfileOps *ops = profile_ops(s);
    if (ops && ops->tick) {
        ops->tick(s);
    }
    NotificationAudience audience = mail_audience(s);
    uint32_t arrivals = notification_mail_take(&mmm_state(s)->notifications, &audience);
    if (arrivals) {
        session_display_menu_or_notice(s, DISPLAY_DIALOG_MAIL_ARRIVAL, NULL);
        mmm_prompt(s);
    }
}
static int keep_position(Session *s, const OperationResult *r) {
    (void)r;
    const MmmUi *m = mmm_view(s);
    return (wwiv_active(s) && wwiv_keep_board(s)) ||
           (erika_active(s) && m->job == JOB_ERIKA_BODY) ||
           (m->job == JOB_BOARD && mmm_open_new_only(m)) || m->job == JOB_STREAM_READ ||
           m->job == JOB_NOTE_DRAFT || m->job == JOB_PFILE_APPEND;
}
static int uppercase(const Session *s, const char *line, size_t size) {
    (void)s;
    (void)line;
    (void)size;
    return 0;
}

static void notify(Session *s, MessageId id, uint32_t number, const char *body) {
    char text[2048];
    if (!session_secret(s) && !s->connection.door && !s->connection.binary &&
        !s->connection.zmodem &&
        session_display_announcement(s, id, number, body, text, sizeof(text)))
        session_impl_queue_text(s, text);
}

/* A separate adapter identity gives each dialect its own session-owned state. */
#define NOTES_ADAPTER(profile, bytes, key_mode, key_input, help_output)                            \
    {                                                                                              \
        .name = profile,                                                                           \
        .state_size = bytes,                                                                       \
        .login_required = 1,                                                                       \
        .keys = key_mode,                                                                          \
        .key = key_input,                                                                          \
        .snapshot = snapshot,                                                                      \
        .cleanup = cleanup,                                                                        \
        .connector_line = unsupported_line,                                                        \
        .binary_byte = unsupported_binary,                                                         \
        .prepare_request = prepare,                                                                \
        .preferences = preferences,                                                                \
        .signature = signature,                                                                    \
        .scan_pause = noop,                                                                        \
        .scan_stop = scan_stop,                                                                    \
        .board_refresh = refresh_board_list,                                                       \
        .access_refresh = refresh_board_list,                                                      \
        .chat_kick = chat_kick,                                                                    \
        .chat_event = mmm_chat_event,                                                              \
        .announce = session_impl_queue_text,                                                       \
        .notify = notify,                                                                          \
        .mail_arrived = mail_arrived,                                                              \
        .mail_notify = mail_preference,                                                            \
        .personal_source = personal_source,                                                        \
        .personal_receive = personal_receive,                                                      \
        .transfer_receipt = transfer_receipt,                                                      \
        .transfer_finish = transfer_finish,                                                        \
        .notice = session_display_terminal_notice,                                                 \
        .enter = enter,                                                                            \
        .leave = noop,                                                                             \
        .can_leave = can_leave,                                                                    \
        .line = line,                                                                              \
        .keep_position = keep_position,                                                            \
        .result = mmm_result,                                                                      \
        .emit = session_impl_queue_text,                                                           \
        .prompt = mmm_prompt,                                                                      \
        .menu = mmm_menu,                                                                          \
        .help = help_output,                                                                       \
        .uppercase = uppercase,                                                                    \
        .tick = tick,                                                                              \
        .door_finish = door_finish,                                                                \
    }

const SessionUiAdapter *session_ui_mmm(void) {
    static const SessionUiAdapter adapter = NOTES_ADAPTER("mmm", sizeof(MmmUi), keys, key, help);
    return &adapter;
}

const SessionUiAdapter *session_ui_mash(void) {
    static const SessionUiAdapter adapter = NOTES_ADAPTER("mash", sizeof(MmmUi), keys, key, help);
    return &adapter;
}
static int kt_key_mode(const Session *s) {
    return stream_keys(mmm_view(s)) || ktbbs_keys(s);
}

static void kt_key_input(Session *s, unsigned char ch) {
    if (stream_keys(mmm_view(s))) {
        stream_key(s, ch, 1);
    } else {
        ktbbs_key(s, ch);
    }
}

static const SessionUiAdapter ktbbs_adapter =
    NOTES_ADAPTER("ktbbs", sizeof(KtbbsUi), kt_key_mode, kt_key_input, ktbbs_help);
static const SessionUiAdapter big_model_adapter =
    NOTES_ADAPTER("big-model", sizeof(BigModelUi), big_model_keys, big_model_key, big_model_help);
static const SessionUiAdapter wani_adapter =
    NOTES_ADAPTER("wani-bbs", sizeof(WaniUi), NULL, NULL, wani_help);
static const SessionUiAdapter net_cock_adapter =
    NOTES_ADAPTER("net-cock", sizeof(NetCockUi), net_cock_keys, net_cock_key, net_cock_help);
static const SessionUiAdapter vs_adapter = NOTES_ADAPTER("vs", sizeof(VsUi), NULL, NULL, vs_help);
static const SessionUiAdapter wwiv_adapter =
    NOTES_ADAPTER("wwiv", sizeof(WwivUi), NULL, NULL, wwiv_help);
static const SessionUiAdapter erika_adapter =
    NOTES_ADAPTER("erika-k", sizeof(ErikaUi), NULL, NULL, erika_help);
#undef NOTES_ADAPTER

const SessionUiAdapter *session_ui_ktbbs(void) {
    return &ktbbs_adapter;
}

const SessionUiAdapter *session_ui_big_model(void) {
    return &big_model_adapter;
}

const SessionUiAdapter *session_ui_wani_bbs(void) {
    return &wani_adapter;
}

const SessionUiAdapter *session_ui_net_cock(void) {
    return &net_cock_adapter;
}

const SessionUiAdapter *session_ui_vs(void) {
    return &vs_adapter;
}

const SessionUiAdapter *session_ui_wwiv(void) {
    return &wwiv_adapter;
}

const SessionUiAdapter *session_ui_erika_k(void) {
    return &erika_adapter;
}

static void erika_member_entry(Session *s) {
    erika_enter(s, NULL);
}

/* A user cancellation restores the prompt. A catalog refresh must stay silent. */
static void erika_cancel_scan(Session *s) {
    erika_stop(s);
    mmm_prompt(s);
}

/** MMM and MASH use the shared commands, prompts and menus directly. */
static const MmmProfileOps *profile_ops(const Session *s) {
    static const MmmProfileOps profiles[] = {
        {&ktbbs_adapter, ktbbs_ready, ktbbs_prompt, ktbbs_menu, ktbbs_line, .secret = NULL},
        {&big_model_adapter, big_model_ready, big_model_prompt, big_model_menu, big_model_line,
         .secret = big_model_secret},
        {&wani_adapter, wani_ready, wani_prompt, wani_menu, wani_line, .secret = wani_secret,
         .refresh = wani_refresh},
        {&net_cock_adapter, net_cock_ready, net_cock_prompt, net_cock_menu, net_cock_line,
         .secret = net_cock_secret, .enter_member = net_cock_enter, .tick = net_cock_tick},
        {&vs_adapter, vs_ready, vs_prompt, vs_menu, vs_line, .automatic = vs_automatic,
         .enter_member = vs_enter, .stop_scan = vs_scan_stop, .tick = vs_tick},
        {&wwiv_adapter, wwiv_ready, wwiv_prompt, wwiv_menu, wwiv_line, .secret = wwiv_secret,
         .hold_input = wwiv_receipt_pending, .enter_member = wwiv_enter, .refresh = wwiv_refresh,
         .tick = wwiv_tick},
        {&erika_adapter, erika_ready, erika_prompt, erika_menu, erika_line, .secret = erika_secret,
         .automatic = erika_automatic, .enter_member = erika_member_entry, .refresh = erika_stop,
         .stop_scan = erika_cancel_scan, .tick = erika_tick},
    };
    const SessionUiAdapter *active = s->ui_binding.active;
    if (active == session_ui_mmm() || active == session_ui_mash()) {
        return NULL;
    }
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        if (profiles[i].adapter == active) {
            return &profiles[i];
        }
    }
    return NULL;
}
