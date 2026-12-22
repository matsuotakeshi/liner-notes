#define _POSIX_C_SOURCE 200809L
#include "editor_core.h"
#include "editor_commands.h"
#include "editor_view.h"
#include "app_limits.h"
#include "vault_types.h"
#include "session_internal.h"
#include "session_display.h"
#include "chat.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

enum { EDITOR_QUIET_MS = 3000 };

static EditorDocument editor_document(Session *s) {
    return (EditorDocument){rtbbs(s)->editor.draft.title, rtbbs(s)->editor.draft.body,
                            rtbbs(s)->editor.undo_title, rtbbs(s)->editor.undo_body,
                            &rtbbs(s)->editor.undo_available};
}

void session_impl_undo_clear(Session *s) {
    EditorDocument d = editor_document(s);
    editor_discard_undo(&d);
}

EditorOutcome session_impl_edit_apply(Session *s, EditorOperation op, uint32_t first, uint32_t last,
                                      const char *text) {
    EditorDocument d = editor_document(s);
    return editor_apply(&d, op, first, last, text);
}

static void editor_error(Session *s, EditorOutcome result) {
    session_impl_emit(s, result == EDITOR_NO_UNDO         ? "ERR no undo\r\n"
                         : result == EDITOR_TITLE_INVALID ? "ERR title 1..80 bytes, no controls\r\n"
                         : result == EDITOR_CONTROL       ? "ERR control character\r\n"
                         : result == EDITOR_LIMIT
                             ? "ERR body limit 262144 bytes; cancel or finish\r\n"
                             : "ERR draft line\r\n");
}

static int editor_view_write(void *context, const char *text) {
    Session *s = context;
    session_impl_queue_text(s, text);
    return s->core.active;
}

static int edit_draft(Session *s, const char *line) {
    DraftCommand command = editor_draft_command(line);
    if (command.kind == DRAFT_UNHANDLED) {
        return 0;
    }
    if (command.kind == DRAFT_INVALID) {
        session_impl_emit(s, "ERR draft line\r\n");
        return 1;
    }
    EditorDocument d = editor_document(s);
    if (command.kind == DRAFT_LINES) {
        char *out = malloc(CONTENT_DISPLAY);
        if (!out) {
            session_impl_emit(s, "ERR board busy\r\n");
            return 1;
        }
        if (editor_view_draft(&d, out, CONTENT_DISPLAY) == EDITOR_VIEW_OK) {
            session_impl_emit(s, out);
        } else {
            editor_error(s, EDITOR_INVALID);
        }
        free(out);
        return 1;
    }
    EditorOutcome result =
        editor_apply(&d, command.operation, command.line, command.line, command.text);
    if (result != EDITOR_OK) {
        editor_error(s, result);
    } else {
        session_impl_emit(s, command.operation == EDITOR_UNDO        ? "DRAFT UNDONE\r\n"
                             : command.operation == EDITOR_SET_TITLE ? "DRAFT TITLE CHANGED\r\n"
                             : command.operation == EDITOR_INSERT    ? "DRAFT LINE INSERTED\r\n"
                             : command.operation == EDITOR_REPLACE   ? "DRAFT LINE REPLACED\r\n"
                                                                     : "DRAFT LINE DELETED\r\n");
    }
    return 1;
}

unsigned session_impl_editor_count(const Session *s) {
    EditorDocument d = {
        (char *)rtbbs_const(s)->editor.draft.title, (char *)rtbbs_const(s)->editor.draft.body,
        (char *)rtbbs_const(s)->editor.undo_title, (char *)rtbbs_const(s)->editor.undo_body,
        (int *)&rtbbs_const(s)->editor.undo_available};
    EditorInfo info;
    return editor_inspect(&d, &info) == EDITOR_OK ? info.lines : 0;
}

static void editor_notice(Session *s, DisplayScreen screen, const char *en, const char *ja) {
    if (session_rtbbs_display_available(s)) {
        session_display_menu_or_notice(s, screen, NULL);
    } else {
        session_impl_queue_text(s, rtbbs(s)->presentation.ui.language == LANGUAGE_JA ? ja : en);
    }
}

static void editor_mode_notice(Session *s) {
    const int line = rtbbs(s)->editor.editor_line;
    if (!session_rtbbs_display_available(s) ||
        !session_display_emit(s, line ? DISPLAY_EDITOR_MODE_LINE : DISPLAY_EDITOR_MODE_BETA)) {
        session_impl_queue_text(
            s, ui_text(&rtbbs(s)->presentation.ui, line ? MSG_EDITOR_LINE : MSG_EDITOR_BETA));
    }
}

static void preview_attachments(Session *s) {
    const MailAttachments *attachments = &rtbbs(s)->editor.draft.mail_attachments;
    for (unsigned i = 0; i < attachments->count; i++) {
        const DisplayListRow row = {.id = attachments->ids[i]};
        if (session_rtbbs_display_available(s) &&
            session_display_emit_menu(s, DISPLAY_RTBBS_MAIL_ATTACHED,
                                      &(DisplayMenuView){.row = &row})) {
            continue;
        }
        char text[256];
        snprintf(text, sizeof(text),
                 rtbbs(s)->presentation.ui.enabled
                     ? ui_text(&rtbbs(s)->presentation.ui, MSG_MAIL_ATTACHMENT_SET)
                     : "MAIL ATTACHMENT %u\r\n",
                 row.id);
        session_impl_queue_text(s, text);
    }
}

void session_editor_activate(SessionEditor *editor) {
    editor->editing = 1;
    editor->editor_input = RT_EDITOR_IDLE;
    editor->editor_at = 1;
}

void session_editor_deactivate(SessionEditor *editor) {
    editor->editing = 0;
    editor->editor_upload = 0;
    editor->editor_confirm = 0;
    editor->editor_upload_question = 0;
}

static void finish_editing(Session *s) {
    session_editor_deactivate(&rtbbs(s)->editor);
    session_impl_undo_clear(s);
}

int session_impl_editor_mode_command(Session *s, char *line) {
    if (!strcmp(line, "EDITOR LINE") || !strcmp(line, "EDITOR BETA")) {
        rtbbs(s)->editor.editor_line = !strcmp(line, "EDITOR LINE");
        rtbbs(s)->editor.editor_input = RT_EDITOR_IDLE;
        rtbbs(s)->editor.editor_at = 1;
        editor_mode_notice(s);
        return 1;
    }

    return 0;
}

int session_impl_draft_command(Session *s, char *line) {
    if (!strcmp(line, "DRAFT") || !strcmp(line, "RESUME") || !strncmp(line, "DRAFT DELETE ", 13)) {
        if (!s->core.user) {
            session_impl_emit(s, "ERR login required\r\n");
            return 1;
        }
        BoardRequest q = {0};
        q.op = !strcmp(line, "DRAFT") ? 'd' : !strcmp(line, "RESUME") ? 'o' : 'X';
        if (q.op == 'X' && !session_impl_audit_number(line + 13, &q.cursor)) {
            session_impl_emit(s, "ERR draft revision\r\n");
            return 1;
        }
        session_impl_submit(s, &q);
        return 1;
    }

    return 0;
}

int session_impl_buffer_result(Session *s, const BoardResult *completion, uint64_t now) {
    (void)now;
    if (completion->service_action == '8') {
        memset(&rtbbs(s)->editor.draft, 0, sizeof(rtbbs(s)->editor.draft));
        session_impl_undo_clear(s);
        rtbbs(s)->editor.draft.op = ')';
        rtbbs(s)->editor.draft.action = completion->service_number == 1 ? 'B' : 'C';
        strcpy(rtbbs(s)->editor.draft.body, completion->draft_body);
        session_editor_activate(&rtbbs(s)->editor);
    }
    if (completion->service_action == '9') {
        if (!rtbbs(s)->editor.editing ||
            session_impl_edit_apply(s, EDITOR_APPEND_BLOCK, 0, 0, completion->draft_body) !=
                EDITOR_OK) {
            session_impl_emit(s, "ERR body limit 262144 bytes; cancel or finish\r\n");
        } else {
            session_impl_emit(s, "BUFFER IMPORTED\r\n");
        }
        session_impl_prompt(s);
        return 1;
    }
    if (completion->service_action == '0' && completion->service_number) {
        finish_editing(s);
        memset(&rtbbs(s)->editor.draft, 0, sizeof(rtbbs(s)->editor.draft));
    }

    return 0;
}

int session_impl_board_editor_result(Session *s, const BoardResult *completion, uint64_t now) {
    (void)now;
    if (completion->service_action == '4' || completion->service_action == '6') {
        memset(&rtbbs(s)->editor.draft, 0, sizeof(rtbbs(s)->editor.draft));
        rtbbs(s)->editor.draft_revision = 0;
        session_impl_undo_clear(s);
        rtbbs(s)->editor.draft.op = completion->service_action == '4' ? '(' : 'P';
        rtbbs(s)->editor.draft.action = 'W';
        rtbbs(s)->editor.draft.number =
            completion->service_action == '4' ? completion->service_number : 0;
        strcpy(rtbbs(s)->editor.draft.body, completion->draft_body);
        strcpy(rtbbs(s)->editor.draft.title, completion->draft_title);
        session_editor_activate(&rtbbs(s)->editor);
    }
    if (completion->service_action == '5') {
        rtbbs(s)->editor.editing = !completion->service_number;
        if (!rtbbs(s)->editor.editing) {
            memset(&rtbbs(s)->editor.draft, 0, sizeof(rtbbs(s)->editor.draft));
            session_impl_undo_clear(s);
        }
    }

    return 0;
}

int session_impl_editor_preinput(Session *s, char **input, char *scratch) {
    char *line = *input;
    if (rtbbs(s)->editor.editing && rtbbs(s)->conversation.memo_input) {
        rtbbs(s)->conversation.memo_input = 0;
        if (!strcmp(line, "/CANCEL")) {
            return 1;
        }
        BoardRequest q = {0};
        q.op = '&';
        q.action = 'M';
        if (strlen(line) > 80 || !session_impl_safe_text(line)) {
            session_impl_emit(s, "ERR memo\r\n");
            return 1;
        }
        strcpy(q.body, line);
        session_impl_submit(s, &q);
        rtbbs(s)->conversation.chat_pending = s->core.pending;
        return 1;
    }
    if (rtbbs(s)->editor.editing && rtbbs(s)->editor.editor_line &&
        !rtbbs(s)->editor.editor_input && !strcmp(line, "\\")) {
        rtbbs(s)->conversation.memo_input = 1;
        editor_notice(s, DISPLAY_EDITOR_MEMO_PROMPT, "Connection memo > ", "接続者メモ > ");
        return 1;
    }
    if (rtbbs(s)->editor.editing && rtbbs(s)->editor.editor_line &&
        !rtbbs(s)->editor.editor_input && !rtbbs(s)->editor.editor_confirm &&
        (!strcmp(line, "W") || !strcmp(line, "T") || !strncmp(line, "T ", 2) ||
         !strcmp(line, "#"))) {
        snprintf(scratch, (INPUT_LINE_MAX + 2), "/%s", line);
        line = scratch;
    }

    if (rtbbs(s)->editor.editing && (!strcmp(line, "/BUFFER") || !strcmp(line, "/TOBUFFER"))) {
        BoardRequest q = {0};
        q.op = ')';
        q.action = !strcmp(line, "/BUFFER") ? 'E' : 'C';
        q.scope = 1;
        if (q.action == 'C') {
            strcpy(q.body, rtbbs(s)->editor.draft.body);
        }
        session_impl_submit(s, &q);
        return 1;
    }
    *input = line;

    return 0;
}

static void editor_chat_request(Session *s, char action, const char *argument) {
    BoardRequest q = {0};
    q.op = '&';
    q.action = action;
    if (action == 'V') {
        if (!board_feature_enabled("chat")) {
            session_impl_emit(s, "ERR feature disabled\r\n");
            return;
        }
        if (argument && !session_impl_talk_number(argument, &q.chat_target)) {
            session_impl_emit(s, "ERR command\r\n");
            return;
        }
        if (q.chat_target) {
            q.chat_generation = chat_target_generation(s->core.id, q.chat_target);
        }
    } else if (action == 'M') {
        const char *memo = argument;
        if (strlen(memo) > 80 || !session_impl_safe_text(memo)) {
            session_impl_emit(s, "ERR command\r\n");
            return;
        }
        strcpy(q.body, memo);
    } else if (action == 'C') {
        strcpy(q.body, "SYSOP");
    }
    session_impl_submit(s, &q);
    rtbbs(s)->conversation.chat_pending = s->core.pending;
}

static int editor_conversation(Session *s, const char *line) {
    if (*line != '/') {
        return 0;
    }
    if (!strcmp(line, "/#") || !strcmp(line, "/STATUS")) {
        session_impl_session_status(s);
    } else if (editor_command_word(line, "/TALK") || editor_command_word(line, "/T")) {
        rtbbs(s)->conversation.talk_once = strncmp(line, "/TALK", 5) != 0;
        rtbbs(s)->conversation.talk_return_editor = rtbbs(s)->conversation.talk_once;
        const char *separator = strchr(line, ' ');
        editor_chat_request(s, 'V', separator ? separator + 1 : NULL);
    } else if (!strncmp(line, "/MEMO ", 6)) {
        editor_chat_request(s, 'M', line + 6);
    } else if (!strcmp(line, "/CALL")) {
        editor_chat_request(s, 'C', NULL);
    } else if (!strcmp(line, "/ONLINE") || !strcmp(line, "/W")) {
        editor_chat_request(s, 'O', NULL);
    } else {
        return 0;
    }
    return 1;
}

static void submit_editor_mail(Session *s, int action) {
    BoardRequest *draft = &rtbbs(s)->editor.draft;
    draft->action = action;
    draft->mail_revision = rtbbs(s)->mail_state.mail_revision;
    session_impl_mail_submit(s, draft);
}

static void save_document(Session *s) {
    SessionEditor *editor = &rtbbs(s)->editor;
    BoardRequest *draft = &editor->draft;
    if (draft->op == 'Y') {
        if (strlen(draft->body) > 8192) {
            session_impl_emit(s, "ERR profile text\r\n");
            return;
        }
        BoardRequest q = *draft;
        snprintf(q.body, sizeof(q.body), "%.48s|%.8192s", draft->title, draft->body);
        session_impl_submit(s, &q);
        return;
    }
    if (draft->op == '(' || draft->op == ')') {
        session_impl_submit(s, draft);
        return;
    }
    if (draft->op == '?') {
        if (session_rtbbs_display_available(s)) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_RT_SYSOP_MAIL_NO_DRAFT, NULL);
        } else {
            session_impl_queue_text(s,
                                    ui_text(&rtbbs(s)->presentation.ui, MSG_SYSOP_MAIL_NO_DRAFT));
        }
        return;
    }
    if (draft->op == 'm') {
        submit_editor_mail(s, 'W');
        return;
    }
    if (!s->core.user) {
        session_impl_emit(s, "ERR login required\r\n");
        return;
    }
    draft->op = 'w';
    draft->cursor = editor->draft_revision;
    session_impl_submit(s, draft);
}

static void editor_attachment(Session *s, const char *line) {
    uint32_t id = 0;
    const char *tail;
    if (strcmp(line, "/DETACH") &&
        (!session_impl_number_arg(line + 8, &id, &tail) || *tail || id > VAULT_ID_MAX)) {
        session_impl_emit(s, "ERR vault syntax\r\n");
        return;
    }
    BoardRequest q = {0};
    q.action = 'A';
    q.number = id;
    q.cursor = !strncmp(line, "/DETACH ", 8);
    q.mail_attachments = rtbbs(s)->editor.draft.mail_attachments;
    session_impl_mail_submit(s, &q);
}

static void cancel_editing(Session *s) {
    finish_editing(s);
    memset(&rtbbs(s)->editor.draft, 0, sizeof(rtbbs(s)->editor.draft));
    rtbbs(s)->editor.draft_revision = 0;
    session_impl_emit(s, "CANCELLED\r\n");
}

static void preview_document(Session *s) {
    if (rtbbs(s)->editor.draft.op == 'm') {
        preview_attachments(s);
    }
    char preview[BOARD_REPLY];
    snprintf(preview, sizeof(preview),
             "PREVIEW PARENT %u AUTHOR %s\r\nTITLE %s\r\nBODY %zu\r\n%sEND\r\n",
             rtbbs(s)->editor.draft.number, s->core.user ? s->core.username : "guest",
             rtbbs(s)->editor.draft.title, strlen(rtbbs(s)->editor.draft.body),
             rtbbs(s)->editor.draft.body);
    session_impl_emit(s, preview);
}

static void publish_document(Session *s) {
    BoardRequest *draft = &rtbbs(s)->editor.draft;
    if (!*draft->body) {
        session_impl_emit(s, "ERR empty body\r\n");
        return;
    }
    if (draft->op == 'm') {
        submit_editor_mail(s, 'S');
    } else if (draft->op == '?') {
        session_impl_submit(s, draft);
        sysop_mail_submitted(&rtbbs(s)->conversation.sysop_mail, s->core.pending);
    } else {
        draft->op = 'P';
        session_impl_submit(s, draft);
    }
    /* Keep the document and undo history if the queue rejected submission. */
    if (s->core.pending) {
        finish_editing(s);
    }
}

static void append_document_line(Session *s, const char *line) {
    if (!strncmp(line, "..", 2) || !strcmp(line, "//PREVIEW") || !strcmp(line, "//LINES") ||
        !strcmp(line, "//UNDO") || !strcmp(line, "//SAVE") || !strcmp(line, "//HELP") ||
        (line[0] == '/' &&
         (editor_command_word(line + 1, "/TITLE") || editor_command_word(line + 1, "/REPLACE") ||
          editor_command_word(line + 1, "/DELETE") || editor_command_word(line + 1, "/INSERT")))) {
        line++;
    }
    EditorOutcome result = session_impl_edit_apply(s, EDITOR_APPEND_LINE, 0, 0, line);
    if (result != EDITOR_OK) {
        editor_error(s, result);
    }
}

static void editor_document_input(Session *s, const char *line) {
    const int op = rtbbs(s)->editor.draft.op;
    const int finish = !strcmp(line, ".");
    if (!strcmp(line, "/HELP")) {
        session_impl_show_help(s, op == 'm' ? "MAIL" : "POST");
        return;
    }
    /* For profiles, board information and the common buffer, dot also saves. */
    if (!strcmp(line, "/SAVE") || (finish && (op == 'Y' || op == '(' || op == ')'))) {
        save_document(s);
        return;
    }
    if (op == 'm' && (!strncmp(line, "/ATTACH ", 8) || editor_command_word(line, "/DETACH"))) {
        editor_attachment(s, line);
        return;
    }
    if (edit_draft(s, line)) {
        return;
    }
    if (!strcmp(line, "/CANCEL")) {
        cancel_editing(s);
    } else if (!strcmp(line, "/PREVIEW")) {
        preview_document(s);
    } else if (finish) {
        publish_document(s);
    } else {
        append_document_line(s, line);
    }
}

static void editor_receive_start(Session *s) {
    SessionEditor *editor = &rtbbs(s)->editor;
    editor->editor_at = session_impl_editor_count(s) + 1;
    editor->editor_input = RT_EDITOR_APPEND;
    editor->editor_upload = 1;
    editor->editor_deadline = s->core.now + EDITOR_QUIET_MS;
}

static void editor_receive_answer(Session *s, const char *line) {
    if (!*line || !strcmp(line, "Y") || !strcmp(line, "y")) {
        session_impl_edit_apply(s, EDITOR_CLEAR, 0, 0, NULL);
    } else if (strcmp(line, "N") && strcmp(line, "n")) {
        editor_notice(s, DISPLAY_EDITOR_CLEAR_CHOICE, "Y / N > ", "Y / N > ");
        return;
    }
    rtbbs(s)->editor.editor_upload_question = 0;
    editor_receive_start(s);
    editor_notice(s, DISPLAY_EDITOR_RECEIVE_QUIET, "Receiving text; 3 seconds idle ends input.\r\n",
                  "テキスト受信中。3秒間の無入力で終了します。\r\n");
}

static void editor_confirm_answer(Session *s, const char *line) {
    char c = *line;
    if (c >= 'a' && c <= 'z') {
        c -= 32;
    }
    if (c && !line[1] && (c == 'W' || c == 'E' || c == 'Q' || c == '0')) {
        rtbbs(s)->editor.editor_confirm = 0;
        if (c == 'E') {
            return;
        }
        editor_document_input(s, c == 'W' ? "." : "/CANCEL");
        return;
    }
    editor_notice(s, DISPLAY_EDITOR_RETRY_CONFIRM, "W / E / 0 > ", "W / E / 0 > ");
}

static int editor_controls(Session *s, const char *line) {
    if (!strcmp(line, "/E") || !strcmp(line, "/EDITOR LINE")) {
        rtbbs(s)->editor.editor_line = 1;
        rtbbs(s)->editor.editor_input = RT_EDITOR_IDLE;
        rtbbs(s)->editor.editor_at = 1;
        editor_mode_notice(s);
        return 1;
    }
    if (!strcmp(line, "/EDITOR BETA")) {
        rtbbs(s)->editor.editor_line = 0;
        rtbbs(s)->editor.editor_input = RT_EDITOR_IDLE;
        editor_mode_notice(s);
        return 1;
    }
    if (!strcmp(line, "/?") ||
        (rtbbs(s)->editor.editor_line && !rtbbs(s)->editor.editor_input && !strcmp(line, "?"))) {
        session_rtbbs_help_inline(s, "EDITOR", 0);
        return 1;
    }
    if (!strcmp(line, "/M") ||
        (rtbbs(s)->editor.editor_line && !rtbbs(s)->editor.editor_input && !strcmp(line, "M"))) {
        const int numbers = !rtbbs(s)->editor.editor_numbers;
        rtbbs(s)->editor.editor_numbers = numbers;
        if (!session_rtbbs_display_available(s) ||
            !session_display_emit_menu(s, DISPLAY_EDITOR_NUMBERING,
                                       &(DisplayMenuView){.editor_numbers = numbers})) {
            session_impl_queue_text(s, ui_text(&rtbbs(s)->presentation.ui, MSG_EDITOR_NUMBERS));
            session_impl_queue_text(s, numbers ? "ON\r\n" : "OFF\r\n");
        }
        return 1;
    }
    if (!strcmp(line, "/N")) {
        session_impl_edit_apply(s, EDITOR_CLEAR, 0, 0, NULL);
        rtbbs(s)->editor.editor_at = 1;
        return 1;
    }
    return 0;
}

static void beta_input(Session *s, const char *line) {
    if (strcmp(line, "//")) {
        editor_document_input(s, line);
    } else if (rtbbs(s)->presentation.ui.enabled) {
        rtbbs(s)->editor.editor_confirm = 1;
        session_display_menu_or_notice(s, DISPLAY_EDITOR_CONFIRM_PROMPT, NULL);
    } else {
        editor_document_input(s, ".");
    }
}

static int is_editor_command(const char *line) {
    if (*line != '/') {
        return 0;
    }
    static const char *const commands[] = {"/SAVE",    "/CANCEL", "/UNDO",   "/PREVIEW",
                                           "/ATTACH",  "/DETACH", "/TITLE",  "/LINES",
                                           "/REPLACE", "/INSERT", "/DELETE", "/HELP"};
    for (size_t i = 0; i < sizeof(commands) / sizeof(*commands); i++) {
        if (editor_command_word(line, commands[i])) {
            return 1;
        }
    }
    return 0;
}

static void line_text_input(Session *s, const char *line) {
    SessionEditor *editor = &rtbbs(s)->editor;
    if (editor->editor_upload) {
        editor->editor_deadline = s->core.now + EDITOR_QUIET_MS;
    }
    if (!strcmp(line, "//")) {
        editor->editor_input = RT_EDITOR_IDLE;
        editor->editor_upload = 0;
        return;
    }
    if (is_editor_command(line)) {
        editor_document_input(s, line);
        return;
    }
    unsigned count = session_impl_editor_count(s);
    if (editor->editor_at > count + 1) {
        editor->editor_at = count + 1;
    }
    EditorOperation op = editor->editor_input == RT_EDITOR_REPLACE && editor->editor_at <= count
                             ? EDITOR_REPLACE
                             : EDITOR_INSERT;
    EditorOutcome result =
        session_impl_edit_apply(s, op, editor->editor_at, editor->editor_at, line);
    if (result == EDITOR_OK) {
        session_impl_emit(s, op == EDITOR_REPLACE ? "DRAFT LINE REPLACED\r\n"
                                                  : "DRAFT LINE INSERTED\r\n");
        editor->editor_at++;
        if (editor->editor_input == RT_EDITOR_REPLACE) {
            editor->editor_input = RT_EDITOR_IDLE;
        }
    } else {
        session_impl_emit(s, "ERR body limit 262144 bytes; cancel or finish\r\n");
    }
}

static void invalid_line(Session *s) {
    session_impl_emit(s, "ERR draft line\r\n");
}

static void editor_search(Session *s, LineCommand request) {
    if (request.kind != LINE_SEARCH) {
        invalid_line(s);
        return;
    }
    uint32_t first = request.first;
    uint32_t last = request.last;
    const char *query = request.query;
    if (!*query) {
        rtbbs(s)->reading.search_first = first;
        rtbbs(s)->reading.search_last = last;
        rtbbs(s)->editor.editor_input = RT_EDITOR_QUERY;
        if (session_rtbbs_display_available(s)) {
            session_display_menu_or_notice(s, DISPLAY_EDITOR_SEARCH_PROMPT, NULL);
        } else {
            session_impl_queue_text(s, ui_text(&rtbbs(s)->presentation.ui, MSG_EDITOR_SEARCH));
        }
        return;
    }
    unsigned matches = 0;
    EditorDocument document = editor_document(s);
    EditorViewResult result =
        editor_view_search(&document, first, last, query, rtbbs(s)->editor.editor_numbers,
                           rtbbs(s)->presentation.ui.enabled, editor_view_write, s, &matches);
    if (result == EDITOR_VIEW_MEMORY) {
        session_impl_emit(s, "ERR board busy\r\n");
        return;
    }
    if (result == EDITOR_VIEW_OUTPUT) {
        return;
    }
    if (result != EDITOR_VIEW_OK) {
        invalid_line(s);
        return;
    }
    const DisplayMenuView view = {.row_count = matches};
    if (session_rtbbs_display_available(s)) {
        session_display_menu_or_notice(s, DISPLAY_EDITOR_SEARCH_MATCHES, &view);
    } else {
        char total[80];
        snprintf(total, sizeof(total),
                 rtbbs(s)->presentation.ui.language == LANGUAGE_JA ? "一致: %u 件\r\n"
                                                                   : "Matches: %u\r\n",
                 matches);
        session_impl_queue_text(s, total);
    }
}

static void editor_start_line(Session *s, LineCommand request) {
    SessionEditor *editor = &rtbbs(s)->editor;
    const uint32_t first = request.first;
    editor->editor_at = first;
    editor->editor_input = request.kind == LINE_EDIT ? RT_EDITOR_REPLACE : RT_EDITOR_INSERT;
    if (request.kind == LINE_EDIT && rtbbs(s)->presentation.ui.enabled) {
        EditorDocument document = editor_document(s);
        EditorSpan span;
        if (editor_range(&document, first, first, &span) != EDITOR_OK) {
            invalid_line(s);
            return;
        }
        char old[INPUT_LINE_MAX + 1];
        size_t length = span.size - 2; /* editor_range includes the terminating CRLF. */
        if (length > INPUT_LINE_MAX) {
            length = INPUT_LINE_MAX;
            while (length && ((unsigned char)span.text[length] & 0xc0) == 0x80) {
                length--;
            }
        }
        memcpy(old, span.text, length);
        old[length] = 0;
        const DisplayListRow row = {.number = first, .description = old};
        session_display_menu_or_notice(s, DISPLAY_RT_EDITOR_EXISTING_LINE,
                                       &(DisplayMenuView){.row = &row});
    }
}

static void editor_list_lines(Session *s, LineCommand request, unsigned count) {
    if (!count) {
        edit_draft(s, "/LINES");
        return;
    }
    EditorDocument document = editor_document(s);
    char *out = malloc(CONTENT_DISPLAY);
    if (!out) {
        session_impl_emit(s, "ERR board busy\r\n");
        return;
    }
    EditorViewResult result =
        editor_view_lines(&document, request.first, request.last, rtbbs(s)->editor.editor_numbers,
                          out, CONTENT_DISPLAY);
    if (result == EDITOR_VIEW_OK) {
        session_impl_queue_text(s, out);
    }
    free(out);
    if (result != EDITOR_VIEW_OK) {
        invalid_line(s);
    }
}

static void editor_add_lines(Session *s, LineCommandKind kind, unsigned count) {
    SessionEditor *editor = &rtbbs(s)->editor;
    if (kind == LINE_NEW) {
        session_impl_edit_apply(s, EDITOR_CLEAR, 0, 0, NULL);
        editor->editor_at = 1;
        editor->editor_input = RT_EDITOR_APPEND;
        return;
    }
    if (kind == LINE_UPLOAD && count) {
        editor->editor_upload_question = 1;
        editor_notice(s, DISPLAY_EDITOR_CLEAR_BUFFER, "Clear buffer? [Y]/N (N appends) > ",
                      "バッファをクリアしますか？ [Y]/N（Nは追記） > ");
        return;
    }
    if (kind == LINE_UPLOAD) {
        editor_receive_start(s);
        editor_notice(s, DISPLAY_EDITOR_RECEIVE_EDIT,
                      "Receiving text; 3 seconds idle returns to editor.\r\n",
                      "テキスト受信中。3秒間の無入力で編集へ戻ります。\r\n");
    } else {
        editor->editor_at = count + 1;
        editor->editor_input = RT_EDITOR_APPEND;
    }
}

static void editor_range_edit(Session *s, LineCommand request) {
    EditorOutcome result =
        session_impl_edit_apply(s, request.kind == LINE_DELETE ? EDITOR_DELETE : EDITOR_QUOTE,
                                request.first, request.last, NULL);
    if (result != EDITOR_OK) {
        invalid_line(s);
        return;
    }
    if (request.kind == LINE_DELETE) {
        rtbbs(s)->editor.editor_at = request.first;
    }
}

static void line_command_input(Session *s, const char *line) {
    SessionEditor *editor = &rtbbs(s)->editor;
    int answering = editor->editor_input == RT_EDITOR_QUERY;
    if (answering) {
        editor->editor_input = RT_EDITOR_IDLE;
        if (!*line) {
            return;
        }
    } else if (*line == '/' || !strcmp(line, ".")) {
        editor_document_input(s, line);
        return;
    } else if (!strcmp(line, "0")) {
        editor->editor_confirm = 1;
        editor_notice(s, DISPLAY_EDITOR_CONFIRM_PROMPT, "W: write / E: edit / 0: cancel > ",
                      "W: 書き込み / E: 編集へ戻る / 0: 取り消し > ");
        return;
    }
    unsigned count = session_impl_editor_count(s);
    if (!editor->editor_at || editor->editor_at > count + 1) {
        editor->editor_at = 1;
    }
    if (answering) {
        editor_search(s, editor_search_command(count, rtbbs(s)->reading.search_first,
                                               rtbbs(s)->reading.search_last, line));
        return;
    }
    LineCommand request = editor_line_command(line, count, editor->editor_at);
    switch (request.kind) {
    case LINE_SELECT:
        editor->editor_at = request.first;
        break;
    case LINE_NEW:
    case LINE_APPEND:
    case LINE_UPLOAD:
        editor_add_lines(s, request.kind, count);
        break;
    case LINE_SEARCH:
        editor_search(s, request);
        break;
    case LINE_LIST:
        editor_list_lines(s, request, count);
        break;
    case LINE_EDIT:
    case LINE_INSERT:
        editor_start_line(s, request);
        break;
    case LINE_DELETE:
    case LINE_QUOTE:
        editor_range_edit(s, request);
        break;
    case LINE_HELP:
        session_rtbbs_help_inline(s, "EDITOR", 0);
        break;
    case LINE_INVALID:
        invalid_line(s);
        break;
    }
}

int session_impl_editor_input(Session *s, char *line) {
    SessionEditor *editor = &rtbbs(s)->editor;
    if (!editor->editing) {
        return 0;
    }
    /* Conversation commands are available even at an editor confirmation prompt. */
    if (editor_conversation(s, line)) {
        return 1;
    }
    if (editor->editor_upload_question) {
        editor_receive_answer(s, line);
    } else if (editor->editor_confirm) {
        editor_confirm_answer(s, line);
    } else if (editor_controls(s, line)) {
        return 1;
    } else if (!editor->editor_line) {
        beta_input(s, line);
    } else if (editor->editor_input == RT_EDITOR_IDLE || editor->editor_input == RT_EDITOR_QUERY) {
        line_command_input(s, line);
    } else {
        line_text_input(s, line);
    }
    return 1;
}
