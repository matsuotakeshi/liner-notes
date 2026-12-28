#define _POSIX_C_SOURCE 200809L
#include "editor_core.h"
#include "batch_protocol.h"
#include "list_navigation_protocol.h"
#include "traversal_protocol.h"
#include "editor_commands.h"
#include "editor_view.h"
#include "classic_input.h"
#include "terminal_pager.h"
#include "connector_protocol.h"
#include "command_word.h"
#include "app_limits.h"
#include "vault_types.h"
#include "session_internal.h"
#include "session_transfer_input.h"
#include "session_batch_request.h"
#include "session_display.h"
#include "session_policy_core.h"
#include "menu.h"
#include "chat.h"
#include "date_filter.h"
#include "vault_commands.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <openssl/crypto.h>

static int render_batch_menu(Session *s, const char *ids, int detailed) {
    if (!session_rtbbs_display_available(s))
        return 0;
    const BatchSelection *batch = &rtbbs(s)->files.batch;
    if (batch->count > BATCH_CAPACITY)
        goto unavailable;
    char text[DISPLAY_OUTPUT_MAX];
    DisplayMenuView menu = {.row_count = batch->count, .list = {.query = *ids ? ids : "-"}};
    if (!session_display_render_menu(s, DISPLAY_BATCH_STATUS, &menu, 1, text, sizeof(text)))
        goto unavailable;
    size_t used = strlen(text);
    for (unsigned i = 0; detailed && i < batch->count; i++) {
        DisplayListRow row = {
            .id = batch->ids[i], .transfer_done = batch->done[i], .copy_done = batch->copied[i]};
        menu.row = &row;
        if (!session_display_render_menu(s, DISPLAY_BATCH_STATUS_ROW, &menu, 1, text + used,
                                         sizeof(text) - used))
            goto unavailable;
        used += strlen(text + used);
    }
    session_impl_queue_text(s, text);
    return 1;
unavailable:
    session_display_unavailable(s);
    return 1;
}

static int transfer_available(Session *s) {
    if (session_helper_transfer_available(s)) {
        return 1;
    }
    if (session_rtbbs_display_available(s)) {
        if (!session_display_emit_transfer(s, DISPLAY_TRANSFER_UNAVAILABLE, NULL)) {
            session_display_unavailable(s);
        }
    } else {
        session_impl_queue_text(s, ui_text(&rtbbs(s)->presentation.ui, MSG_ZMODEM_UNAVAILABLE));
    }
    return 0;
}

/** Only DOWNLOAD also puts the file ID in the worker request. Direct Z commands
 * and BATCH SEND keep the ID or pending count on the connection alone.
 * The second step of a mail batch is a completion, not a command start. */
static void submit_start(Session *s, TransferMode mode, uint32_t id, uint32_t worker_number) {
    BoardRequest request = {0};
    request.op = '@';
    request.action = session_transfer_action(mode);
    request.number = worker_number;
    s->connection.zmodem_receive = mode;
    s->connection.zmodem_id = id;
    s->connection.zmodem_start = 1;
    session_impl_submit(s, &request);
    if (!s->core.pending) {
        s->connection.zmodem_start = 0;
    }
}

static void batch_error(Session *s) {
    if (!session_display_emit_transfer(s, DISPLAY_TRANSFER_BATCH_ERROR, NULL)) {
        session_impl_queue_text(s, ui_text(&rtbbs(s)->presentation.ui, MSG_BATCH_ERROR));
    }
}

static void batch_match(Session *s, const char *pattern) {
    if (!*pattern || strlen(pattern) > 80 || !session_impl_safe_text(pattern)) {
        batch_error(s);
        return;
    }
    BoardRequest request = {0};
    request.op = 'Y';
    request.action = VAULT_CMD_MATCH;
    snprintf(request.body, sizeof(request.body), "%s|%s",
             vault_navigation_path(&rtbbs(s)->files.vault), pattern);
    session_impl_submit(s, &request);
}

static void batch_copy(Session *s, const char *path) {
    BoardRequest request = {0};
    int state = session_batch_start_copy(&request, &rtbbs(s)->files.batch, path);
    if (state < 0) {
        batch_error(s);
        return;
    }
    if (!state) {
        if (session_rtbbs_display_available(s)) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_RT_BATCH_COPY_COMPLETE, NULL);
        } else {
            session_impl_emit(s, "BATCH COPY COMPLETE\r\n");
        }
        return;
    }
    session_impl_submit(s, &request);
    rtbbs(s)->files.batch_copying = s->core.pending;
}

static void batch_send(Session *s) {
    const BatchSelection *batch = &rtbbs(s)->files.batch;
    if (!batch->count) {
        batch_error(s);
        return;
    }
    if (!transfer_available(s)) {
        return;
    }
    unsigned count;
    SessionConnection *connection = &s->connection;
    if (!batch_format_pending(batch, connection->zmodem_text, sizeof(connection->zmodem_text),
                              &count)) {
        batch_error(s);
        return;
    }
    if (!count) {
        if (!session_display_emit_transfer(s, DISPLAY_TRANSFER_BATCH_COMPLETE, NULL)) {
            session_impl_emit(s, "BATCH COMPLETE\r\n");
        }
        return;
    }
    connection->zmodem_protocol = connection->transfer_protocol;
    if (transfer_check_selection(VAULT_SEND_BATCH, connection->zmodem_protocol) !=
        TRANSFER_SELECTION_OK) {
        batch_error(s);
        return;
    }
    submit_start(s, VAULT_SEND_BATCH, count, 0);
}

static int batch_select(BatchSelection *batch, const char *line) {
    if (!strcmp(line, "LIST")) {
        return 1;
    }
    if (!strcmp(line, "CLEAR")) {
        return session_batch_edit(batch, SESSION_BATCH_CLEAR, 0);
    }
    const char *argument;
    SessionBatchEdit edit;
    if (command_exact_argument(line, "ADD", &argument)) {
        edit = SESSION_BATCH_ADD;
    } else if (command_exact_argument(line, "REMOVE", &argument)) {
        edit = SESSION_BATCH_REMOVE;
    } else {
        return 0;
    }
    const char *tail;
    uint32_t id;
    return argument && session_impl_number_arg(argument, &id, &tail) && !*tail &&
           session_batch_edit(batch, edit, id);
}

int session_rtbbs_batch_display(Session *s, const BatchIds *selected, int detailed) {
    char ids[192];
    if (!batch_format_ids(selected, ids, sizeof(ids))) {
        return 0;
    }
    if (render_batch_menu(s, ids, detailed)) {
        return 1;
    }
    const SessionRtbbsState *ui = rtbbs_const(s);
    const BatchSelection *batch = &ui->files.batch;
    char text[384];
    snprintf(text, sizeof(text),
             ui->presentation.ui.enabled ? ui_text(&ui->presentation.ui, MSG_BATCH_LIST)
                                         : "BATCH %u %s\r\n",
             batch->count, *ids ? ids : "-");
    session_impl_queue_text(s, text);
    for (unsigned i = 0; detailed && i < batch->count; i++) {
        snprintf(text, sizeof(text), "BATCH FILE %u %s\r\n", batch->ids[i],
                 batch->done[i] ? "DONE" : "PENDING");
        session_impl_queue_text(s, text);
        if (batch->copied[i]) {
            snprintf(text, sizeof(text), "BATCH COPY %u DONE\r\n", batch->ids[i]);
            session_impl_queue_text(s, text);
        }
    }
    return 1;
}

static void batch_list(Session *s) {
    BatchIds selected = batch_ids(&rtbbs_const(s)->files.batch, 0);
    if (!session_rtbbs_batch_display(s, &selected, 1)) {
        batch_error(s);
    }
}

static void batch_command(Session *s, const char *line) {
    const char *argument;
    if (!s->core.user) {
        session_impl_emit(s, "ERR login required\r\n");
    } else if (!board_feature_enabled("vault")) {
        session_impl_emit(s, "ERR feature disabled\r\n");
    } else if (command_exact_argument(line, "MATCH", &argument) && argument) {
        batch_match(s, argument);
    } else if (command_exact_argument(line, "COPY", &argument) && argument) {
        batch_copy(s, argument);
    } else if (!strcmp(line, "SEND")) {
        batch_send(s);
    } else if (batch_select(&rtbbs(s)->files.batch, line)) {
        batch_list(s);
    } else {
        batch_error(s);
    }
}

enum {
    TRANSFER_NAME_MAX = 80,
    TRANSFER_PATH_TEXT_MAX = BATCH_PATH_MAX + 1 + VAULT_DESCRIPTION_BYTES,
    TRANSFER_TEXT_MAX = 512
};
_Static_assert(sizeof(((SessionConnection *)0)->zmodem_text) > TRANSFER_TEXT_MAX,
               "transfer argument must fit with terminator");

/** Only the direct download verbs allow a separator and an optional name. */
static int download_argument(const char *argument, uint32_t *id, const char **name) {
    const char *tail;
    if (!session_impl_number_arg(argument, id, &tail) || *id > VAULT_ID_MAX) {
        return 0;
    }
    if (!name) {
        return !*tail;
    }
    if (*tail && *tail != ' ') {
        return 0;
    }
    *name = *tail ? tail + 1 : "";
    return 1;
}

/** Only ZUPLOADIN imposes a separate description limit. Resume and batch commands
 * bound the path and the combined argument, including the optional separator. */
static int vault_argument(const char *text, TransferMode mode) {
    size_t path = strcspn(text, "|");
    if (!path || path > BATCH_PATH_MAX) {
        return 0;
    }
    return mode != VAULT_UPLOAD_IN || !text[path] ||
           strlen(text + path + 1) <= VAULT_DESCRIPTION_BYTES;
}

typedef struct {
    const char *text;
    uint32_t id;
} TransferArguments;

/** Selected-protocol uploads carry the full text, not a direct ZUPLOADIN path. */
static int protocol_arguments(RtbbsTransferInput input, TransferArguments *out) {
    if (input.mode == VAULT_DOWNLOAD) {
        uint32_t id;
        if (!download_argument(input.argument, &id, NULL)) {
            return 0;
        }
        *out = (TransferArguments){.text = "", .id = id};
        return 1;
    }
    if (strlen(input.argument) > TRANSFER_TEXT_MAX || !session_impl_safe_text(input.argument)) {
        return 0;
    }
    *out = (TransferArguments){.text = input.argument};
    return 1;
}

/** Borrow the argument or current vault path only until start_command copies it. */
static int direct_arguments(const Session *s, RtbbsTransferInput input, TransferArguments *out) {
    TransferMode mode = input.mode;
    const char *argument = input.argument;
    const char *text = argument ? argument : "";
    size_t limit = TRANSFER_NAME_MAX;
    uint32_t id = 0;
    switch (mode) {
    case VAULT_DOWNLOAD:
    case MAIL_DOWNLOAD:
        if (!download_argument(text, &id, &text)) {
            return 0;
        }
        limit = mode == MAIL_DOWNLOAD ? TRANSFER_TEXT_MAX : TRANSFER_NAME_MAX;
        break;
    case VAULT_UPLOAD_IN:
    case VAULT_UPLOAD_BATCH:
    case VAULT_RESUME:
    case VAULT_RESUME_BATCH:
        if (!argument) {
            text = mode == VAULT_UPLOAD_BATCH ? "-"
                                              : vault_navigation_path(&rtbbs_const(s)->files.vault);
        }
        if (!vault_argument(text, mode)) {
            return 0;
        }
        limit = TRANSFER_PATH_TEXT_MAX;
        break;
    case MAIL_UPLOAD:
    case MAIL_RESUME:
        limit = TRANSFER_TEXT_MAX;
        break;
    case MAIL_UPLOAD_BATCH:
    case MAIL_RESUME_BATCH:
        break;
    case VAULT_UPLOAD:
        break;
    default:
        return 0;
    }
    if (strlen(text) > limit || !session_impl_safe_text(text)) {
        return 0;
    }
    *out = (TransferArguments){.text = text, .id = id};
    return 1;
}

/** Recognized commands consume the input even on rejection. Change the connection
 * only after the route-specific checks and argument parsing have succeeded. */
static int start_command(Session *s, RtbbsTransferRoute route, const char *line) {
    RtbbsTransferInput input;
    if (!session_transfer_input(route, line, &input)) {
        return 0;
    }
    if (!s->core.user) {
        session_impl_emit(s, "ERR login required\r\n");
        return 1;
    }
    int selected = route == RT_TRANSFER_PROTOCOL;
    if (selected && !board_feature_enabled("vault")) {
        session_impl_emit(s, "ERR feature disabled\r\n");
        return 1;
    }
    if (!transfer_available(s)) {
        return 1;
    }
    TransferArguments args;
    if (selected) {
        if (transfer_check_selection(input.mode, s->connection.transfer_protocol) !=
                TRANSFER_SELECTION_OK ||
            !protocol_arguments(input, &args)) {
            session_impl_emit(s, "ERR vault syntax\r\n");
            return 1;
        }
    } else if (!direct_arguments(s, input, &args)) {
        session_impl_emit(s, route == RT_TRANSFER_MAIL_BATCH ? "ERR command\r\n"
                                                             : "ERR vault syntax\r\n");
        return 1;
    }
    s->connection.zmodem_protocol = selected ? s->connection.transfer_protocol : 0;
    strcpy(s->connection.zmodem_text, args.text);
    submit_start(s, input.mode, args.id, selected ? args.id : 0);
    return 1;
}

int session_rtbbs_protocol_transfer(Session *s, const char *line) {
    return start_command(s, RT_TRANSFER_PROTOCOL, line);
}

static void binary_command(Session *s) {
    if (!s->connection.binary_allowed) {
        session_impl_emit(s, "ERR binary negotiation\r\n");
        return;
    }
    if (!s->core.board_enabled || !s->core.user) {
        session_impl_emit(s, "ERR login required\r\n");
        return;
    }
    BoardRequest request = {0};
    request.op = '@';
    session_impl_submit(s, &request);
}

static int raw_command(Session *s, const char *line) {
    SessionTransferLine transfer = session_transfer_line(line);
    if (!transfer.op) {
        return 0;
    }
    if (transfer.op != BOARD_MAIL_TRANSFER && !s->core.board_enabled) {
        session_impl_emit(s, "ERR no board\r\n");
        return 1;
    }
    if (rtbbs(s)->presentation.ui.enabled) {
        session_impl_emit(s, "ERR vault client\r\n");
        return 1;
    }
    BoardRequest request = {0};
    session_transfer_assign(&request, transfer);
    session_impl_submit(s, &request);
    return 1;
}

int session_impl_transfer_command(Session *s, char *line) {
    const char *subcommand;
    if (command_exact_argument(line, "BATCH", &subcommand)) {
        /* Only a bare BATCH implies LIST. A trailing separator is a syntax error. */
        batch_command(s, subcommand ? subcommand : "LIST");
        return 1;
    }
    if (*line == 'Z' && start_command(s, RT_TRANSFER_DIRECT, line)) {
        return 1;
    }
    if (!strcmp(line, "TRANSFER BINARY")) {
        binary_command(s);
        return 1;
    }
    return raw_command(s, line);
}

int session_impl_mail_batch_command(Session *s, char *line) {
    return start_command(s, RT_TRANSFER_MAIL_BATCH, line);
}

int session_impl_mail_batch_result(Session *s, const BoardResult *completion, uint64_t now) {
    (void)now;
    const OperationFeedback *feedback = &completion->feedback;
    if (feedback->mail_batch) {
        if (batch_format_attachments(feedback->ids, feedback->count, s->connection.zmodem_text,
                                     sizeof(s->connection.zmodem_text))) {
            s->connection.zmodem_receive = MAIL_SEND_BATCH;
            s->connection.zmodem_protocol = rtbbs(s)->mail_state.mail_batch_protocol;
            s->connection.zmodem_id = 0;
            s->connection.zmodem_start = 1;
            BoardRequest q = {0};
            q.op = '@';
            q.action = session_transfer_action(MAIL_SEND_BATCH);
            session_impl_submit(s, &q);
        }
        return 1;
    }

    return 0;
}

static const char *transfer_ready_fallback(const Ui *ui, DisplayScreen screen) {
    switch (screen) {
    case DISPLAY_TRANSFER_READY:
        return ui->language == LANGUAGE_JA
                   ? "選択した方式で端末の転送を開始してください。\r\n"
                   : "Start terminal transfer using the selected protocol.\r\n";
    case DISPLAY_TRANSFER_BATCH_RECEIVE_READY:
        return ui_text(ui, MSG_ZMODEM_BATCH_UPLOAD_READY);
    case DISPLAY_TRANSFER_BATCH_SEND_READY:
        return ui_text(ui, MSG_ZMODEM_BATCH_READY);
    default:
        return ui_text(ui, MSG_ZMODEM_READY);
    }
}

int session_impl_transfer_result(Session *s, const BoardResult *completion, uint64_t now) {
    (void)now;
    if (!s->connection.zmodem_start) {
        return 0;
    }
    s->connection.zmodem_start = 0;
    if (!completion->binary_enter) {
        session_impl_emit(s, completion->text);
        session_impl_prompt(s);
        return 1;
    }

    /* The renderer needs the terminal state before the transition to binary I/O. */
    TransferStartNotice notice;
    int rendered = session_display_prepare_transfer(s, TRANSFER_PROMPTS_CLASSIC, &notice);
    s->connection.zmodem = 1;
    session_impl_page_clear(s);
    rtbbs(s)->reading.reader.active = 0;
    const Ui *ui = &rtbbs(s)->presentation.ui;
    session_impl_queue_text(s, rendered ? notice.text : transfer_ready_fallback(ui, notice.screen));
    return 1;
}

void session_rtbbs_transfer_receipt(Session *s, uint32_t file) {
    batch_downloaded(&rtbbs(s)->files.batch, file);
}

/* Keep the legacy fallback tied to the selected screen, not the order
 * of reason codes in the helper. */
static const char *transfer_detail_text(DisplayScreen screen, int japanese) {
    switch (screen) {
    case DISPLAY_TRANSFER_RESUME_NO_PENDING:
        return japanese ? "再開できる中断データがありません。登録先ボードを確認してください。"
                        : "No interrupted transfer in this board. Check the original destination.";
    case DISPLAY_TRANSFER_RESUME_MISMATCH:
        return japanese
                   ? "再開時の説明文または単一／一括の指定が一致しません。説明文を省略すると保存済みの説明を使います。"
                   : "Resume description or single/batch mode differs. Omit the description to reuse the saved value.";
    case DISPLAY_TRANSFER_RESUME_RECEIVER:
        return japanese
                   ? "受信プログラムの再開検証記録がないか一致しません。管理者は liner-notes-check-resume を実行してください。"
                   : "Resume receiver verification is missing or stale. Ask the administrator to run liner-notes-check-resume.";
    case DISPLAY_TRANSFER_TIMEOUT:
        return japanese ? "転送がタイムアウトしました。受信中はデータの増加がない場合に停止します。"
                        : "Transfer timed out. Reception stops when file data makes no progress.";
    default:
        return "";
    }
}

typedef struct {
    DisplayScreen screen;
    MessageId message;
} TransferReceipt;

/* Protocol, mail batch and detailed recovery text have dedicated formats. */
static TransferReceipt transfer_receipt(TransferNotice notice, int recovery) {
    static const TransferReceipt receipts[] = {
        [TRANSFER_PROTOCOL_OK] = {DISPLAY_TRANSFER_PROTOCOL_OK, MSG_COUNT},
        [TRANSFER_PROTOCOL_FAILED] = {DISPLAY_TRANSFER_PROTOCOL_FAILED, MSG_COUNT},
        [TRANSFER_MAIL_BATCH] = {DISPLAY_TRANSFER_MAIL_BATCH, MSG_COUNT},
        [TRANSFER_VAULT_BATCH] = {DISPLAY_TRANSFER_BATCH_UPLOADED, MSG_ZMODEM_BATCH_UPLOADED},
        [TRANSFER_MAIL_UPLOAD] = {DISPLAY_TRANSFER_MAIL_UPLOAD, MSG_MAIL_UPLOAD_DONE},
        [TRANSFER_BATCH_SENT] = {DISPLAY_TRANSFER_BATCH_SENT, MSG_ZMODEM_BATCH_SENT},
        [TRANSFER_RECEIVED] = {DISPLAY_TRANSFER_RECEIVED, MSG_ZMODEM_RECEIVED},
        [TRANSFER_SENT] = {DISPLAY_TRANSFER_SENT, MSG_ZMODEM_SENT},
    };
    if (notice == TRANSFER_DETAIL || notice == TRANSFER_RECOVERY || notice == TRANSFER_FAILED) {
        MessageId message = notice == TRANSFER_RECOVERY ? MSG_ZMODEM_RECOVERY : MSG_ZMODEM_FAILED;
        return (TransferReceipt){session_display_transfer_error(recovery), message};
    }
    return receipts[notice];
}

static void queue_legacy_receipt(Session *s, TransferNotice notice, TransferReceipt receipt,
                                 const DisplayTransferView *view) {
    const Ui *ui = &rtbbs(s)->presentation.ui;
    int japanese = ui->language == LANGUAGE_JA;
    unsigned long long bytes = (unsigned long long)view->bytes;
    char text[256];
    switch (notice) {
    case TRANSFER_DETAIL:
        snprintf(text, sizeof(text), "%s\r\n", transfer_detail_text(receipt.screen, japanese));
        break;
    case TRANSFER_PROTOCOL_OK:
        snprintf(text, sizeof(text),
                 japanese ? "%s 転送完了: %u (%llu バイト)\r\n"
                          : "%s transfer completed: %u (%llu bytes)\r\n",
                 view->protocol, view->number, bytes);
        break;
    case TRANSFER_PROTOCOL_FAILED:
        snprintf(text, sizeof(text),
                 japanese ? "%s 転送は失敗または中断しました。\r\n"
                          : "%s transfer failed or cancelled.\r\n",
                 view->protocol);
        break;
    case TRANSFER_MAIL_BATCH:
        snprintf(text, sizeof(text),
                 japanese
                     ? "メール添付用に %u ファイル（%llu バイト）を受信しました。MAILFILES で番号を確認できます。\r\n"
                     : "Private mail batch ready: %u files (%llu bytes). Use MAILFILES for IDs.\r\n",
                 view->number, bytes);
        break;
    case TRANSFER_RECOVERY:
    case TRANSFER_FAILED:
        snprintf(text, sizeof(text), "%s", ui_text(ui, receipt.message));
        break;
    default:
        snprintf(text, sizeof(text), ui_text(ui, receipt.message), view->number, bytes);
        break;
    }
    session_impl_queue_text(s, text);
}

void session_rtbbs_zmodem_finish(Session *s, int success, unsigned id, uint64_t size,
                                 int recovery) {
    s->connection.zmodem = 0;
    s->connection.zmodem_start = 0;
    unsigned protocol = s->connection.zmodem_protocol;
    const char *name =
        protocol == PROTOCOL_MLINK ? "M-LINK" : transfer_protocol_name(protocol, TRANSFER_UPPER);
    if (!name) {
        name = "?";
    }
    TransferNotice notice =
        transfer_notice(success, s->connection.zmodem_receive, protocol, recovery);
    TransferReceipt receipt = transfer_receipt(notice, recovery);
    DisplayTransferView view = {.protocol = name, .number = id, .bytes = size};
    if (!session_display_emit_transfer(s, receipt.screen, &view)) {
        queue_legacy_receipt(s, notice, receipt, &view);
    }
    session_impl_prompt(s);
}
