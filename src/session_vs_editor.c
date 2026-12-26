/* VS interprets slash commands and confirmation keys. Editor Core owns
 * mutations and undo. Save, cancel and append use the shared MMM workflow. */
#include "session_vs.h"
#include "editor_view.h"
#include <string.h>

static void editor_menu(Session *s, int submit) {
    session_display_menu_or_notice(s, submit ? DISPLAY_EDITOR_CONFIRM : DISPLAY_EDITOR_HELP, NULL);
}

static void edit_list(Session *s, const EditorDocument *document, int numbered) {
    EditorInfo info;
    if (editor_inspect(document, &info) != EDITOR_OK || !info.lines) {
        return;
    }
    (void)editor_view_write_lines(document, 1, info.lines, numbered, session_queue_text_callback,
                                  s);
}

static void edit_row(Session *s, VsUi *u, EditorDocument *document, VsEditInput edit) {
    MmmUi *m = &u->common;
    EditorInfo bounds;
    uint32_t row = m->insert_at ? m->insert_at : 1;
    if (editor_inspect(document, &bounds) != EDITOR_OK ||
        (*edit.parameter && !mmm_number(edit.parameter, &row))) {
        mmm_bad_service_command(s);
    } else if (edit.action == VS_EDIT_INSERT && row <= bounds.lines + 1) {
        m->insert_at = row;
        m->input = INPUT_BODY;
    } else if (edit.action == VS_EDIT_REPLACE && row <= bounds.lines) {
        u->edit_line = (int)row;
        u->input = VS_EDITOR_REPLACE;
    } else if (edit.action == VS_EDIT_DELETE &&
               editor_apply(document, EDITOR_DELETE, row, row, NULL) == EDITOR_OK) {
        m->insert_at = row;
    } else {
        mmm_bad_service_command(s);
    }
}

static void apply_edit(Session *s, VsUi *u, EditorDocument *document, VsEditInput edit) {
    MmmUi *m = &u->common;
    /* Explicit help renders with the original prompt. Listings and unknown
     * slash commands temporarily use the editor prompt, even on output failure. */
    int confirming = u->input == VS_EDITOR_MENU;
    MmmPrompt previous = m->input;
    if (!confirming) {
        m->input = INPUT_EDITOR;
    }
    switch (edit.action) {
    case VS_EDIT_HELP:
        m->input = previous;
        editor_menu(s, 0);
        return;
    case VS_EDIT_MENU:
        u->input = VS_EDITOR_MENU;
        editor_menu(s, 1);
        return;
    case VS_EDIT_SAVE:
    case VS_EDIT_CANCEL:
    case VS_EDIT_APPEND:
        if (confirming) {
            u->input = VS_IDLE;
        }
        if (edit.action == VS_EDIT_CANCEL) {
            u->posting = 0;
            mmm_ui_editor(s, "q");
        } else {
            mmm_ui_editor(s, edit.action == VS_EDIT_SAVE ? "w" : "u");
        }
        return;
    case VS_EDIT_TITLE:
        if (editor_apply(document, EDITOR_SET_TITLE, 0, 0, edit.parameter) != EDITOR_OK) {
            mmm_bad_service_command(s);
        }
        return;
    case VS_EDIT_CLEAR:
        if (editor_apply(document, EDITOR_CLEAR, 0, 0, NULL) == EDITOR_OK) {
            m->insert_at = 1;
        } else {
            mmm_bad_service_command(s);
        }
        return;
    case VS_EDIT_INSERT:
    case VS_EDIT_REPLACE:
    case VS_EDIT_DELETE:
        edit_row(s, u, document, edit);
        return;
    case VS_EDIT_LIST:
    case VS_EDIT_NUMBERED:
        edit_list(s, document, edit.action == VS_EDIT_NUMBERED);
        break;
    default:
        editor_menu(s, 0);
        break;
    }
    m->input = previous;
}

int vs_editor(Session *s, char *line) {
    VsUi *u = s->ui_binding.state;
    MmmUi *m = &u->common;
    if (m->input == INPUT_TITLE) {
        return 0;
    }
    if (m->input == INPUT_EDITOR && u->input == VS_IDLE && !strcmp(line, "q")) {
        u->posting = 0;
        return 0;
    }
    EditorDocument document = mmm_editor_document(m);
    if (u->input == VS_EDITOR_REPLACE) {
        if (editor_apply(&document, EDITOR_REPLACE, (uint32_t)u->edit_line, 0, line) != EDITOR_OK) {
            mmm_bad_service_command(s);
        }
        u->input = VS_IDLE;
        return 1;
    }
    VsEditInput edit = vs_edit_parse(line, u->input == VS_EDITOR_MENU);
    if (edit.action == VS_EDIT_TEXT) {
        return 0;
    }
    if (u->input == VS_EDITOR_MENU && edit.action == VS_EDIT_INVALID) {
        mmm_bad_service_command(s);
        return 1;
    }
    apply_edit(s, u, &document, edit);
    return 1;
}
