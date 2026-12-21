#include "session_mmm_internal.h"
#include "session_big_model.h"
#include "session_wani_bbs.h"
#include "session_net_cock.h"
#include "session_vs.h"
#include "session_wwiv.h"
#include "session_erika_k.h"
#include "menu.h"
#include "mmm_input.h"
#include "editor_core.h"
#include "zmodem_host.h"
#include "editor_view.h"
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
static int is_mash(const Session *s) {
    return s->ui_binding.active == session_ui_mash();
}

static int mmm_original_profile(const Session *s) {
    return s->ui_binding.active == session_ui_mmm();
}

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
    if (ktbbs_active(s) && ktbbs_prompt(s))
        return;
    if (big_model_active(s) && big_model_prompt(s))
        return;
    if (wani_active(s) && wani_prompt(s))
        return;
    if (net_cock_active(s) && net_cock_prompt(s))
        return;
    if (vs_active(s) && vs_prompt(s))
        return;
    if (wwiv_active(s) && wwiv_prompt(s))
        return;
    if (erika_active(s) && erika_prompt(s))
        return;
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
    static const DisplayScreen screens[] = {[MAIN_SCREEN] = DISPLAY_SHARED_MAIN,
                                            [NOTES_SCREEN] = DISPLAY_SHARED_BOARDS,
                                            [BOARD_SCREEN] = DISPLAY_SHARED_BOARDS,
                                            [INDEX_SCREEN] = DISPLAY_SHARED_INDEX,
                                            [OPEN_SCREEN] = DISPLAY_SHARED_READ,
                                            [MAIL_SCREEN] = DISPLAY_SHARED_MAIL,
                                            [FILER_SCREEN] = DISPLAY_SHARED_FILES,
                                            [CHAT_SCREEN] = DISPLAY_SHARED_CHAT,
                                            [TERM_SCREEN] = DISPLAY_SHARED_SETTINGS,
                                            [GAMES_SCREEN] = DISPLAY_SHARED_GAMES,
                                            [NEW_SCREEN] = DISPLAY_SHARED_NEWS,
                                            [MANAGE_SCREEN] = DISPLAY_SHARED_MANAGE,
                                            [MASH_OTHERS_SCREEN] = DISPLAY_MASH_ONLINE_PROMPT};
    if (m->topics && (m->screen == INDEX_SCREEN || m->screen == OPEN_SCREEN))
        session_display_menu_or_notice(s, DISPLAY_SHARED_TOPICS, NULL);
    else if (m->screen == TALK_SCREEN) {
        const DisplayMenuView view = {.conference_room = m->conference_room};
        session_display_menu_or_notice(s, DISPLAY_CONFERENCE_PROMPT, &view);
    } else if ((unsigned)m->screen < sizeof(screens) / sizeof(*screens))
        session_display_menu_or_notice(s, screens[m->screen], NULL);
}

void mmm_menu(Session *s, int requested) {
    if (ktbbs_active(s)) {
        ktbbs_menu(s, requested);
        return;
    }
    if (big_model_active(s)) {
        big_model_menu(s, requested);
        return;
    }
    if (wani_active(s)) {
        wani_menu(s, requested);
        return;
    }
    if (net_cock_active(s)) {
        net_cock_menu(s, requested);
        return;
    }
    if (vs_active(s)) {
        vs_menu(s, requested);
        return;
    }
    if (wwiv_active(s)) {
        wwiv_menu(s, requested);
        return;
    }
    if (erika_active(s)) {
        erika_menu(s, requested);
        return;
    }
    (void)requested;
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
    if (mmm_view(s)->screen == MANAGE_SCREEN)
        mmm_manage_menu(s);
    else if (mmm_view(s)->screen == TALK_SCREEN)
        mmm_conference_menu(s);
    else
        session_impl_queue_text(s, message_text(mmm_view(s)->language, MSG_MENU_UNAVAILABLE));
}

static void help(Session *s, const char *topic) {
    (void)topic;
    mmm_menu(s, 1);
    if (s->core.user && mmm_original_profile(s)) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MMM_HELPNAV, NULL);
        return;
    }
    if (s->core.user && is_mash(s) && mmm_view(s)->screen == MAIN_SCREEN)
        session_display_menu_or_notice(s, DISPLAY_DIALOG_MASH_MANUAL, NULL);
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

void mmm_ui_boards(Session *s, uint32_t cursor) {
    OperationRequest *q = mmm_request(s, BOARD_NOTE_VIEW);
    if (!q)
        return;
    MmmUi *m = mmm_state(s);
    q->action = 'B';
    q->number = m->parent;
    q->cursor = cursor;
    q->scope = (ktbbs_active(s) || wwiv_active(s) || (erika_active(s) && erika_view(s)->map)) &&
               !m->parent;
    if (mmm_submit(s, q, JOB_BOARDS)) {
        m->screen = NOTES_SCREEN;
        m->row_count = m->next = 0;
        m->listed_groups = 0;
    }
}

static void index_page(Session *s, uint32_t cursor) {
    OperationRequest *q = mmm_request(s, 'O');
    if (!q)
        return;
    q->number = cursor;
    if (mmm_submit(s, q, JOB_INDEX))
        mmm_state(s)->page_start = cursor;
}

static void mmm_ui_board(Session *s, uint32_t id) {
    OperationRequest *q = mmm_request(s, 'j');
    if (!q)
        return;
    q->number = id;
    if (mmm_submit(s, q, JOB_BOARD))
        mmm_state(s)->board_target = id;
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

void mmm_ui_read_article(Session *s, uint32_t id) {
    int scoped = ktbbs_active(s);
    OperationRequest *q = mmm_request(s, scoped ? 'Z' : 'R');
    if (!q)
        return;
    if (scoped) {
        q->action = 5;
        q->scope = 1;
    }
    q->number = id;
    mmm_submit(s, q, JOB_READ);
}

static void continue_browse(Session *s, uint32_t cursor) {
    const MmmUi *m = mmm_view(s);
    OperationRequest *q = mmm_request(s, BOARD_NOTE_VIEW);
    if (!q)
        return;
    q->number = m->browse_root;
    q->cursor = cursor;
    q->descending = m->descending;
    q->notes_unread = m->unread;
    if (m->browse >= BROWSE_FLAT_LIST)
        q->action = 'F';
    if (m->search_responses || m->search_next)
        strcpy(q->title, m->search);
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
    continue_browse(s, start);
}

static void read_search(Session *s, int response, uint32_t start) {
    MmmUi *m = mmm_state(s);
    m->search_responses = response;
    m->search_next = start ? start : UINT32_MAX;
    mmm_ui_browse(s, BROWSE_READ, response ? m->root : 0, start, 1, 0);
}

void mmm_ui_prepare_post(Session *s, uint32_t parent) {
    OperationRequest *q = mmm_request(s, 'e');
    if (!q)
        return;
    q->number = parent;
    if (mmm_submit(s, q, JOB_PREPARE))
        mmm_state(s)->post_parent = parent;
}

static EditorDocument document(MmmUi *m) {
    return (EditorDocument){m->title, m->body, m->undo_title, m->undo_body, &m->undo};
}

static void discard_draft(MmmUi *m) {
    OPENSSL_cleanse(m->body, sizeof(m->body));
    OPENSSL_cleanse(m->title, sizeof(m->title));
    EditorDocument d = document(m);
    editor_discard_undo(&d);
}

void mmm_clear_composition(MmmUi *m) {
    discard_draft(m);
    m->mail_to = m->mail_parent = m->mail_revision = 0;
    m->note_board = m->note_draft_revision = m->post_parent = 0;
    m->pfile_editing = m->signature_editing = 0;
    memset(&m->attachments, 0, sizeof(m->attachments));
}

void mmm_pfile_append(Session *s, const char *text, size_t size) {
    MmmUi *m = mmm_state(s);
    if (m->binary_size_plus_one) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_BINARY, NULL);
        return;
    }
    size_t used = strlen(m->pfile);
    if (size > MMM_PFILE_MAX - used) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_FULL, NULL);
        return;
    }
    memcpy(m->pfile + used, text, size);
    m->pfile[used + size] = 0;
    session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_SAVED, NULL);
}

static void personal_file(Session *s, const char *arg) {
    MmmUi *m = mmm_state(s);
    if (!*arg) {
        const DisplayListRow row = {.size = (uint32_t)(m->binary_size_plus_one
                                                           ? m->binary_size_plus_one - 1
                                                           : strlen(m->pfile))};
        const DisplayMenuView usage = {.row = &row, .list = {.size_limit = MMM_PFILE_MAX}};
        session_display_menu_or_notice(s, DISPLAY_PERSONAL_FILE_USAGE, &usage);
        session_display_menu_or_notice(s,
                                       m->binary_size_plus_one ? DISPLAY_GUIDE_PERSONAL_BINARY
                                                               : DISPLAY_GUIDE_PERSONAL_COMMANDS,
                                       NULL);
    } else if (!strcmp(arg, "-b") || !strncmp(arg, "-b ", 3))
        mmm_pfile_receive(s, arg[2] ? arg + 3 : "");
    else if (!strcmp(arg, "-bin") || !strcmp(arg, "-get")) {
        int sending = !strcmp(arg, "-get");
        if (s->connection.transfer_protocol || (sending && !m->binary_size_plus_one)) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_BINARY_USAGE, NULL);
            return;
        }
        mmm_ui_transfer(s, sending ? ZHOST_SEND_BINARY : ZHOST_RECEIVE_BINARY, 0, "", 0);
    } else if (m->binary_size_plus_one && strcmp(arg, "-d confirm"))
        session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_BINARY, NULL);
    else if (!strcmp(arg, "-t"))
        session_impl_queue_text(s, m->pfile);
    else if (!strcmp(arg, "-e")) {
        mmm_clear_composition(m);
        strcpy(m->body, m->pfile);
        m->pfile_editing = 1;
        m->input = INPUT_EDITOR;
    } else if (!strcmp(arg, "-d confirm")) {
        OPENSSL_cleanse(m->pfile, sizeof(m->pfile));
        m->binary_size_plus_one = 0;
        session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_CLEARED, NULL);
    } else
        mmm_bad_service_command(s);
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

static void editorial(Session *s, char *text) {
    MmmUi *m = mmm_state(s);
    EditorDocument d = document(m);
    if (m->input == INPUT_TITLE) {
        if (editor_apply(&d, EDITOR_SET_TITLE, 0, 0, text) == EDITOR_OK) {
            m->input = INPUT_BODY;
            m->insert_at = 1;
            m->numbered = 0;
        } else
            session_display_menu_or_notice(s, DISPLAY_GUIDE_TITLE_LIMIT, NULL);
        return;
    }
    if (m->input == INPUT_BODY) {
        if (!strcmp(text, ktbbs_active(s) ? "//" : "."))
            m->input = INPUT_EDITOR;
        else if (editor_apply(&d, EDITOR_INSERT, m->insert_at, 0, text) == EDITOR_OK)
            m->insert_at++;
        else
            session_display_menu_or_notice(s, DISPLAY_GUIDE_BODY_LIMIT, NULL);
        if (m->input == INPUT_BODY && m->numbered) {
            const DisplayListRow line = {.number = m->insert_at};
            session_display_menu_or_notice(s, DISPLAY_EDITOR_NEXT_LINE,
                                           &(DisplayMenuView){.row = &line});
        }
        return;
    }
    if (!strcmp(text, "w")) {
        if (wwiv_active(s) && wwiv_sysop_editor_send(s))
            return;
        if (erika_active(s) && erika_sysop_editor_send(s))
            return;
        if (m->signature_editing) {
            if (strlen(m->body) > MMM_SIGNATURE_MAX) {
                if (wani_active(s))
                    session_display_menu_or_notice(s, DISPLAY_WANI_SIGNATURE_LIMIT, NULL);
                else
                    session_display_menu_or_notice(s, DISPLAY_GUIDE_SIGNATURE_LIMIT, NULL);
                return;
            }
            OperationRequest *q = mmm_request(s, BOARD_NOTE_VIEW);
            if (q) {
                q->action = 'G';
                q->scope = 'g';
                strcpy(q->body, m->body);
                mmm_submit(s, q, JOB_SIGNATURE_SAVE);
            }
            return;
        }
        if (m->pfile_editing) {
            if (strlen(m->body) > MMM_PFILE_MAX) {
                session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_FULL, NULL);
                return;
            }
            OPENSSL_cleanse(m->pfile, sizeof(m->pfile));
            mmm_pfile_append(s, m->body, strlen(m->body));
            mmm_clear_composition(m);
            m->input = INPUT_NONE;
            return;
        }
        if (!*m->body) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_BODY_REQUIRED, NULL);
            return;
        }
        OperationRequest *q = mmm_request(s, m->mail_to ? 'm' : 'P');
        if (q) {
            q->number = m->mail_to ? m->mail_to : m->post_parent;
            q->append_signature = (m->mail_to || m->post_parent) != 0;
            if (!m->mail_to) {
                q->board = m->note_board;
                if (wwiv_active(s))
                    q->role_board = s->core.board;
            }
            if (m->mail_to) {
                q->action = 'S';
                q->cursor = m->mail_parent;
                q->mail_revision = m->mail_revision;
                q->mail_attachments = m->attachments;
            }
            strcpy(q->title, m->title);
            strcpy(q->body, m->body);
            mmm_submit(s, q, m->mail_to ? JOB_MAIL : JOB_POST);
        }
        return;
    }
    if (!strcmp(text, "q")) {
        mmm_clear_composition(m);
        m->input = INPUT_NONE;
        return;
    }
    if (!strcmp(text, "g") && !m->pfile_editing) {
        if (m->binary_size_plus_one) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_BINARY, NULL);
            return;
        }
        if (!*m->pfile || editor_apply(&d, EDITOR_APPEND_BLOCK, 0, 0, m->pfile) != EDITOR_OK)
            session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_IMPORT_FAILED, NULL);
        else
            session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_IMPORTED, NULL);
        return;
    }
    if (!m->pfile_editing && !m->signature_editing && !m->mail_to && !strcmp(text, "s")) {
        OperationRequest *q = mmm_request(s, 'w');
        if (q) {
            q->board = m->note_board;
            q->number = m->post_parent;
            q->cursor = m->note_draft_revision;
            strcpy(q->title, m->title);
            strcpy(q->body, m->body);
            mmm_submit(s, q, JOB_NOTE_DRAFT_SAVE);
        }
        return;
    }
    if (m->mail_to &&
        (!strcmp(text, "s") || !strncmp(text, "attach ", 7) || !strncmp(text, "detach ", 7))) {
        uint32_t id = 0;
        if (text[1] && !mmm_number(text + 7, &id))
            goto syntax;
        OperationRequest *q = mmm_request(s, 'm');
        if (q) {
            q->mail_attachments = m->attachments;
            if (id) {
                q->action = 'A';
                q->number = id;
                q->cursor = text[0] == 'd';
            } else {
                q->action = 'W';
                q->number = m->mail_to;
                q->cursor = m->mail_parent;
                q->mail_revision = m->mail_revision;
                strcpy(q->title, m->title);
                strcpy(q->body, m->body);
            }
            mmm_submit(s, q, JOB_MAIL);
        }
        return;
    }
    EditorInfo info;
    if (editor_inspect(&d, &info) != EDITOR_OK)
        return;
    if (!strcmp(text, "a") || !strcmp(text, "u")) {
        m->numbered = text[0] == 'a';
        m->insert_at = info.lines + 1;
        m->input = INPUT_BODY;
        return;
    }
    if (text[0] == 'i') {
        const char *number = text + 1;
        while (*number == ' ' || *number == '\t')
            number++;
        if (!*number)
            m->insert_at = info.lines + 1;
        if ((!*number || mmm_number(number, &m->insert_at)) && m->insert_at <= info.lines + 1) {
            m->numbered = 0;
            m->input = INPUT_BODY;
            return;
        }
    } else if (*text && strchr("lpdr", text[0])) {
        uint32_t first, last;
        int except;
        const char *tail;
        if (mmm_range(text + 1, info.lines, &first, &last, &except, &tail) &&
            (text[0] == 'r' || !*tail)) {
            if (text[0] == 'd' || text[0] == 'r') {
                char *needle = (char *)tail, *replacement = NULL;
                if (text[0] == 'r') {
                    replacement = strchr(needle, ' ');
                    if (replacement && *needle)
                        *replacement++ = 0;
                    else
                        goto syntax;
                }
                if (editor_transform(&d, first, last, except, text[0] == 'r' ? needle : NULL,
                                     replacement) != EDITOR_OK)
                    session_display_menu_or_notice(s, DISPLAY_GUIDE_EDIT_FAILED, NULL);
                return;
            }
            if (except)
                goto syntax;
            char *out = malloc(CONTENT_DISPLAY);
            if (out && editor_view_lines(&d, first, last, text[0] == 'l', out, CONTENT_DISPLAY) ==
                           EDITOR_VIEW_OK)
                session_impl_queue_text(s, out);
            if (out) {
                OPENSSL_cleanse(out, CONTENT_DISPLAY);
                free(out);
            }
            return;
        }
    }
syntax:
    if (mmm_original_profile(s)) {
        mmm_editor_panel(s);
        return;
    }
    if (erika_active(s)) {
        erika_editor_help(s);
        return;
    }
    session_display_menu_or_notice(s, DISPLAY_GUIDE_EDIT_COMMANDS, NULL);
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
    else if (m->depth) {
        m->parent = m->ancestors[--m->depth];
        mmm_ui_boards(s, 0);
    } else
        m->screen = MAIN_SCREEN;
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

static void open_command(Session *s, char *arg) {
    MmmOpen command;
    if (!mmm_open_parse(arg, &command)) {
        mmm_bad_service_command(s);
        return;
    }
    static const MmmBoardAction actions[] = {OPEN_INDEX, OPEN_BASE, OPEN_NEW, OPEN_NEW_OR_INDEX};
    MmmUi *m = mmm_state(s);
    m->continuous = command.continuous;
    m->stream_paused = 0;
    m->stream_all = command.all;
    m->stream_is_board = command.continuous;
    if (command.mode == MMM_OPEN_ARTICLE)
        m->target = command.article;
    mmm_ui_enter_board(s, command.board, command.continuous ? OPEN_NEW : actions[command.mode]);
    if (!s->core.pending && m->input != INPUT_BOARD_PASSWORD)
        m->continuous = m->stream_is_board = 0;
}

static int open_new_only(const MmmUi *m) {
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

static void note_change(Session *s, char *arg, int withdraw) {
    char *value = arg;
    while (*value && *value != ' ' && *value != '\t')
        value++;
    if (*value)
        *value++ = 0;
    while (*value == ' ' || *value == '\t')
        value++;
    uint32_t id;
    if (!mmm_number(arg, &id) || !*value || !mmm_ui_text_valid(value, 80) ||
        (withdraw && strcmp(value, "confirm"))) {
        mmm_bad_service_command(s);
        return;
    }
    OperationRequest *q = mmm_request(s, 'Z');
    if (q) {
        q->action = withdraw ? 1 : 2;
        q->number = id;
        q->cursor = withdraw ? 1 : 0;
        if (!withdraw)
            strcpy(q->title, value);
        mmm_submit(s, q, JOB_NOTE_CHANGE);
    }
}

static void scanlist_command(Session *s, char *arg) {
    if (!*arg) {
        mmm_simple_operation(s, BOARD_NOTE_VIEW, 'D', 0, JOB_SCANLIST);
        return;
    }
    char *entries = arg + strcspn(arg, " \t");
    if (*entries)
        *entries++ = 0;
    for (char *p = arg; *p; p++)
        if (*p >= 'A' && *p <= 'Z')
            *p = (char)(*p + 'a' - 'A');
    OperationRequest *q = mmm_request(s, BOARD_NOTE_VIEW);
    if (!q)
        return;
    int reset = (!strcmp(arg, "reset") || !strcmp(arg, "-d")) && !*entries;
    if (!reset && (strcmp(arg, "set") || !mmm_scanlist_parse(entries, &q->mmm_scanlist))) {
        free(q);
        mmm_bad_service_command(s);
        return;
    }
    q->action = 'W';
    mmm_submit(s, q, JOB_SCANLIST_SAVE);
}

static void boardlabel_command(Session *s, char *arg) {
    if (!s->core.admin) {
        session_display_menu_or_notice(s, DISPLAY_DIALOG_ADMIN_REQUIRED, NULL);
        return;
    }
    char *label = arg + strcspn(arg, " \t");
    if (*label)
        *label++ = 0;
    while (*label == ' ' || *label == '\t')
        label++;
    uint32_t id;
    if (!mmm_number(*arg == '#' ? arg + 1 : arg, &id) || strlen(label) > MMM_LABEL_MAX) {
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

static void number_menu(Session *s, uint32_t n) {
    MmmUi *m = mmm_state(s);
    if (!s->core.user)
        return;
    if (is_mash(s) && (m->screen == MAIN_SCREEN || m->screen == MASH_OTHERS_SCREEN)) {
        const char *entry = mash_menu_command(m->screen == MASH_OTHERS_SCREEN, n);
        if (entry) {
            char line[24];
            snprintf(line, sizeof(line), "%s", entry);
            command(s, line);
        } else if (n == 11 && m->screen == MAIN_SCREEN)
            session_display_menu_or_notice(s, DISPLAY_GUIDE_MASH_SITE_MENU, NULL);
        else
            mmm_bad_service_command(s);
        return;
    }
    if (m->screen == MAIN_SCREEN && n == 1)
        open_mail(s);
    else if (m->screen == MAIN_SCREEN && n == 2) {
        m->parent = 0;
        m->depth = 0;
        mmm_ui_boards(s, 0);
    } else if (m->screen == MAIN_SCREEN && n == 3) {
        m->screen = FILER_SCREEN;
        m->service_next = 0;
        mmm_file_enter(s, m->file_path);
    } else if (m->screen == MAIN_SCREEN && n == 4)
        mmm_chat_request(s, 'J', 0, "");
    else if (m->screen == MAIN_SCREEN && n == 5)
        mmm_ui_open_setup(s);
    else if (m->screen == MAIN_SCREEN && n == 6)
        mmm_games(s, 0);
    else if (m->screen == MAIN_SCREEN && n == 7)
        mmm_off(s, 0);
    else if (m->screen == NOTES_SCREEN && n <= m->row_count) {
        m->action = OPEN_BOARD_MENU;
        mmm_ui_board(s, m->rows[n - 1]);
    } else if (m->screen == BOARD_SCREEN && n == 1)
        index_page(s, 0);
    else if (m->screen == BOARD_SCREEN && n == 2)
        mmm_ui_prepare_post(s, 0);
    else if (m->screen == BOARD_SCREEN && n == 3)
        mmm_ui_subboards(s, s->core.board);
    else
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MASH_NUMBER, NULL);
}

static int mash_command(Session *s, const char *text) {
    MashInput input = mash_parse(text);
    if (input.command == MASH_UNKNOWN)
        return 0;
    const char *arg = input.argument;
    if (!strcmp(arg, "-?")) {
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
        session_display_menu_or_notice(s, usage[input.command], NULL);
        return 1;
    }
    MmmUi *m = mmm_state(s);
    switch (input.command) {
    case MASH_PROFILES:
        if (*arg)
            mmm_profile(s, arg);
        else {
            m->screen = TERM_SCREEN;
            session_display_menu_or_notice(s, DISPLAY_GUIDE_MASH_PROFILE, NULL);
        }
        return 1;
    case MASH_NEWS:
        if (!*arg || !strcmp(arg, "-n")) {
            /* The reserved label resolves through the same ACL as a named board. */
            char news[32];
            snprintf(news, sizeof(news), "%s @mash-news", *arg ? "-n -a" : "-i");
            m->topics = 1;
            open_command(s, news);
            return 1;
        }
        break;
    case MASH_SEQUENCER:
        if (strlen(arg) <= 10) {
            char sequence[32];
            snprintf(sequence, sizeof(sequence), "setsequencer %s", arg);
            command(s, sequence);
            return 1;
        }
        break;
    case MASH_SYSOP:
        if (board_feature_enabled("chat")) {
            mmm_sysop_call(s, arg);
            return 1;
        }
        break;
    case MASH_WIRE: {
        size_t offset = strcspn(arg, " \t");
        char destination[11];
        if (!offset || offset >= sizeof(destination))
            break;
        memcpy(destination, arg, offset);
        destination[offset] = 0;
        const char *message = arg + offset;
        message += strspn(message, " \t");
        uint32_t id;
        if (mmm_number(destination, &id) && chat_text_valid(message) &&
            board_feature_enabled("chat")) {
            mmm_chat_request(s, 'D', id, message);
            return 1;
        }
        break;
    }
    default:
        if (*arg)
            break;
        switch (input.command) {
        case MASH_BBS:
        case MASH_MAP:
            m->parent = 0;
            m->depth = 0;
            mmm_ui_boards(s, 0);
            break;
        case MASH_SETUP:
            mmm_ui_open_setup(s);
            break;
        case MASH_MY_PROFILE:
            mmm_profile(s, "");
            break;
        case MASH_WHO:
        case MASH_CHAT:
            if (board_feature_enabled("chat"))
                mmm_chat_request(s, input.command == MASH_WHO ? 'O' : 'J', 0, "");
            else
                session_display_menu_or_notice(s, DISPLAY_GUIDE_CHAT_DISABLED, NULL);
            break;
        case MASH_OTHERS:
            m->screen = MASH_OTHERS_SCREEN;
            mmm_menu(s, 1);
            break;
        case MASH_BYE:
            mmm_off(s, 0);
            break;
        case MASH_VERSION:
            session_display_menu_or_notice(
                s, DISPLAY_RUNTIME_VERSION,
                &(DisplayMenuView){.row = &(DisplayListRow){.title = LINER_VERSION_TEXT}});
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
    mmm_bad_service_command(s);
    return 1;
}

static void command(Session *s, char *text) {
    MmmUi *m = mmm_state(s);
    if (s->core.user && is_mash(s) && m->screen == CHAT_SCREEN) {
        if (!strcmp(text, "/w")) {
            mmm_chat_request(s, 'O', 0, "");
            return;
        }
        if ((*text == '!' || *text == '$') && mash_command(s, text))
            return;
    }
    if (s->core.user && is_mash(s) &&
        (m->screen == MAIN_SCREEN || m->screen == MASH_OTHERS_SCREEN || m->screen == NOTES_SCREEN ||
         m->screen == BOARD_SCREEN) &&
        mash_command(s, text))
        return;
    if (s->core.user && m->screen != MASH_OTHERS_SCREEN && mmm_service_line(s, text))
        return;
    MmmInput input = mmm_parse(text, s->core.user != 0);
    if (input.usage && input.command > MMM_AMBIGUOUS) {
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
        session_display_menu_or_notice(s, usage[input.command], NULL);
        return;
    }
    if (s->core.user && (m->screen == NOTES_SCREEN) && (!strcmp(text, "L") || !strcmp(text, "l"))) {
        if (m->next)
            mmm_ui_boards(s, m->next);
        else
            session_display_menu_or_notice(s, DISPLAY_GUIDE_BOARD_END, NULL);
        return;
    }
    switch (input.command) {
    case MMM_MENU:
        if (m->screen == NOTES_SCREEN)
            mmm_ui_boards(s, 0);
        else
            mmm_menu(s, 1);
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
        if (input.command == MMM_LOGIN && !*input.argument)
            m->input = INPUT_LOGIN;
        else
            mmm_ui_auth_start(s, input.argument,
                              input.command == MMM_REGISTER ? AUTH_REGISTER : AUTH_LOGIN);
        break;
    case MMM_OFF:
        if (!*input.argument || !strcmp(input.argument, "-n"))
            mmm_off(s, *input.argument != 0);
        else
            mmm_bad_service_command(s);
        break;
    case MMM_LOGOUT:
        if (session_logout(s)) {
            mmm_menu(s, 1);
        }
        break;
    case MMM_NOTES:
        m->parent = 0;
        m->depth = 0;
        mmm_ui_boards(s, 0);
        break;
    case MMM_GO:
        if (*input.argument)
            mmm_ui_enter_board(s, input.argument, OPEN_BOARD_MENU);
        else
            help(s, "go");
        break;
    case MMM_OPEN:
        m->topics = 0;
        open_command(s, input.argument);
        break;
    case MMM_POST:
        mmm_ui_enter_board(s, input.argument, OPEN_POST);
        break;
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
        mmm_chat_request(s, 'J', 0, "");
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
    case MMM_NEW:
        if (!*input.argument || !strcmp(input.argument, "-n")) {
            OperationRequest *q = mmm_request(s, BOARD_NOTE_VIEW);
            if (q) {
                q->action = 'C';
                q->scope = 1;
                if (mmm_submit(s, q, JOB_NEW_BEGIN)) {
                    m->continuous = *input.argument != 0;
                    m->stream_paused = m->stream_is_board = 0;
                }
            }
        } else
            mmm_bad_service_command(s);
        break;
    case MMM_MANAGE:
        if (s->core.admin || s->core.sigop) {
            m->screen = MANAGE_SCREEN;
            mmm_menu(s, 1);
        } else
            session_display_menu_or_notice(s, DISPLAY_GUIDE_MANAGE_DENIED, NULL);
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
    case MMM_SEQUENCER: {
        if (!*input.argument) {
            mmm_simple_operation(s, BOARD_NOTE_VIEW, 'C', 0, JOB_SEQUENCE);
            break;
        }
        uint64_t stamp = 0;
        if (strcmp(input.argument, "reset") && !date_filter(input.argument, &stamp)) {
            mmm_bad_service_command(s);
            break;
        }
        m->session_since = stamp;
        m->sequence_override = 1;
        const DisplayMenuView view = {.reading = {.sequence_at = stamp, .session_sequence = 1}};
        session_display_menu_or_notice(s, DISPLAY_SCAN_SEQUENCE_NOTICE, &view);
        break;
    }
    case MMM_AMBIGUOUS:
        session_display_menu_or_notice(s, DISPLAY_GUIDE_COMMAND_AMBIGUOUS, NULL);
        break;
    default:
        if (!s->core.user)
            mmm_menu(s, 1);
        else
            session_display_menu_or_notice(s, DISPLAY_GUIDE_COMMAND_UNKNOWN, NULL);
    }
}

void mmm_ui_shared_command(Session *s, char *text) {
    command(s, text);
}
void mmm_ui_editor(Session *s, char *text) {
    editorial(s, text);
}

static int extensions_available(const Session *s) {
    const MmmUi *m = mmm_view(s);
    return s->core.user && m->input == INPUT_NONE && !m->application.step &&
           (m->screen == MAIN_SCREEN || m->screen == MAIL_SCREEN || m->screen == FILER_SCREEN) &&
           (!ktbbs_active(s) || ((const KtbbsUi *)s->ui_binding.state)->question == KT_READY) &&
           (!big_model_active(s) || big_model_ready(s)) && (!wani_active(s) || wani_ready(s)) &&
           (!net_cock_active(s) || net_cock_ready(s)) && (!vs_active(s) || vs_ready(s)) &&
           (!wwiv_active(s) || wwiv_ready(s)) && (!erika_active(s) || erika_ready(s));
}

void mmm_extensions_hint(Session *s) {
    if (extensions_available(s))
        session_display_menu_or_notice(s, DISPLAY_LN_HINT, NULL);
}

void mmm_area_prompt(Session *s, MmmScreen screen) {
    DisplayScreen prompt;
    switch (screen) {
    case MAIN_SCREEN:
        prompt = DISPLAY_MAIN_PROMPT;
        break;
    case NOTES_SCREEN:
        prompt = DISPLAY_BOARD_SELECT_PROMPT;
        break;
    case BOARD_SCREEN:
        prompt = DISPLAY_BOARD_AREA_PROMPT;
        break;
    case INDEX_SCREEN:
        prompt = DISPLAY_ARTICLE_INDEX_PROMPT;
        break;
    case OPEN_SCREEN:
        prompt = DISPLAY_READER_PROMPT;
        break;
    case MAIL_SCREEN:
        prompt = DISPLAY_MAIL_PROMPT;
        break;
    case FILER_SCREEN:
        prompt = DISPLAY_VAULT_PROMPT;
        break;
    case CHAT_SCREEN:
        prompt = DISPLAY_CHAT_PROMPT;
        break;
    case TERM_SCREEN:
        prompt = DISPLAY_SETTINGS_PROMPT;
        break;
    case GAMES_SCREEN:
        prompt = DISPLAY_GAME_PROMPT;
        break;
    case NEW_SCREEN:
        prompt = DISPLAY_TRAVERSAL_PROMPT;
        break;
    case MANAGE_SCREEN:
        prompt = DISPLAY_MANAGE_PROMPT;
        break;
    case TALK_SCREEN:
        prompt = DISPLAY_CONFERENCE_PROMPT;
        break;
    case KTBBS_ENTER_SCREEN:
        prompt = DISPLAY_KT_ENTER_PROMPT;
        break;
    case KTBBS_EXT_SCREEN:
    case BIG_MODEL_EXT_SCREEN:
        prompt = DISPLAY_EXTENSIONS_PROMPT;
        break;
    default:
        return;
    }
    session_display_menu_or_notice(s, prompt, NULL);
}

int mmm_custom_submenu(Session *s, MmmScreen screen) {
    DisplayScreen resource;
    switch (screen) {
    case NOTES_SCREEN:
        resource = DISPLAY_BOARD_LIST;
        break;
    case BOARD_SCREEN:
        resource = DISPLAY_BOARD_MENU;
        break;
    case INDEX_SCREEN:
        resource = DISPLAY_ARTICLE_INDEX_MENU;
        break;
    case OPEN_SCREEN:
        resource = DISPLAY_READER_MENU;
        break;
    case MAIL_SCREEN:
        resource = DISPLAY_MAIL_MENU;
        break;
    case FILER_SCREEN:
        resource = DISPLAY_FILES_MENU;
        break;
    case CHAT_SCREEN:
        resource = DISPLAY_CHAT_MENU;
        break;
    case TERM_SCREEN:
        resource = DISPLAY_SETTINGS_MENU;
        break;
    case GAMES_SCREEN:
        resource = DISPLAY_GAMES_MENU;
        break;
    case NEW_SCREEN:
        resource = DISPLAY_NEWS_MENU;
        break;
    case MASH_OTHERS_SCREEN:
        resource = DISPLAY_MASH_ONLINE_MENU;
        break;
    case MANAGE_SCREEN:
        resource = s->core.admin ? DISPLAY_ADMIN_MENU : DISPLAY_SIGOP_MENU;
        break;
    case TALK_SCREEN:
        resource = DISPLAY_TALK_MENU;
        break;
    default:
        return 0;
    }
    const MmmUi *m = mmm_view(s);
    DisplayMenuView view = {
        .reading = {.title = m->board_title,
                    .children = m->board_has_children,
                    .more = m->next != 0,
                    .parent = screen == NOTES_SCREEN ? m->parent != 0 : m->note_parent != 0,
                    .body = screen == OPEN_SCREEN},
        .conference_room = screen == TALK_SCREEN ? m->conference_room : 0};
    if (session_display_prefer_panel(s, resource, mmm_native_panel(s)))
        return 0;
    if (mmm_display_submenu(s, resource, &view))
        return 1;
    return screen == INDEX_SCREEN && mmm_display_submenu(s, DISPLAY_BOARD_MENU, &view);
}

int mmm_display_submenu(Session *s, DisplayScreen screen, const DisplayMenuView *view) {
    if (!session_display_emit_menu(s, screen, view))
        return 0;
    mmm_extensions_hint(s);
    return 1;
}

int mmm_custom_main(Session *s) {
    if (session_display_prefer_panel(s, DISPLAY_MAIN_MENU, mmm_native_panel(s)))
        return 0;
    if (!session_display_emit(s, DISPLAY_MAIN_MENU))
        return 0;
    mmm_extensions_hint(s);
    session_ui_menu_hint(s);
    return 1;
}

static int common_extensions(Session *s, char *line) {
    MmmUi *m = mmm_state(s);
    if (!extensions_available(s) || (line[0] != 'L' && line[0] != 'l') ||
        (line[1] != 'N' && line[1] != 'n') || (line[2] && line[2] != ' '))
        return 0;
    char *command = line + 2 + strspn(line + 2, " ");
    char *arg = command + strcspn(command, " ");
    if (*arg)
        *arg++ = 0;
    arg += strspn(arg, " ");
    for (char *p = command; *p; p++)
        if (*p >= 'A' && *p <= 'Z')
            *p = (char)(*p - 'A' + 'a');
    if (!*command) {
        if (mmm_original_profile(s)) {
            mmm_extensions_panel(s);
            return 1;
        }
        DisplayScreen menu = m->screen == MAIL_SCREEN    ? DISPLAY_LN_MAIL
                             : m->screen == FILER_SCREEN ? DISPLAY_LN_VAULT
                                                         : DISPLAY_LN_GENERAL;
        session_display_menu_or_notice(s, menu, NULL);
    } else if (m->screen == MAIL_SCREEN) {
        if (strcmp(command, "files") && strcmp(command, "upload") && strcmp(command, "resume") &&
            strcmp(command, "get") && strcmp(command, "getall"))
            mmm_bad_service_command(s);
        else if (!mmm_ui_mail_command(s, command, arg))
            mmm_bad_service_command(s);
    } else if (m->screen == FILER_SCREEN) {
        if (strcmp(command, "find") && strcmp(command, "add") && strcmp(command, "batch") &&
            strcmp(command, "resume"))
            mmm_bad_service_command(s);
        else if (!mmm_ui_filer_command(s, command, arg))
            mmm_bad_service_command(s);
    } else if (!strcmp(command, "signature"))
        signature_command(s, arg);
    else if (!strcmp(command, "profile"))
        mmm_profile(s, arg);
    else if (!strcmp(command, "talk") && !*arg)
        mmm_conference_enter(s, arg);
    else if (!strcmp(command, "games") && !*arg)
        mmm_games(s, 0);
    else if (!strcmp(command, "manage") && !*arg && (s->core.admin || s->core.sigop)) {
        m->screen = MANAGE_SCREEN;
        mmm_manage_menu(s);
    } else if (board_feature_enabled("chat") && !strcmp(command, "online") && !*arg)
        mmm_chat_request(s, 'O', 0, "");
    else if (board_feature_enabled("chat") && !strcmp(command, "call") && chat_text_valid(arg))
        mmm_chat_request(s, 'C', 0, arg);
    else if (board_feature_enabled("chat") && !strcmp(command, "telegram") &&
             (!strcmp(arg, "ON") || !strcmp(arg, "OFF") || !strcmp(arg, "on") ||
              !strcmp(arg, "off"))) {
        OperationRequest *q = mmm_request(s, '&');
        if (q) {
            q->action = 'p';
            q->number = strlen(arg) == 2 ? CHAT_PREF_RECEIVE_ON : CHAT_PREF_RECEIVE_OFF;
            mmm_submit(s, q, JOB_CHAT);
        }
    } else
        mmm_bad_service_command(s);
    return 1;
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
    case INPUT_FILE_PASSWORD: {
        m->input = INPUT_NONE;
        if (!strcmp(text, "/CANCEL"))
            break;
        if (!*text || !mmm_ui_text_valid(text, 128)) {
            mmm_bad_service_command(s);
            break;
        }
        OperationRequest *q = mmm_request(s, 'Y');
        if (q) {
            q->action = VAULT_CMD_UNLOCK;
            snprintf(q->body, sizeof(q->body), "%s|%s",
                     *m->requested_path ? m->requested_path : "-", text);
            mmm_submit(s, q, JOB_FILE_UNLOCK);
        }
        break;
    }
    case INPUT_LOGIN:
        m->input = INPUT_NONE;
        mmm_ui_auth_start(s, text, AUTH_LOGIN);
        break;
    case INPUT_TITLE:
    case INPUT_BODY:
    case INPUT_EDITOR:
    case INPUT_KTBBS_CONFIRM:
        if (wani_active(s) && wani_editor_line(s, &text))
            break;
        if (net_cock_active(s) && net_cock_editor(s, text))
            break;
        if (vs_active(s) && vs_editor(s, text))
            break;
        if (wwiv_active(s) && wwiv_editor(s, text))
            break;
        if (!ktbbs_active(s) || !ktbbs_editor_line(s, &text)) {
            MmmPrompt previous = m->input;
            editorial(s, text);
            if (net_cock_active(s) && previous == INPUT_BODY && m->input == INPUT_EDITOR)
                net_cock_write_menu(s);
            if (ktbbs_active(s) && previous == INPUT_TITLE && m->input == INPUT_BODY)
                m->input = INPUT_KTBBS_CONFIRM;
        }
        break;
    case INPUT_NOTE:
    case INPUT_RESPONSE: {
        MmmPrompt input = m->input;
        m->input = INPUT_NONE;
        char joined[16];
        if (input == INPUT_RESPONSE) {
            if (strlen(text) > 9) {
                session_display_menu_or_notice(s, DISPLAY_GUIDE_INVALID_NUMBER, NULL);
                break;
            }
            snprintf(joined, sizeof(joined), "%u%s", m->first_digit, text);
            text = joined;
        }
        if (!mmm_number(text, &m->target)) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_INVALID_NUMBER, NULL);
            break;
        }
        m->search_next = 0;
        m->search_responses = 0;
        mmm_ui_browse(s, input == INPUT_NOTE ? BROWSE_EXACT : BROWSE_RESPONSE,
                      input == INPUT_NOTE ? 0 : m->root, input == INPUT_NOTE ? m->target : 0, 0, 0);
        break;
    }
    case INPUT_FIND:
        m->input = INPUT_NONE;
        if (*text && strlen(text) <= 80) {
            strcpy(m->search, text);
            if (m->screen == INDEX_SCREEN || m->article > 1)
                read_search(s, m->search_responses, m->screen == INDEX_SCREEN ? 0 : m->article - 1);
            else
                session_display_menu_or_notice(s, DISPLAY_GUIDE_EARLIER_EMPTY, NULL);
        }
        break;
    default:
        if (m->application.step)
            application_value(s, text);
        else if (common_extensions(s, text)) {
        } else if (s->core.user &&
                   (m->screen == MAIN_SCREEN || m->screen == BOARD_SCREEN ||
                    m->screen == KTBBS_EXT_SCREEN || m->screen == BIG_MODEL_EXT_SCREEN) &&
                   !wani_active(s) && !net_cock_active(s) && !vs_active(s) &&
                   session_topic_command(s, text)) {
        } else if (ktbbs_active(s))
            ktbbs_line(s, text);
        else if (big_model_active(s))
            big_model_line(s, text);
        else if (wani_active(s))
            wani_line(s, text);
        else if (net_cock_active(s))
            net_cock_line(s, text);
        else if (vs_active(s))
            vs_line(s, text);
        else if (wwiv_active(s))
            wwiv_line(s, text);
        else if (erika_active(s))
            erika_line(s, text);
        else
            command(s, text);
        break;
    }
    if (s->ui_binding.state == m)
        mmm_prompt(s);
}

static int keys(const Session *s) {
    const MmmUi *m = mmm_view(s);
    return s->core.user && m->input == INPUT_NONE &&
           (m->screen == INDEX_SCREEN || m->screen == OPEN_SCREEN ||
            (m->screen == NEW_SCREEN && (m->continuous || m->stream_paused)));
}

static void key(Session *s, unsigned char ch) {
    MmmUi *m = mmm_state(s);
    if (m->screen == NEW_SCREEN && (m->continuous || m->stream_paused)) {
        if (m->continuous && ch != ' ' && ch != 17 && ch != 19)
            mmm_stream_pause(s);
        else if (m->stream_paused && (ch == 'c' || ch == 'C')) {
            m->stream_paused = 0;
            m->continuous = 1;
        } else if (m->stream_paused && (ch == 'q' || ch == '/' || ch == 4)) {
            m->stream_paused = m->stream_is_board = m->topics = 0;
            m->screen = MAIN_SCREEN;
            mmm_menu(s, 1);
        }
        mmm_prompt(s);
        return;
    }
    int index = m->screen == INDEX_SCREEN;
    if (ch == 'f' || (!index && ch == '\'')) {
        m->search_responses = ch == '\'';
        m->input = INPUT_FIND;
    } else if (ch == 'F' || (!index && ch == '"')) {
        if (m->search_next && m->search_responses == (ch == '"'))
            read_search(s, m->search_responses, m->search_next);
        else
            session_display_menu_or_notice(s, DISPLAY_GUIDE_TITLE_END, NULL);
    } else {
        m->search_next = 0;
        m->search_responses = 0;
        if (ch == 'q' || ch == 4) {
            m->screen = m->topics ? MAIN_SCREEN : BOARD_SCREEN;
            m->topics = 0;
            mmm_menu(s, 1);
        } else if (ch == '?' || ch == '&')
            help(s, "");
        else if (ch == 'p' && !index && is_mash(s)) {
            if (m->note_parent)
                mmm_ui_read_article(s, m->note_parent);
            else
                session_display_menu_or_notice(s, DISPLAY_GUIDE_BASE_NOTE, NULL);
        } else if (ch == 'w') {
            uint32_t parent = is_mash(s) ? m->article : m->root;
            mmm_ui_prepare_post(s, index ? 0 : parent);
        } else if (ch == 's' && !index && m->article) {
            OperationRequest *q = mmm_request(s, 'Z');
            if (q) {
                q->action = 5;
                q->number = m->article;
                mmm_submit(s, q, JOB_PFILE_APPEND);
            }
        } else if (ch == 'b')
            m->input = INPUT_NOTE;
        else if (ch == 'i' && !index)
            index_page(s, m->page_start);
        else if (ch == 'l' || ch == 'L' || ch == '\t')
            mmm_ui_browse(s, BROWSE_READ, index || ch == 'L' ? 0 : m->root,
                          index ? 0 : m->article + 1, 0, 1);
        else if (ch == '=' || ch == 12 || ch == 'v' || ch == 'X') {
            if (index)
                index_page(s, ch == '=' ? 0 : m->page_start);
            else
                mmm_ui_read_article(s, ch == '=' ? m->root : m->article);
        } else if (index) {
            if (ch >= '1' && ch <= '8' && (unsigned)(ch - '0') <= m->row_count)
                mmm_ui_read_article(s, m->rows[ch - '1']);
            else if ((ch == ' ' || ch == 24 || ch == '\r') && m->next)
                index_page(s, m->next);
            else if (ch == 8 || ch == 127 || ch == 5 || ch == '*')
                mmm_ui_browse(s, BROWSE_INDEX, 0,
                              ch == '*' ? 0 : (m->page_start > 1 ? m->page_start - 1 : 1), 1, 0);
        } else if (ch == '+' || ch == 'j' || ch == '-') {
            if (ch != '-' || m->root > 1)
                mmm_ui_browse(s, BROWSE_READ, 0, ch == '-' ? m->root - 1 : m->root + 1, ch == '-',
                              0);
        } else if (ch == '*' || ch == 't')
            mmm_ui_browse(s, ch == 't' ? BROWSE_TITLES : BROWSE_READ, m->root,
                          ch == 't' ? m->article + 1 : 0, ch == '*', 0);
        else if (ch == ' ' || ch == '>' || ch == 24 || ch == '\r')
            mmm_ui_browse(s, BROWSE_READ, m->root, m->article + 1, 0, 0);
        else if (ch == 8 || ch == 127 || ch == '<' || ch == 5) {
            if (m->article != m->root)
                mmm_ui_browse(s, BROWSE_READ, m->root, m->article - 1, 1, 0);
            else if (m->root > 1)
                mmm_ui_browse(s, BROWSE_READ, 0, m->root - 1, 1, 0);
        } else if (ch >= '1' && ch <= '9') {
            m->first_digit = (unsigned)(ch - '0');
            m->input = INPUT_RESPONSE;
            session_impl_queue_text(s, "\r\n");
        }
    }
    mmm_prompt(s);
}

static void render_boards(Session *s, const ArticleBoardsPage *page) {
    MmmUi *m = mmm_state(s);
    m->row_count = page->count;
    m->next = page->next;
    for (unsigned i = 0; i < page->count; i++)
        m->rows[i] = page->rows[i].id;
    if (!session_display_emit_boards(s, page, m->parent, 0))
        session_display_unavailable(s);
    mmm_menu(s, 1);
}

static void render_index(Session *s, const ArticleNotesPage *page) {
    MmmUi *m = mmm_state(s);
    m->screen = INDEX_SCREEN;
    m->row_count = page->count;
    m->next = page->next;
    DisplayListRow rows[DISPLAY_LIST_MAX];
    for (unsigned i = 0; i < page->count; i++) {
        const ArticleNoteRow *row = &page->rows[i];
        m->rows[i] = row->summary.id;
        rows[i] = (DisplayListRow){.article = &row->summary,
                                   .number = i + 1,
                                   .author = row->author,
                                   .replies = row->replies};
    }
    if (!session_display_emit_list(s, DISPLAY_ARTICLE_ROWS, (DisplayListView){.next = page->next},
                                   rows, page->count))
        session_display_unavailable(s);
}

static void browse_result(Session *s, const ArticlePage *page) {
    MmmUi *m = mmm_state(s);
    if (big_model_active(s)) {
        if (!page->count && page->next)
            continue_browse(s, page->next);
        else
            big_model_articles(s, page, m->browse == BROWSE_FLAT_BODY);
        return;
    }
    if (m->browse == BROWSE_FLAT_BODY) {
        if (page->count)
            mmm_ui_read_article(s, page->rows[0].id);
        else if (page->next)
            continue_browse(s, page->next);
        else
            session_display_menu_or_notice(s, DISPLAY_GUIDE_NO_VISIBLE_ARTICLES, NULL);
        return;
    }
    if (m->browse >= BROWSE_FLAT_LIST) {
        if (!page->count && page->next)
            continue_browse(s, page->next);
        else
            ktbbs_render_articles(s, page, m->browse == BROWSE_KTBBS_TITLE);
        return;
    }
    if (m->browse == BROWSE_RESPONSE) {
        uint32_t before = m->number_seen;
        m->number_seen += page->count;
        if (m->target > before && m->target <= m->number_seen) {
            mmm_ui_read_article(s, page->rows[m->target - before - 1].id);
            return;
        }
        if (page->next) {
            continue_browse(s, page->next);
            return;
        }
    } else if (!page->count && page->next) {
        continue_browse(s, page->next);
        return;
    } else if (page->count) {
        uint32_t id = page->rows[0].id;
        if (m->browse == BROWSE_INDEX) {
            unsigned end = page->count < 5 ? page->count : 5;
            index_page(s, page->rows[end - 1].id);
            return;
        }
        if (m->browse == BROWSE_TITLES) {
            DisplayListRow rows[DISPLAY_LIST_MAX];
            for (unsigned i = 0; i < page->count; i++)
                rows[i] = (DisplayListRow){.article = &page->rows[i]};
            if (!session_display_emit_list(s, DISPLAY_ARTICLE_ROWS,
                                           (DisplayListView){.titles_only = 1}, rows, page->count))
                session_display_unavailable(s);
            return;
        }
        if (m->browse != BROWSE_EXACT || id == m->target) {
            if (m->search_next)
                m->search_next = id > 1 ? id - 1 : 0;
            mmm_ui_read_article(s, id);
            return;
        }
    }
    if (m->search_next)
        m->search_next = 0;
    else if (m->browse == BROWSE_READ && m->browse_root) {
        if (m->descending) {
            mmm_ui_read_article(s, m->root);
            return;
        }
        if (m->unread) {
            mmm_ui_browse(s, BROWSE_READ, 0, m->root + 1, 0, 1);
            return;
        }
        mmm_ui_browse(s, BROWSE_READ, 0, m->root + 1, 0, 0);
        return;
    }
    session_display_menu_or_notice(s, DISPLAY_GUIDE_NOTE_NOT_FOUND, NULL);
}

static void render_article(Session *s, const OperationContent *c, const char *body) {
    if (wani_active(s))
        wani_render_article(s, c);
    else if (big_model_active(s))
        big_model_header(s, c->id, c->at, c->author, c->title);
    else {
        const DisplayListRow row = {
            .id = c->id, .parent = c->parent, .author = c->author, .title = c->title};
        const DisplayMenuView view = {.row = &row, .reading = {.root_id = c->root}};
        session_display_menu_or_notice(s, DISPLAY_NOTE_CONTENT_HEADING, &view);
        if (is_mash(s) && c->parent)
            session_display_menu_or_notice(s, DISPLAY_NOTE_PARENT_HINT, &view);
    }
    if (ktbbs_active(s) && ktbbs_page_article(s, c, body))
        return;
    if (big_model_active(s) && big_model_article_body(s, c, body))
        return;
    session_impl_queue_text(s, body);
    OperationRequest *q = mmm_request(s, 's');
    if (q) {
        q->board = c->board;
        q->number = c->id;
        mmm_submit(s, q, JOB_SEEN);
    }
}

static void render_scanlist(Session *s, const MmmScanList *list) {
    if (!list->custom) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_SCAN_DEFAULT, NULL);
        return;
    }
    session_display_menu_or_notice(s, DISPLAY_GUIDE_SCAN_PERSONAL, NULL);
    if (!list->count)
        session_display_menu_or_notice(s, DISPLAY_GUIDE_SCAN_EMPTY, NULL);
    for (unsigned i = 0; i < list->count; i++) {
        const MmmScanBoard *row = &list->rows[i];
        const DisplayListRow entry = {.number = i + 1, .id = row->board, .title = row->title};
        const DisplayMenuView view = {.row = &entry,
                                      .reading = {.scan_label = row->label,
                                                  .scan_index = row->mode == MMM_SCAN_INDEX,
                                                  .scan_fallback = row->mode == MMM_SCAN_FALLBACK}};
        session_display_menu_or_notice(s, DISPLAY_PERSONAL_SCAN_ROW, &view);
    }
}

static void begin_new(Session *s, const OperationResult *r, const MmmScanList *list) {
    MmmUi *m = mmm_state(s);
    m->new_since = m->sequence_override ? m->session_since : r->since;
    m->new_until = r->until;
    m->stream_at = m->stream_next = m->stream_seen = 0;
    m->scan_custom = !ktbbs_active(s) && list->custom;
    m->scan_count = list->count;
    m->scan_at = 0;
    m->scan_had_match = m->scan_index = 0;
    for (unsigned i = 0; i < list->count; i++) {
        m->scan_boards[i] = list->rows[i].board;
        m->scan_modes[i] = list->rows[i].mode;
    }
    m->screen = NEW_SCREEN;
    m->row_count = 0;
    m->service_next = 0;
    mmm_new_page(s, 0);
}

static void open_news_result(Session *s, const ArticlePage *page) {
    MmmUi *m = mmm_state(s);
    if (page->count)
        mmm_simple_operation(s, 'Z', 5, page->rows[0].id, JOB_OPEN_READ);
    else if (page->next)
        mmm_open_page(s, page->next);
    else if (m->action == OPEN_NEW_OR_INDEX) {
        m->action = OPEN_INDEX;
        mmm_ui_board(s, m->open_board);
    } else
        session_display_menu_or_notice(s, DISPLAY_GUIDE_SCAN_NO_NEWS, NULL);
}

static void result(Session *s, const OperationResult *r, SessionResultView projection, uint64_t now,
                   int cancelled) {
    (void)cancelled;
    MmmUi *m = mmm_state(s);
    MmmJob job = m->job;
    m->job = JOB_NONE;
    if (vs_active(s) && vs_scan_cancelled(s)) {
        mmm_prompt(s);
        return;
    }
    if (job == JOB_NONE && session_topic_result(s, r))
        return;
    if (job == JOB_CONFERENCE) {
        if (r->page.kind == OPERATION_PAGE_CONFERENCE)
            mmm_conference_result(s, &r->page.data.conference);
        else {
            m->conference_automatic = 0;
            session_display_menu_or_notice(s, DISPLAY_GUIDE_CONFERENCE_UNAVAILABLE, NULL);
        }
        mmm_prompt(s);
        return;
    }
    if (r->auth > 0 && projection.status == SESSION_RESULT_OK) {
        mmm_load_preferences(s, r);
        session_display_restore_language(s, r->display_language, &m->language);
        if (big_model_active(s))
            ((BigModelUi *)m)->quiet = r->menu_mode == MEMBER_MENU_EXPERT;
        time_t started = time(NULL);
        m->login_at = started > 0 ? (uint64_t)started : 0;
        if (r->registration.status == REG_ACTIVE)
            session_display_registration(s, &r->registration);
        if (!net_cock_active(s))
            session_display_menu_or_notice(s, DISPLAY_MMM_SIGNED_IN, NULL);
        m->screen = MAIN_SCREEN;
        if (net_cock_active(s))
            net_cock_login(s, r);
        else if (vs_active(s))
            vs_enter(s);
        else if (wwiv_active(s))
            wwiv_enter(s);
        else if (erika_active(s))
            erika_enter(s, r);
        else {
            mmm_menu(s, 1);
            mmm_prompt(s);
        }
        return;
    }
    if (job == JOB_AUTH && r->registration.status != REG_NONE) {
        session_display_registration(s, &r->registration);
        mmm_prompt(s);
        return;
    }
    if (projection.status != SESSION_RESULT_OK) {
        if (job == JOB_TRANSFER)
            s->connection.zmodem_start = 0;
        if (vs_active(s))
            vs_result(s, job, r, projection);
        if (net_cock_active(s))
            net_cock_result(s, job, r, projection);
        if (wwiv_active(s))
            wwiv_result(s, job, r, projection);
        if (erika_active(s)) {
            erika_result(s, job, r, projection);
            if (job == JOB_ERIKA_SCAN_INDEX && s->core.pending)
                return;
        }
        if (job == JOB_STREAM_READ) {
            mmm_prompt(s);
            return;
        }
        if (job == JOB_STREAM_SEEN) {
            m->stream_seen = 0;
            mmm_stream_pause(s);
        }
        if (job == JOB_NAMED || job == JOB_BOARD || job == JOB_UNLOCK || job == JOB_NEW_BEGIN ||
            job == JOB_NEW_PAGE || job == JOB_OPEN_WINDOW) {
            m->continuous = m->stream_paused = m->stream_is_board = m->topics = 0;
        }
        if (job == JOB_OFF)
            session_display_menu_or_notice(s, DISPLAY_GUIDE_SEQUENCER_SAVE_FAILED, NULL);
        switch (job) {
        case JOB_AUTH:
        case JOB_UNLOCK:
            session_display_menu_or_notice(s, DISPLAY_DIALOG_AUTH_DENIED, NULL);
            break;
        case JOB_OFF:
            break;
        case JOB_TRANSFER:
            if (net_cock_active(s))
                session_display_menu_or_notice(s, DISPLAY_TRANSFER_UNAVAILABLE, NULL);
            else
                session_display_menu_or_notice(s, DISPLAY_DIALOG_OPERATION_UNAVAILABLE, NULL);
            break;
        case JOB_WANI_PASSWORD:
            session_display_menu_or_notice(s, DISPLAY_AUTH_PASSWORD_CHANGE_FAILED, NULL);
            break;
        case JOB_WANI_SIGNATURE:
            session_display_menu_or_notice(s, DISPLAY_WANI_SIGNATURE_INSERT_FAILED, NULL);
            break;
        case JOB_MANAGE:
            if (wani_active(s))
                session_display_menu_or_notice(s, DISPLAY_WANI_MANAGE_FAILED, NULL);
            else
                session_display_menu_or_notice(s, DISPLAY_DIALOG_OPERATION_UNAVAILABLE, NULL);
            break;
        case JOB_GAME:
            mmm_door_result(s, r, NULL);
            break;
        default:
            session_display_menu_or_notice(s, DISPLAY_DIALOG_OPERATION_UNAVAILABLE, NULL);
            break;
        }
        mmm_prompt(s);
        return;
    }
    if (r->feedback.ui_profile_saved)
        session_display_menu_or_notice(s, DISPLAY_DIALOG_UI_SAVED, NULL);
    const OperationPage *page = projection.page;
    switch (job) {
    case JOB_AUTH:
        session_display_menu_or_notice(s, DISPLAY_DIALOG_APPLICATION_RECEIVED, NULL);
        break;
    case JOB_BOARDS:
        if (page && page->kind == OPERATION_PAGE_BOARDS) {
            if (wwiv_active(s))
                wwiv_result(s, job, r, projection);
            else if (erika_active(s))
                erika_boards(s, &page->data.boards);
            else if (net_cock_active(s))
                net_cock_boards(s, &page->data.boards);
            else
                render_boards(s, &page->data.boards);
        }
        break;
    case JOB_NAMED:
        if (r->service_number)
            mmm_ui_board(s, r->service_number);
        break;
    case JOB_UNLOCK:
        mmm_ui_board(s, m->board_target);
        break;
    case JOB_BOARD:
        m->board_has_children = r->board_has_children;
        if (r->service_action == '1') {
            m->lock = r->board_grant;
            m->input = INPUT_BOARD_PASSWORD;
        } else if (r->service_action == '7' && !wwiv_active(s))
            mmm_ui_subboards(s, r->board);
        else if (open_new_only(m)) {
            m->open_board = r->board;
            mmm_simple_operation(s, BOARD_NOTE_VIEW, 'C', 0, JOB_OPEN_WINDOW);
        } else {
            snprintf(m->board_title, sizeof(m->board_title), "%.80s", r->service_text);
            m->screen = BOARD_SCREEN;
            m->article = m->root = m->note_parent = m->search_next = 0;
            m->search_responses = 0;
            m->search[0] = 0;
            if (ktbbs_active(s) && ktbbs_board_ready(s))
                break;
            if (wani_active(s) && wani_board_enter(s))
                break;
            if (net_cock_active(s)) {
                net_cock_board(s);
                break;
            }
            if (vs_active(s)) {
                vs_board(s);
                break;
            }
            if (wwiv_active(s)) {
                wwiv_board(s);
                break;
            }
            if (erika_active(s)) {
                erika_board_ready(s);
                break;
            }
            if (m->action == OPEN_POST)
                mmm_ui_prepare_post(s, 0);
            else if (m->action == OPEN_INDEX)
                index_page(s, 0);
            else if (m->action == OPEN_BASE)
                mmm_ui_browse(s, BROWSE_EXACT, 0, m->target, 0, 0);
            else {
                const DisplayListRow row = {.id = r->board, .title = m->board_title};
                const DisplayMenuView heading = {.row = &row};
                if (big_model_active(s))
                    session_display_wrapped_menu(s, DISPLAY_BOARD_ENTER_HEADING, &heading);
                else
                    session_display_menu_or_notice(s, DISPLAY_BOARD_ENTER_HEADING, &heading);
                mmm_menu(s, 1);
            }
        }
        break;
    case JOB_INDEX:
        if (page && page->kind == OPERATION_PAGE_NOTES)
            render_index(s, &page->data.notes);
        break;
    case JOB_BROWSE:
        if (page && page->kind == OPERATION_PAGE_ARTICLES)
            browse_result(s, &page->data.articles);
        break;
    case JOB_WWIV_SETTING:
    case JOB_WWIV_SCAN_BOARDS:
    case JOB_WWIV_TITLES:
    case JOB_WWIV_NEXT:
    case JOB_WWIV_BODY:
    case JOB_WWIV_SEEN:
    case JOB_WWIV_SYSOP_MAIL:
    case JOB_WWIV_ACTIVITY:
        wwiv_result(s, job, r, projection);
        break;
    case JOB_ERIKA_SETTINGS:
    case JOB_ERIKA_INDEX:
    case JOB_ERIKA_SCAN_BOARDS:
    case JOB_ERIKA_SCAN_INDEX:
    case JOB_ERIKA_APPEND_PAGE:
    case JOB_ERIKA_BODY:
    case JOB_ERIKA_SEEN:
    case JOB_ERIKA_ACTIVITY:
    case JOB_ERIKA_SYSOP_MAIL:
        erika_result(s, job, r, projection);
        break;
    case JOB_VS_PAGE:
    case JOB_VS_BODY:
    case JOB_VS_MARK:
    case JOB_VS_SETTING:
    case JOB_VS_LOOKUP:
    case JOB_VS_TOPIC:
        vs_result(s, job, r, projection);
        break;
    case JOB_NET_PAGE:
    case JOB_NET_HEADER:
    case JOB_NET_BODY:
    case JOB_NET_SEEN:
    case JOB_NET_OPERATION:
    case JOB_NET_PEERS:
    case JOB_NET_TOPIC:
    case JOB_NET_DRAFT:
    case JOB_NET_FIND:
    case JOB_NET_DRAFT_SAVE:
        net_cock_result(s, job, r, projection);
        break;
    case JOB_WANI_MODE:
    case JOB_WANI_CONFIG:
    case JOB_WANI_RESOLVE:
    case JOB_WANI_PAGE:
    case JOB_WANI_WINDOW:
    case JOB_WANI_SCAN:
    case JOB_WANI_PERSONAL:
    case JOB_WANI_PASSWORD:
    case JOB_WANI_TOPIC:
    case JOB_WANI_SIGNATURE:
        wani_result(s, job, r, projection);
        break;
    case JOB_BIG_MODEL_DESTINATIONS:
        big_model_destinations(s);
        break;
    case JOB_BIG_MODEL_WINDOW:
        big_model_window(
            s, r->since, r->until,
            page && page->kind == OPERATION_PAGE_MMM_SCANLIST ? &page->data.mmm_scanlist : NULL);
        break;
    case JOB_BIG_MODEL_LIST:
        if (page && page->kind == OPERATION_PAGE_MMM_SCANLIST)
            big_model_scanlist(s, &page->data.mmm_scanlist);
        break;
    case JOB_BIG_MODEL_LIST_SAVE:
        session_display_menu_or_notice(s, DISPLAY_GUIDE_EXPLORATION_SAVED, NULL);
        break;
    case JOB_BIG_MODEL_MENU:
        ((BigModelUi *)m)->quiet = r->service_number == MEMBER_MENU_EXPERT;
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MENU_MODE_SAVED, NULL);
        break;
    case JOB_BIG_MODEL_PASSWORD:
        session_display_menu_or_notice(s, DISPLAY_DIALOG_PASSWORD_CHANGED, NULL);
        break;
    case JOB_BIG_MODEL_PAGE:
        if (page && page->kind == OPERATION_PAGE_ARTICLES)
            big_model_articles(s, &page->data.articles, 0);
        break;
    case JOB_KTBBS_FIND:
        if (page && page->kind == OPERATION_PAGE_ARTICLES)
            ktbbs_render_articles(s, &page->data.articles, 0);
        break;
    case JOB_KTBBS_STATUS:
        if (page && page->kind == OPERATION_PAGE_ARTICLES) {
            const DisplayMenuView view = {.row_count = page->data.articles.total};
            session_display_menu_or_notice(s, DISPLAY_KT_ARTICLE_COUNT, &view);
        }
        break;
    case JOB_READ:
    case JOB_OPEN_READ:
        if (projection.content && projection.content->state == ARTICLE_VISIBLE) {
            const OperationContent *c = projection.content;
            m->root = c->root;
            m->article = c->id;
            m->note_parent = c->parent;
            m->screen = OPEN_SCREEN;
            if (job == JOB_OPEN_READ) {
                m->sequence_read = 1;
                m->search_next = 0;
                m->search_responses = 0;
                m->search[0] = 0;
                m->page_start = 0;
            }
            render_article(s, c, projection.body);
        } else
            session_display_menu_or_notice(s, DISPLAY_GUIDE_NOTE_UNAVAILABLE, NULL);
        break;
    case JOB_PREPARE: {
        uint32_t parent = m->post_parent, board = wwiv_active(s) ? m->note_board : s->core.board;
        mmm_clear_composition(m);
        m->post_parent = parent;
        m->note_board = board;
        m->input = INPUT_TITLE;
        if (vs_active(s))
            vs_result(s, job, r, projection);
        break;
    }
    case JOB_NOTE_DRAFT_STATUS:
        if (r->draft_revision)
            session_display_menu_or_notice(s, DISPLAY_GUIDE_DRAFT_RESUME, NULL);
        else
            session_display_menu_or_notice(s, DISPLAY_GUIDE_DRAFT_EMPTY, NULL);
        break;
    case JOB_NOTE_DRAFT_DROP:
        if (r->draft_revision) {
            OperationRequest *q = mmm_request(s, 'X');
            if (q) {
                q->cursor = r->draft_revision;
                mmm_submit(s, q, JOB_NOTE_DRAFT_DROPPED);
            }
        } else
            session_display_menu_or_notice(s, DISPLAY_GUIDE_DRAFT_MISSING, NULL);
        break;
    case JOB_NOTE_DRAFT_DROPPED:
        session_display_menu_or_notice(s, DISPLAY_GUIDE_DRAFT_REMOVED, NULL);
        break;
    case JOB_NOTE_DRAFT:
        if (r->draft_loaded) {
            mmm_clear_composition(m);
            m->note_board = r->board;
            m->note_draft_revision = r->draft_revision;
            m->post_parent = r->draft_parent;
            strcpy(m->title, r->draft_title);
            strcpy(m->body, r->draft_body);
            m->input = INPUT_EDITOR;
        } else
            session_display_menu_or_notice(s, DISPLAY_GUIDE_DRAFT_EMPTY, NULL);
        break;
    case JOB_NOTE_DRAFT_SAVE:
        m->note_draft_revision = r->draft_revision;
        session_display_menu_or_notice(s, DISPLAY_GUIDE_DRAFT_SAVED, NULL);
        break;
    case JOB_NOTE_CHANGE:
        session_display_menu_or_notice(s, DISPLAY_GUIDE_ARTICLE_UPDATED, NULL);
        break;
    case JOB_MANAGE:
        if (!page || !session_display_activity_page(s, page))
            mmm_manage_result(s, r->text);
        break;
    case JOB_SIGNATURE_EDIT:
        mmm_clear_composition(m);
        strcpy(m->body, r->draft_body);
        m->signature_editing = 1;
        m->input = INPUT_EDITOR;
        break;
    case JOB_SIGNATURE_SAVE:
        mmm_clear_composition(m);
        m->input = INPUT_NONE;
        if (wani_active(s))
            session_display_menu_or_notice(s, DISPLAY_WANI_SIGNATURE_SAVED, NULL);
        else
            session_display_menu_or_notice(s, DISPLAY_GUIDE_SIGNATURE_SAVED, NULL);
        break;
    case JOB_SIGNATURE:
        if (wani_active(s))
            session_display_menu_or_notice(
                s, r->service_number ? DISPLAY_WANI_SIGNATURE_AUTO : DISPLAY_WANI_SIGNATURE_MANUAL,
                NULL);
        else if (r->service_number)
            session_display_menu_or_notice(s, DISPLAY_GUIDE_SIGNATURE_AUTO, NULL);
        else
            session_display_menu_or_notice(s, DISPLAY_GUIDE_SIGNATURE_MANUAL, NULL);
        session_impl_queue_text(s, r->draft_body);
        break;
    case JOB_PFILE_APPEND:
    case JOB_PFILE_MAIL:
        if (projection.content &&
            (projection.content->kind == 2 || projection.content->state == ARTICLE_VISIBLE))
            mmm_pfile_append(s, projection.body, projection.content->size);
        else
            session_display_menu_or_notice(s, DISPLAY_DIALOG_MAIL_UNAVAILABLE, NULL);
        break;
    case JOB_POST: {
        mmm_clear_composition(m);
        m->input = INPUT_NONE;
        const DisplayListRow saved = {.id = s->core.current};
        session_display_menu_or_notice(s, DISPLAY_MMM_POST_SAVED,
                                       &(DisplayMenuView){.row = &saved});
        if (vs_active(s))
            vs_result(s, job, r, projection);
        if (m->screen == INDEX_SCREEN && !ktbbs_active(s) && !big_model_active(s) &&
            !wani_active(s) && !erika_active(s))
            index_page(s, m->page_start);
        break;
    }
    case JOB_MAIL:
        mmm_mail_result(s, r, projection);
        if (wwiv_active(s))
            wwiv_result(s, job, r, projection);
        if (wani_active(s))
            wani_result(s, job, r, projection);
        if (net_cock_active(s))
            net_cock_result(s, job, r, projection);
        if (vs_active(s))
            vs_result(s, job, r, projection);
        break;
    case JOB_MAIL_BATCH:
        mmm_mail_batch_result(s, &r->feedback);
        break;
    case JOB_FILES:
    case JOB_FILE_ADD:
        if (wwiv_active(s))
            wwiv_pds_result(s, job, r, projection);
        else
            mmm_file_result(s, r, page, job == JOB_FILE_ADD);
        if (net_cock_active(s))
            net_cock_result(s, job, r, projection);
        if (vs_active(s))
            vs_result(s, job, r, projection);
        break;
    case JOB_FILE_UNLOCK:
        mmm_file_enter(s, m->requested_path);
        break;
    case JOB_CHAT:
        mmm_chat_result(s, r, now);
        break;
    case JOB_PREF:
        mmm_load_preferences(s, r);
        mmm_settings_summary(s);
        break;
    case JOB_PROFILE:
        mmm_render_profile(s, page);
        break;
    case JOB_GAME:
        mmm_door_result(s, r, page);
        break;
    case JOB_TRANSFER:
        s->connection.zmodem_start = 0;
        if (r->binary_enter) {
            int mode = s->connection.zmodem_receive;
            DisplayScreen ready = mode == ZHOST_RECEIVE_BINARY ? DISPLAY_GUIDE_PERSONAL_BINARY_READY
                                  : mode == ZHOST_SEND_BINARY  ? DISPLAY_GUIDE_PERSONAL_SEND_READY
                                  : mode == ZHOST_RECEIVE_PERSONAL ? DISPLAY_TRANSFER_PERSONAL_READY
                                  : s->connection.zmodem_protocol  ? DISPLAY_TRANSFER_READY
                                  : (mode == 2 || mode == 10) ? DISPLAY_TRANSFER_BATCH_SEND_READY
                                  : (mode == 6 || mode == 11 || mode == 12)
                                      ? DISPLAY_TRANSFER_BATCH_RECEIVE_READY
                                      : DISPLAY_TRANSFER_ZMODEM_READY;
            char text[1024];
            int rendered = session_display_render_transfer(s, ready, NULL, text, sizeof(text));
            s->connection.zmodem = 1;
            session_impl_queue_text(s, rendered ? text
                                                : message_text(m->language, MSG_MENU_UNAVAILABLE));
        }
        break;
    case JOB_SEQUENCE: {
        const DisplayMenuView view = {
            .reading = {.sequence_at = m->sequence_override ? m->session_since : r->since,
                        .session_sequence = m->sequence_override}};
        session_display_menu_or_notice(s, DISPLAY_SCAN_SEQUENCE_NOTICE, &view);
        break;
    }
    case JOB_NEW_BEGIN:
        if (page && page->kind == OPERATION_PAGE_MMM_SCANLIST)
            begin_new(s, r, &page->data.mmm_scanlist);
        break;
    case JOB_NEW_PAGE:
        if (page && page->kind == OPERATION_PAGE_ARTICLES) {
            const ArticlePage *news = &page->data.articles;
            if (m->continuous || m->stream_paused) {
                m->row_count = news->count;
                m->stream_at = 0;
                m->stream_next = news->next;
                for (unsigned i = 0; i < news->count; i++)
                    m->rows[i] = news->rows[i].id;
            } else {
                if (news->count)
                    m->scan_had_match = 1;
                if (!news->count && news->next)
                    mmm_new_page(s, news->next);
                else if (!news->count && m->scan_custom && m->scan_at < m->scan_count &&
                         m->scan_modes[m->scan_at] == MMM_SCAN_FALLBACK && !m->scan_had_match &&
                         !m->scan_index) {
                    m->scan_index = 1;
                    mmm_new_page(s, 0);
                } else if (!news->count && m->scan_custom && m->scan_at + 1 < m->scan_count) {
                    mmm_next_scan_board(s);
                    mmm_new_page(s, 0);
                } else
                    mmm_render_news(s, news);
            }
        }
        break;
    case JOB_OPEN_WINDOW:
        m->new_since = m->sequence_override ? m->session_since : r->since;
        m->new_until = r->until;
        if (m->stream_is_board) {
            m->screen = NEW_SCREEN;
            m->new_since = 0;
            m->scan_custom = 0;
            m->row_count = m->stream_at = m->stream_next = m->stream_seen = 0;
            mmm_new_page(s, 0);
        } else
            mmm_open_page(s, 0);
        break;
    case JOB_OPEN_PAGE:
        if (page && page->kind == OPERATION_PAGE_ARTICLES)
            open_news_result(s, &page->data.articles);
        break;
    case JOB_SCANLIST:
        if (page && page->kind == OPERATION_PAGE_MMM_SCANLIST)
            render_scanlist(s, &page->data.mmm_scanlist);
        break;
    case JOB_SCANLIST_SAVE:
        session_display_menu_or_notice(s, DISPLAY_GUIDE_SCANLIST_SAVED, NULL);
        break;
    case JOB_LABEL:
        session_impl_queue_text(s, r->text);
        break;
    case JOB_NEW_READ:
        if (projection.content && projection.content->state == ARTICLE_VISIBLE) {
            m->sequence_read = 1;
            render_article(s, projection.content, projection.body);
        } else
            session_display_menu_or_notice(s, DISPLAY_GUIDE_NOTE_UNAVAILABLE, NULL);
        break;
    case JOB_STREAM_READ:
        if (projection.content && projection.content->state == ARTICLE_VISIBLE) {
            render_article(s, projection.content, projection.body);
            if (!m->stream_is_board)
                m->sequence_read = 1;
            m->stream_seen = projection.content->id;
            m->stream_seen_board = projection.content->board;
        }
        break;
    case JOB_STREAM_SEEN:
        m->stream_seen = 0;
        break;
    case JOB_OFF:
        if (r->feedback.checkpoint_saved)
            session_core_close(&s->core);
        break;
    default:
        break;
    }
    mmm_prompt(s);
}

static SessionUiSnapshot snapshot(const Session *s) {
    const MmmUi *m = mmm_view(s);
    return (SessionUiSnapshot){
        .language = m->language,
        .menu = 1,
        .hold_input = wwiv_active(s) && wwiv_view(s)->seen_article != 0,
        .secret = m->input == INPUT_PASSWORD || m->input == INPUT_BOARD_PASSWORD ||
                  m->input == INPUT_FILE_PASSWORD || (big_model_active(s) && big_model_secret(s)) ||
                  (wani_active(s) && wani_secret(s)) ||
                  (net_cock_active(s) && net_cock_secret(s)) ||
                  (wwiv_active(s) && wwiv_secret(s)) || (erika_active(s) && erika_secret(s)),
        .editing = (m->input >= INPUT_TITLE && m->input <= INPUT_EDITOR) ||
                   m->input == INPUT_KTBBS_CONFIRM,
        .chatting = m->chatting,
        .chat_pending = m->job == JOB_CHAT,
        .automatic = (vs_active(s) && vs_automatic(s)) || (erika_active(s) && erika_automatic(s))};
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
    if (vs_active(s) && s->core.user)
        vs_enter(s);
    else if (wwiv_active(s) && s->core.user)
        wwiv_enter(s);
    else if (erika_active(s) && s->core.user)
        erika_enter(s, NULL);
    else if (net_cock_active(s) && s->core.user)
        ((NetCockUi *)m)->restore_mode = 1;
    else {
        mmm_menu(s, 1);
        mmm_prompt(s);
    }
}

static int can_leave(const Session *s) {
    const MmmUi *m = mmm_view(s);
    return m->screen == MAIN_SCREEN && m->input == INPUT_NONE && !m->application.step &&
           (!ktbbs_active(s) || ((const KtbbsUi *)s->ui_binding.state)->question == KT_READY) &&
           (!big_model_active(s) || big_model_ready(s)) && (!wani_active(s) || wani_ready(s)) &&
           (!net_cock_active(s) || net_cock_ready(s)) && (!vs_active(s) || vs_ready(s)) &&
           (!wwiv_active(s) || wwiv_ready(s)) && (!erika_active(s) || erika_ready(s));
}

static void cleanup(Session *s, int reason, int notify_revocation) {
    Language language = mmm_view(s)->language;
    if (ktbbs_active(s))
        ktbbs_clear_page(s);
    if (big_model_active(s))
        big_model_clear_page(s);
    OPENSSL_cleanse(mmm_state(s), s->ui_binding.active->state_size);
    mmm_state(s)->language = language;
    if (reason == 1 && notify_revocation)
        session_display_menu_or_notice(s, DISPLAY_DIALOG_SESSION_REVOKED, NULL);
}

static void noop(Session *s) {
    (void)s;
}
static void scan_stop(Session *s) {
    if (vs_active(s))
        vs_scan_stop(s);
    if (erika_active(s)) {
        erika_stop(s);
        mmm_prompt(s);
    }
}
static void refresh_board_list(Session *s) {
    MmmUi *m = mmm_state(s);
    if (ktbbs_active(s))
        ktbbs_clear_page(s);
    if (big_model_active(s))
        big_model_clear_page(s);
    if (wwiv_active(s))
        wwiv_refresh(s);
    if (erika_active(s))
        erika_stop(s);
    if (wani_active(s))
        ((WaniUi *)m)->row_count = 0;
    if (m->screen == NOTES_SCREEN || m->screen == INDEX_SCREEN)
        m->row_count = m->next = 0;
    if (m->screen == NEW_SCREEN)
        m->row_count = 0;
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
    unsigned blocked = (s->connection.door ? NOTICE_DOOR : 0) |
                       (s->connection.zmodem || s->connection.zmodem_start ? NOTICE_TRANSFER : 0) |
                       (s->connection.binary ? NOTICE_BINARY : 0) |
                       (m->input != INPUT_NONE ? NOTICE_INPUT : 0) |
                       (s->core.pending ? NOTICE_PENDING : 0) | (m->chatting ? NOTICE_CHAT : 0) |
                       (m->continuous ? NOTICE_SCAN : 0);
    return (NotificationAudience){s->core.user, blocked, s->core.active, s->core.closing, 1, 0};
}

static void mail_preference(Session *s, uint32_t id, int deny, uint32_t revision) {
    notification_mail_preference(&mmm_state(s)->notifications, s->core.user, id, deny, revision);
}
static void mail_arrived(Session *s, uint32_t id) {
    NotificationAudience audience = mail_audience(s);
    notification_mail_arrived(&mmm_state(s)->notifications, &audience, id);
}
_Static_assert((int)MMM_PFILE_MAX == (int)ZHOST_PERSONAL_MAX, "Personal file limits differ");
static const char *personal_source(const Session *s, size_t *size) {
    const MmmUi *m = mmm_view(s);
    if (!m->binary_size_plus_one)
        return NULL;
    *size = m->binary_size_plus_one - 1;
    return m->pfile;
}
static int personal_receive(Session *s, const char *text, size_t size) {
    MmmUi *m = mmm_state(s);
    int binary = s->connection.zmodem_receive == ZHOST_RECEIVE_BINARY;
    if (!text || size > MMM_PFILE_MAX || (!binary && memchr(text, 0, size)))
        return 0;
    m->binary_size_plus_one = binary ? size + 1 : 0;
    OPENSSL_cleanse(m->pfile, sizeof(m->pfile));
    memcpy(m->pfile, text, size);
    return 1;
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
    if (net_cock_active(s))
        net_cock_transfer_finished(s, ok);
    else if (wwiv_active(s))
        wwiv_transfer_finished(s, ok);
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
        OperationRequest *q = mmm_request(s, 'Z');
        if (q) {
            q->action = 5;
            q->number = m->rows[m->stream_at];
            if (mmm_submit(s, q, JOB_STREAM_READ)) {
                m->stream_at++;
                return;
            }
        }
        mmm_stream_pause(s);
    } else if (m->stream_next)
        mmm_new_page(s, m->stream_next);
    else if (!m->stream_is_board && m->scan_custom && m->scan_at + 1 < m->scan_count) {
        mmm_next_scan_board(s);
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
        (!s->connection.io.drained || s->connection.io.drained(s->connection.io.context)))
        mmm_stream_step(s);
    if (!s->core.pending && m->screen == TALK_SCREEN && m->conference_automatic &&
        (!s->connection.io.drained || s->connection.io.drained(s->connection.io.context)))
        mmm_conference_tick(s);
    if (net_cock_active(s) && !s->core.pending)
        net_cock_tick(s);
    if (vs_active(s) && !s->core.pending)
        vs_tick(s);
    if (wwiv_active(s))
        wwiv_tick(s);
    if (erika_active(s))
        erika_tick(s);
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
           (m->job == JOB_BOARD && open_new_only(m)) || m->job == JOB_STREAM_READ ||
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
        .result = result,                                                                          \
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
    const MmmUi *m = mmm_view(s);
    if (m->screen == NEW_SCREEN && (m->continuous || m->stream_paused))
        return 1;
    return ktbbs_keys(s);
}
static void kt_key_input(Session *s, unsigned char ch) {
    const MmmUi *m = mmm_view(s);
    if (m->screen == NEW_SCREEN && (m->continuous || m->stream_paused)) {
        MmmUi *edit = mmm_state(s);
        if (m->continuous && (ch == 'c' || ch == 'C' || ch == 3))
            mmm_stream_pause(s);
        else if (m->stream_paused && (ch == 'y' || ch == 'Y')) {
            edit->stream_paused = 0;
            edit->continuous = 1;
        } else if (m->stream_paused && (ch == 'n' || ch == 'N' || ch == '0')) {
            edit->stream_paused = 0;
            edit->screen = MAIN_SCREEN;
            mmm_menu(s, 0);
        }
        mmm_prompt(s);
    } else
        ktbbs_key(s, ch);
}
const SessionUiAdapter *session_ui_ktbbs(void) {
    static const SessionUiAdapter adapter =
        NOTES_ADAPTER("ktbbs", sizeof(KtbbsUi), kt_key_mode, kt_key_input, ktbbs_help);
    return &adapter;
}
const SessionUiAdapter *session_ui_big_model(void) {
    static const SessionUiAdapter adapter = NOTES_ADAPTER(
        "big-model", sizeof(BigModelUi), big_model_keys, big_model_key, big_model_help);
    return &adapter;
}
const SessionUiAdapter *session_ui_wani_bbs(void) {
    static const SessionUiAdapter adapter =
        NOTES_ADAPTER("wani-bbs", sizeof(WaniUi), NULL, NULL, wani_help);
    return &adapter;
}
const SessionUiAdapter *session_ui_net_cock(void) {
    static const SessionUiAdapter adapter =
        NOTES_ADAPTER("net-cock", sizeof(NetCockUi), net_cock_keys, net_cock_key, net_cock_help);
    return &adapter;
}
const SessionUiAdapter *session_ui_vs(void) {
    static const SessionUiAdapter adapter = NOTES_ADAPTER("vs", sizeof(VsUi), NULL, NULL, vs_help);
    return &adapter;
}
const SessionUiAdapter *session_ui_wwiv(void) {
    static const SessionUiAdapter adapter =
        NOTES_ADAPTER("wwiv", sizeof(WwivUi), NULL, NULL, wwiv_help);
    return &adapter;
}

const SessionUiAdapter *session_ui_erika_k(void) {
    static const SessionUiAdapter adapter =
        NOTES_ADAPTER("erika-k", sizeof(ErikaUi), NULL, NULL, erika_help);
    return &adapter;
}
#undef NOTES_ADAPTER
