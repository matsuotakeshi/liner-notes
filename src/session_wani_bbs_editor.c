/* WANI commands operate on the session's temporary file. Common editor
 * operations own validation, undo and all changes to the draft. */
#include "session_wani_bbs.h"
#include "editor_core.h"
#include <openssl/crypto.h>
#include <string.h>

int wani_store_personal(Session *s, const char *body, size_t size) {
    MmmUi *m = &wani(s)->common;
    if (!mmm_pfile_replace(m, body, size)) {
        session_display_menu_or_notice(s, DISPLAY_WANI_PERSONAL_LIMIT, NULL);
        return 0;
    }
    session_display_menu_or_notice(s, DISPLAY_WANI_PERSONAL_REPLACED, NULL);
    return 1;
}

/* Quote complete lines before changing the draft. The length check leaves
 * space for the prefix, CRLF and the final terminator. */
static int quote_personal(const char *personal, char *quoted, size_t capacity) {
    size_t size = strlen(personal);
    size_t cursor = 0;
    size_t used = 0;
    EditorSpan line;
    int next;
    while ((next = editor_next_line(personal, size, &cursor, &line)) > 0) {
        if (line.size + 4 >= capacity - used) {
            return 0;
        }
        memcpy(quoted + used, "> ", 2);
        used += 2;
        memcpy(quoted + used, line.text, line.size);
        used += line.size;
        memcpy(quoted + used, "\r\n", 2);
        used += 2;
    }
    quoted[used] = 0;
    return next == 0;
}

static int insert_personal(EditorDocument *document, const char *personal, int quote) {
    if (!*personal) {
        return 0;
    }
    if (!quote) {
        return editor_apply(document, EDITOR_APPEND_BLOCK, 0, 0, personal) == EDITOR_OK;
    }
    char quoted[2 * MMM_PFILE_MAX + 1];
    int ok = quote_personal(personal, quoted, sizeof(quoted)) &&
             editor_apply(document, EDITOR_APPEND_BLOCK, 0, 0, quoted) == EDITOR_OK;
    OPENSSL_cleanse(quoted, sizeof(quoted));
    return ok;
}

/* Only the directory listing advertises the limit to custom templates. */
static void personal_size(Session *s, int details) {
    const DisplayListRow row = {.size = (uint32_t)strlen(wani_view(s)->common.pfile)};
    const DisplayMenuView view = {
        .row = &row, .list = {.details = details, .size_limit = details ? MMM_PFILE_MAX : 0}};
    session_display_menu_or_notice(s, DISPLAY_WANI_PERSONAL_SIZE, &view);
}

/* Case is significant here. Leave other input intact for the shared editor. */
static int personal_editor_command(Session *s, EditorDocument *document, const char *text) {
    MmmUi *m = &wani(s)->common;
    if (!strcmp(text, "S")) {
        wani_store_personal(s, m->body, strlen(m->body));
        return 1;
    }
    if (!strcmp(text, "K")) {
        wani_store_personal(s, "", 0);
        return 1;
    }
    if (!strcmp(text, "F")) {
        personal_size(s, 0);
        return 1;
    }
    if (!strcmp(text, "R") || !strcmp(text, "Y")) {
        if (!insert_personal(document, m->pfile, *text == 'Y')) {
            session_display_menu_or_notice(s, DISPLAY_WANI_PERSONAL_INSERT_ERROR, NULL);
        }
        return 1;
    }
    return 0;
}

static int editor_command(Session *s, char *text) {
    MmmUi *m = &wani(s)->common;
    EditorDocument d = mmm_editor_document(m);
    if (wani(s)->editor_cancel) {
        wani(s)->editor_cancel = 0;
        if (wani_equal(text, "y")) {
            mmm_ui_editor(s, "q");
        }
        return 1;
    }
    if (!strcmp(text, "?")) {
        const DisplayMenuView view = {.editor_draft = !m->pfile_editing && !m->signature_editing};
        session_display_menu_or_notice(s, DISPLAY_EDITOR_HELP, &view);
        return 1;
    }
    if (wani_equal(text, "Q")) {
        wani(s)->editor_cancel = 1;
        return 1;
    }
    if (!strcmp(text, "N")) {
        if (editor_remove_blank_lines(&d) != EDITOR_OK) {
            mmm_bad_service_command(s);
        }
        return 1;
    }
    if (!strcmp(text, "X")) {
        mmm_simple_operation(s, BOARD_NOTE_VIEW, 'g', 0, JOB_WANI_SIGNATURE);
        return 1;
    }
    if (personal_editor_command(s, &d, text)) {
        return 1;
    }
    if (*text == 'E' || (*text && strchr("AUIDLPWQ", *text))) {
        *text = *text == 'E' ? 'r' : (char)(*text - 'A' + 'a');
    }
    return 0;
}

int wani_editor_line(Session *s, char *line) {
    WaniUi *u = wani(s);
    MmmUi *m = &u->common;
    if (m->input == INPUT_TITLE && u->returning) {
        u->returning = 0;
        if (!*line) {
            mmm_ui_editor(s, u->reply_title);
            return 1;
        }
    }
    if (m->input == INPUT_BODY && !strcmp(line, "\004")) {
        m->input = INPUT_EDITOR;
        return 1;
    }
    if (m->input == INPUT_EDITOR) {
        return editor_command(s, line);
    }
    return 0;
}

int wani_personal_command(Session *s, const WaniCommand *c) {
    MmmUi *m = &wani(s)->common;
    const char *word = c->word;
    char *arg = c->argument;
    if (wani_equal(word, "draft")) {
        mmm_ui_note_draft_command(s, arg);
        return 1;
    }
    if (wani_equal(word, "type") && !*arg) {
        session_impl_queue_text(s, m->pfile);
        session_impl_queue_text(s, "\r\n");
        return 1;
    }
    if (wani_equal(word, "files") && !*arg) {
        personal_size(s, 1);
        return 1;
    }
    if (wani_equal(word, "edit") && !*arg) {
        mmm_pfile_edit(m);
        return 1;
    }
    if (wani_equal(word, "pfile")) {
        WaniCommand option = wani_command(arg);
        if (!strcmp(option.word, "-b")) {
            mmm_pfile_receive(s, option.argument);
        } else {
            mmm_bad_service_command(s);
        }
        return 1;
    }
    return 0;
}
