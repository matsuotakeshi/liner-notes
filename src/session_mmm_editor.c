/** @file
 * @brief Translate editor input and route compositions for the MMM family.
 *
 * The session owns the working text. Editor Core handles edits and undo.
 * Requests are submitted through the normal session path.
 */
#include "session_mmm_internal.h"
#include "session_erika_k.h"
#include "session_net_cock.h"
#include "session_vs.h"
#include "session_wani_bbs.h"
#include "session_wwiv.h"
#include "editor_core.h"
#include "editor_view.h"
#include "mmm_input.h"
#include <openssl/crypto.h>
#include <stdlib.h>
#include <string.h>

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

int mmm_restore_note_draft(MmmUi *m, const OperationResult *r) {
    if (!r->draft_loaded) {
        return 0;
    }
    mmm_clear_composition(m);
    m->note_board = r->board;
    m->note_draft_revision = r->draft_revision;
    m->post_parent = r->draft_parent;
    strcpy(m->title, r->draft_title);
    strcpy(m->body, r->draft_body);
    m->input = INPUT_EDITOR;
    return 1;
}

static void editing_help(Session *s) {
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

static void compose_line(Session *s, EditorDocument *d, const char *text) {
    MmmUi *m = mmm_state(s);
    if (m->input == INPUT_TITLE) {
        if (editor_apply(d, EDITOR_SET_TITLE, 0, 0, text) == EDITOR_OK) {
            m->input = INPUT_BODY;
            m->insert_at = 1;
            m->numbered = 0;
        } else {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_TITLE_LIMIT, NULL);
        }
        return;
    }
    if (m->input == INPUT_BODY) {
        if (!strcmp(text, ktbbs_active(s) ? "//" : ".")) {
            m->input = INPUT_EDITOR;
        } else if (editor_apply(d, EDITOR_INSERT, m->insert_at, 0, text) == EDITOR_OK) {
            m->insert_at++;
        } else {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_BODY_LIMIT, NULL);
        }
        if (m->input == INPUT_BODY && m->numbered) {
            const DisplayListRow line = {.number = m->insert_at};
            session_display_menu_or_notice(s, DISPLAY_EDITOR_NEXT_LINE,
                                           &(DisplayMenuView){.row = &line});
        }
        return;
    }
}

static void write_signature(Session *s) {
    MmmUi *m = mmm_state(s);
    if (strlen(m->body) > MMM_SIGNATURE_MAX) {
        if (wani_active(s)) {
            session_display_menu_or_notice(s, DISPLAY_WANI_SIGNATURE_LIMIT, NULL);
        } else {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_SIGNATURE_LIMIT, NULL);
        }
        return;
    }
    OperationRequest *q = mmm_request(s, BOARD_NOTE_VIEW);
    if (q) {
        q->action = 'G';
        q->scope = 'g';
        strcpy(q->body, m->body);
        mmm_submit(s, q, JOB_SIGNATURE_SAVE);
    }
}

int mmm_pfile_replace(MmmUi *m, const char *data, size_t size) {
    if (size > MMM_PFILE_MAX || (size && !data)) {
        return 0;
    }
    OPENSSL_cleanse(m->pfile, sizeof(m->pfile));
    if (size) {
        memcpy(m->pfile, data, size);
    }
    return 1;
}

void mmm_pfile_edit(MmmUi *m) {
    mmm_clear_composition(m);
    strcpy(m->body, m->pfile);
    m->pfile_editing = 1;
    m->input = INPUT_EDITOR;
}

static void write_personal(Session *s) {
    MmmUi *m = mmm_state(s);
    size_t size = strlen(m->body);
    if (size > MMM_PFILE_MAX) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_FULL, NULL);
        return;
    }
    mmm_pfile_replace(m, NULL, 0);
    mmm_pfile_append(s, m->body, size);
    mmm_clear_composition(m);
    m->input = INPUT_NONE;
}

/* Apply attachment changes to the selected mail draft without resending its text. */
static void mail_edit(Session *s, char action, uint32_t attachment, int detach) {
    MmmUi *m = mmm_state(s);
    OperationRequest *q = mmm_request(s, 'm');
    if (!q) {
        return;
    }
    q->action = action;
    q->mail_attachments = m->attachments;
    if (action == 'A') {
        q->number = attachment;
        q->cursor = detach;
    } else {
        q->number = m->mail_to;
        q->cursor = m->mail_parent;
        q->mail_revision = m->mail_revision;
        q->append_signature = action == 'S';
        strcpy(q->title, m->title);
        strcpy(q->body, m->body);
    }
    mmm_submit(s, q, JOB_MAIL);
}

static void write_note(Session *s, int draft) {
    MmmUi *m = mmm_state(s);
    OperationRequest *q = mmm_request(s, draft ? 'w' : 'P');
    if (!q) {
        return;
    }
    q->board = m->note_board;
    q->number = m->post_parent;
    if (draft) {
        q->cursor = m->note_draft_revision;
    } else {
        q->append_signature = m->post_parent != 0;
        if (wwiv_active(s)) {
            q->role_board = s->core.board;
        }
    }
    strcpy(q->title, m->title);
    strcpy(q->body, m->body);
    mmm_submit(s, q, draft ? JOB_NOTE_DRAFT_SAVE : JOB_POST);
}

static void write_sysop_mail(Session *s, MmmJob job) {
    MmmUi *m = mmm_state(s);
    if (!*m->body) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_BODY_REQUIRED, NULL);
        return;
    }
    OperationRequest *q = mmm_request(s, '?');
    if (q) {
        q->action = 'M';
        strcpy(q->title, m->title);
        strcpy(q->body, m->body);
        mmm_submit(s, q, job);
    }
}

static void write_composition(Session *s) {
    MmmUi *m = mmm_state(s);
    if (wwiv_active(s) && wwiv_view(s)->sysop_mail) {
        write_sysop_mail(s, JOB_WWIV_SYSOP_MAIL);
    } else if (erika_active(s) && erika_view(s)->sysop_mail) {
        write_sysop_mail(s, JOB_ERIKA_SYSOP_MAIL);
    } else if (m->signature_editing) {
        write_signature(s);
    } else if (m->pfile_editing) {
        write_personal(s);
    } else if (!*m->body) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_BODY_REQUIRED, NULL);
    } else if (m->mail_to) {
        mail_edit(s, 'S', 0, 0);
    } else {
        write_note(s, 0);
    }
}

static void import_personal(Session *s, EditorDocument *d) {
    MmmUi *m = mmm_state(s);
    if (m->binary_size_plus_one) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_BINARY, NULL);
        return;
    }
    if (!*m->pfile || editor_apply(d, EDITOR_APPEND_BLOCK, 0, 0, m->pfile) != EDITOR_OK) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_IMPORT_FAILED, NULL);
    } else {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_IMPORTED, NULL);
    }
}

static void edit_range(Session *s, EditorDocument *d, char *text, uint32_t lines) {
    uint32_t first;
    uint32_t last;
    int except;
    const char *tail;
    if (!mmm_range(text + 1, lines, &first, &last, &except, &tail) || (text[0] != 'r' && *tail)) {
        editing_help(s);
        return;
    }
    if (text[0] == 'd' || text[0] == 'r') {
        char *needle = NULL;
        char *replacement = NULL;
        if (text[0] == 'r') {
            needle = (char *)tail;
            replacement = strchr(needle, ' ');
            if (!replacement || !*needle) {
                editing_help(s);
                return;
            }
            *replacement++ = 0;
        }
        if (editor_transform(d, first, last, except, needle, replacement) != EDITOR_OK) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_EDIT_FAILED, NULL);
        }
        return;
    }
    if (except) {
        editing_help(s);
        return;
    }
    char *out = malloc(CONTENT_DISPLAY);
    if (!out) {
        return;
    }
    if (editor_view_lines(d, first, last, text[0] == 'l', out, CONTENT_DISPLAY) == EDITOR_VIEW_OK) {
        session_impl_queue_text(s, out);
    }
    OPENSSL_cleanse(out, CONTENT_DISPLAY);
    free(out);
}

static void edit_lines(Session *s, EditorDocument *d, char *text) {
    MmmUi *m = mmm_state(s);
    EditorInfo info;
    if (editor_inspect(d, &info) != EDITOR_OK) {
        return;
    }
    if (!strcmp(text, "a") || !strcmp(text, "u")) {
        m->numbered = text[0] == 'a';
        m->insert_at = info.lines + 1;
        m->input = INPUT_BODY;
        return;
    }
    if (text[0] == 'i') {
        const char *number = text + 1;
        while (*number == ' ' || *number == '\t') {
            number++;
        }
        if (!*number) {
            m->insert_at = info.lines + 1;
        }
        if ((!*number || mmm_number(number, &m->insert_at)) && m->insert_at <= info.lines + 1) {
            m->numbered = 0;
            m->input = INPUT_BODY;
            return;
        }
    } else if (*text && strchr("lpdr", text[0])) {
        edit_range(s, d, text, info.lines);
        return;
    }
    editing_help(s);
}

void mmm_ui_editor(Session *s, char *text) {
    MmmUi *m = mmm_state(s);
    EditorDocument d = document(m);
    if (m->input == INPUT_TITLE || m->input == INPUT_BODY) {
        compose_line(s, &d, text);
    } else if (!strcmp(text, "w")) {
        write_composition(s);
    } else if (!strcmp(text, "q")) {
        mmm_clear_composition(m);
        m->input = INPUT_NONE;
    } else if (!strcmp(text, "g") && !m->pfile_editing) {
        import_personal(s, &d);
    } else if (!m->pfile_editing && !m->signature_editing && !m->mail_to && !strcmp(text, "s")) {
        write_note(s, 1);
    } else if (m->mail_to && !strcmp(text, "s")) {
        mail_edit(s, 'W', 0, 0);
    } else if (m->mail_to && (!strncmp(text, "attach ", 7) || !strncmp(text, "detach ", 7))) {
        uint32_t id;
        if (!mmm_number(text + 7, &id)) {
            editing_help(s);
            return;
        }
        mail_edit(s, 'A', id, text[0] == 'd');
    } else {
        edit_lines(s, &d, text);
    }
}

/* Each adapter can consume or translate a line before the shared editor. */
void mmm_editor_line(Session *s, char *text) {
    MmmUi *m = mmm_state(s);
    if (wani_active(s) && wani_editor_line(s, &text)) {
        return;
    }
    if (net_cock_active(s) && net_cock_editor(s, text)) {
        return;
    }
    if (vs_active(s) && vs_editor(s, text)) {
        return;
    }
    if (wwiv_active(s) && wwiv_editor(s, text)) {
        return;
    }
    if (!ktbbs_active(s) || !ktbbs_editor_line(s, &text)) {
        MmmPrompt previous = m->input;
        mmm_ui_editor(s, text);
        if (net_cock_active(s) && previous == INPUT_BODY && m->input == INPUT_EDITOR) {
            net_cock_write_menu(s);
        }
        if (ktbbs_active(s) && previous == INPUT_TITLE && m->input == INPUT_BODY) {
            m->input = INPUT_KTBBS_CONFIRM;
        }
    }
}
