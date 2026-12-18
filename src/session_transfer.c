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
#include "runtime_limits.h"
#include "app_limits.h"
#include "vault_types.h"
#include "session_internal.h"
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

int session_rtbbs_batch_display(Session *s, const char *ids, int detailed) {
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

void session_rtbbs_transfer_unavailable(Session *s) {
    if (session_rtbbs_display_available(s)) {
        if (!session_display_emit_transfer(s, DISPLAY_TRANSFER_UNAVAILABLE, NULL))
            session_display_unavailable(s);
    } else
        session_impl_queue_text(s, ui_text(&rtbbs(s)->presentation.ui, MSG_ZMODEM_UNAVAILABLE));
}

/* Keep the mode numbers consumed by the runtime and transfer completion handlers. */
typedef enum {
    VAULT_DOWNLOAD = 0,
    VAULT_UPLOAD = 1,
    VAULT_SEND_BATCH = 2,
    VAULT_UPLOAD_IN = 3,
    MAIL_UPLOAD = 4,
    MAIL_DOWNLOAD = 5,
    VAULT_UPLOAD_BATCH = 6,
    VAULT_RESUME = 7,
    MAIL_RESUME = 8,
    VAULT_RESUME_BATCH = 9,
    MAIL_SEND_BATCH = 10,
    MAIL_UPLOAD_BATCH = 11,
    MAIL_RESUME_BATCH = 12
} TransferMode;

static int transfer_available(Session *s) {
    if (!s->connection.zmodem_available || !s->connection.binary_allowed) {
        session_rtbbs_transfer_unavailable(s);
        return 0;
    }
    return 1;
}

/** Arm only the command path. A rejected request has no completion to disarm it. */
static void submit_start(Session *s, TransferMode mode, uint32_t id, int mail) {
    BoardRequest request = {0};
    request.op = '@';
    request.action = mail;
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
    uint32_t next;
    int state = batch_copy_begin(&rtbbs(s)->files.batch, path, &next);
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
    BoardRequest request = {0};
    request.op = 'Y';
    request.action = VAULT_CMD_COPY;
    request.number = next;
    strcpy(request.body, path);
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
    BatchIds remaining = batch_ids(batch, 1);
    SessionConnection *connection = &s->connection;
    if (!batch_format_ids(&remaining, connection->zmodem_text, sizeof(connection->zmodem_text))) {
        batch_error(s);
        return;
    }
    if (!remaining.count) {
        if (!session_display_emit_transfer(s, DISPLAY_TRANSFER_BATCH_COMPLETE, NULL)) {
            session_impl_emit(s, "BATCH COMPLETE\r\n");
        }
        return;
    }
    connection->zmodem_protocol = connection->transfer_protocol;
    if (connection->zmodem_protocol == 1 || connection->zmodem_protocol >= 5) {
        batch_error(s);
        return;
    }
    submit_start(s, VAULT_SEND_BATCH, remaining.count, 0);
}

static int batch_select(BatchSelection *batch, const char *line) {
    if (!strcmp(line, "BATCH") || !strcmp(line, "BATCH LIST")) {
        return 1;
    }
    if (!strcmp(line, "BATCH CLEAR")) {
        batch_reset(batch);
        return 1;
    }
    int add = !strncmp(line, "BATCH ADD ", 10);
    if (!add && strncmp(line, "BATCH REMOVE ", 13)) {
        return 0;
    }
    const char *tail;
    uint32_t id;
    if (!session_impl_number_arg(line + (add ? 10 : 13), &id, &tail) || *tail ||
        id > VAULT_ID_MAX) {
        return 0;
    }
    if (add) {
        return batch_add(batch, id, ln_limit("BATCH_FILES", BATCH_CAPACITY));
    }
    batch_remove(batch, id);
    return 1;
}

static void batch_list(Session *s) {
    const SessionRtbbsState *ui = rtbbs_const(s);
    const BatchSelection *batch = &ui->files.batch;
    char ids[192];
    BatchIds selected = batch_ids(batch, 0);
    if (!batch_format_ids(&selected, ids, sizeof(ids))) {
        batch_error(s);
        return;
    }
    if (session_rtbbs_batch_display(s, ids, 1)) {
        return;
    }
    char text[384];
    snprintf(text, sizeof(text),
             ui->presentation.ui.enabled ? ui_text(&ui->presentation.ui, MSG_BATCH_LIST)
                                         : "BATCH %u %s\r\n",
             batch->count, *ids ? ids : "-");
    session_impl_queue_text(s, text);
    for (unsigned i = 0; i < batch->count; i++) {
        snprintf(text, sizeof(text), "BATCH FILE %u %s\r\n", batch->ids[i],
                 batch->done[i] ? "DONE" : "PENDING");
        session_impl_queue_text(s, text);
        if (batch->copied[i]) {
            snprintf(text, sizeof(text), "BATCH COPY %u DONE\r\n", batch->ids[i]);
            session_impl_queue_text(s, text);
        }
    }
}

static void batch_command(Session *s, const char *line) {
    if (!s->core.user) {
        session_impl_emit(s, "ERR login required\r\n");
    } else if (!board_feature_enabled("vault")) {
        session_impl_emit(s, "ERR feature disabled\r\n");
    } else if (!strncmp(line, "BATCH MATCH ", 12)) {
        batch_match(s, line + 12);
    } else if (!strncmp(line, "BATCH COPY ", 11)) {
        batch_copy(s, line + 11);
    } else if (!strcmp(line, "BATCH SEND")) {
        batch_send(s);
    } else if (batch_select(&rtbbs(s)->files.batch, line)) {
        batch_list(s);
    } else {
        batch_error(s);
    }
}

enum {
    TRANSFER_NAME_MAX = 80,
    TRANSFER_DESCRIPTION_MAX = 240,
    TRANSFER_PATH_TEXT_MAX = BATCH_PATH_MAX + 1 + TRANSFER_DESCRIPTION_MAX,
    TRANSFER_MAIL_TEXT_MAX = 512
};
_Static_assert(sizeof(((SessionConnection *)0)->zmodem_text) > TRANSFER_MAIL_TEXT_MAX,
               "transfer argument must fit with terminator");

typedef struct {
    const char *name;
    TransferMode mode;
    int requires_space;
} TransferCommand;

static const TransferCommand direct_commands[] = {
    {"ZMAILRESUME", MAIL_RESUME, 0},         {"ZMAILUPLOAD", MAIL_UPLOAD, 0},
    {"ZMAILDOWNLOAD", MAIL_DOWNLOAD, 1},     {"ZUPLOADBATCHRESUME", VAULT_RESUME_BATCH, 0},
    {"ZUPLOADBATCH", VAULT_UPLOAD_BATCH, 0}, {"ZRESUME", VAULT_RESUME, 0},
    {"ZUPLOADIN", VAULT_UPLOAD_IN, 1},       {"ZUPLOAD", VAULT_UPLOAD, 0},
    {"ZDOWNLOAD", VAULT_DOWNLOAD, 1},
};

static const TransferCommand mail_batch_commands[] = {
    {"ZMAILUPLOADBATCH", MAIL_UPLOAD_BATCH, 0},
    {"ZMAILRESUMEBATCH", MAIL_RESUME_BATCH, 0},
};

/** Preserve a missing argument as NULL. A trailing space supplies an explicit empty argument. */
static const TransferCommand *find_transfer(const TransferCommand *commands, size_t count,
                                            const char *line, const char **argument) {
    const char *space = strchr(line, ' ');
    size_t length = space ? (size_t)(space - line) : strlen(line);
    for (size_t i = 0; i < count; i++) {
        if (!space && commands[i].requires_space) {
            continue;
        }
        if (strlen(commands[i].name) == length && !memcmp(line, commands[i].name, length)) {
            *argument = space ? space + 1 : NULL;
            return &commands[i];
        }
    }
    return NULL;
}

static int download_argument(const char *argument, uint32_t *id, const char **name) {
    const char *tail;
    if (!session_impl_number_arg(argument, id, &tail) || *id > VAULT_ID_MAX ||
        (*tail && *tail != ' ')) {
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
           strlen(text + path + 1) <= TRANSFER_DESCRIPTION_MAX;
}

typedef struct {
    const char *text;
    uint32_t id;
    int mail;
} TransferArguments;

/** Borrow the argument or current vault path only until start_command copies it. */
static int parse_arguments(const Session *s, TransferMode mode, const char *argument,
                           TransferArguments *out) {
    const char *text = argument ? argument : "";
    size_t limit = TRANSFER_NAME_MAX;
    uint32_t id = 0;
    int mail = 0;
    switch (mode) {
    case VAULT_DOWNLOAD:
    case MAIL_DOWNLOAD:
        if (!download_argument(text, &id, &text)) {
            return 0;
        }
        mail = mode == MAIL_DOWNLOAD;
        limit = mail ? TRANSFER_MAIL_TEXT_MAX : TRANSFER_NAME_MAX;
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
        mail = 1;
        limit = TRANSFER_MAIL_TEXT_MAX;
        break;
    case MAIL_UPLOAD_BATCH:
    case MAIL_RESUME_BATCH:
        mail = 1;
        break;
    case VAULT_UPLOAD:
        break;
    default:
        return 0;
    }
    if (strlen(text) > limit || !session_impl_safe_text(text)) {
        return 0;
    }
    *out = (TransferArguments){.text = text, .id = id, .mail = mail};
    return 1;
}

static void start_command(Session *s, TransferMode mode, const char *argument) {
    if (!s->core.user) {
        session_impl_emit(s, "ERR login required\r\n");
        return;
    }
    if (!transfer_available(s)) {
        return;
    }
    TransferArguments args;
    if (!parse_arguments(s, mode, argument, &args)) {
        int mail_batch = mode == MAIL_UPLOAD_BATCH || mode == MAIL_RESUME_BATCH;
        session_impl_emit(s, mail_batch ? "ERR command\r\n" : "ERR vault syntax\r\n");
        return;
    }
    s->connection.zmodem_protocol = 0;
    strcpy(s->connection.zmodem_text, args.text);
    submit_start(s, mode, args.id, args.mail);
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
    int mail = !strncmp(line, "MFILE", 5);
    if (!mail && !transfer_line_command(line)) {
        return 0;
    }
    if (!mail && !s->core.board_enabled) {
        session_impl_emit(s, "ERR no board\r\n");
        return 1;
    }
    if (rtbbs(s)->presentation.ui.enabled) {
        session_impl_emit(s, "ERR vault client\r\n");
        return 1;
    }
    BoardRequest request = {0};
    request.op = mail ? BOARD_MAIL_TRANSFER : '$';
    snprintf(request.body, sizeof(request.body), "%s", mail ? line + 1 : line);
    session_impl_submit(s, &request);
    return 1;
}

int session_impl_transfer_command(Session *s, char *line) {
    if (!strcmp(line, "BATCH") || !strncmp(line, "BATCH ", 6)) {
        batch_command(s, line);
        return 1;
    }
    if (*line == 'Z') {
        const char *argument;
        const TransferCommand *command = find_transfer(
            direct_commands, sizeof(direct_commands) / sizeof(*direct_commands), line, &argument);
        if (command) {
            start_command(s, command->mode, argument);
            return 1;
        }
    }
    if (!strcmp(line, "TRANSFER BINARY")) {
        binary_command(s);
        return 1;
    }
    return raw_command(s, line);
}

int session_impl_mail_batch_command(Session *s, char *line) {
    const char *argument;
    const TransferCommand *command =
        find_transfer(mail_batch_commands,
                      sizeof(mail_batch_commands) / sizeof(*mail_batch_commands), line, &argument);
    if (!command) {
        return 0;
    }
    start_command(s, command->mode, argument);
    return 1;
}

int session_impl_mail_batch_result(Session *s, const BoardResult *completion, uint64_t now) {
    (void)now;
    if (completion->feedback.mail_batch) {
        BatchIds ids = {.count = completion->feedback.count};
        memcpy(ids.ids, completion->feedback.ids, sizeof(ids.ids));
        if (ids.count &&
            batch_format_ids(&ids, s->connection.zmodem_text, sizeof(s->connection.zmodem_text))) {
            s->connection.zmodem_receive = MAIL_SEND_BATCH;
            s->connection.zmodem_protocol = rtbbs(s)->mail_state.mail_batch_protocol;
            s->connection.zmodem_id = 0;
            s->connection.zmodem_start = 1;
            BoardRequest q = {0};
            q.op = '@';
            q.action = 1;
            session_impl_submit(s, &q);
        }
        return 1;
    }

    return 0;
}

int session_impl_transfer_result(Session *s, const BoardResult *completion, uint64_t now) {
    (void)now;
    if (s->connection.zmodem_start) {
        s->connection.zmodem_start = 0;
        if (completion->binary_enter) {
            int mode = s->connection.zmodem_receive;
            int uploading = mode == VAULT_UPLOAD_BATCH || mode == VAULT_RESUME_BATCH ||
                            mode == MAIL_UPLOAD_BATCH || mode == MAIL_RESUME_BATCH;
            int downloading = mode == VAULT_SEND_BATCH || mode == MAIL_SEND_BATCH;
            int other = s->connection.zmodem_protocol != 0;
            DisplayScreen screen = other         ? DISPLAY_TRANSFER_READY
                                   : uploading   ? DISPLAY_TRANSFER_BATCH_RECEIVE_READY
                                   : downloading ? DISPLAY_TRANSFER_BATCH_SEND_READY
                                                 : DISPLAY_TRANSFER_ZMODEM_READY;
            char notice[1024];
            int rendered = session_display_render_transfer(s, screen, NULL, notice, sizeof(notice));
            s->connection.zmodem = 1;
            session_impl_page_clear(s);
            rtbbs(s)->reading.reader.active = 0;
            if (rendered)
                session_impl_queue_text(s, notice);
            else if (other)
                session_impl_queue_text(
                    s, rtbbs(s)->presentation.ui.language == LANGUAGE_JA
                           ? "選択した方式で端末の転送を開始してください。\r\n"
                           : "Start terminal transfer using the selected protocol.\r\n");
            else
                session_impl_queue_text(
                    s, ui_text(&rtbbs(s)->presentation.ui, uploading ? MSG_ZMODEM_BATCH_UPLOAD_READY
                                                           : downloading ? MSG_ZMODEM_BATCH_READY
                                                                         : MSG_ZMODEM_READY));
        } else {
            session_impl_emit(s, completion->text);
            session_impl_prompt(s);
        }
        return 1;
    }
    return 0;
}

void session_rtbbs_transfer_receipt(Session *s, uint32_t file) {
    batch_downloaded(&rtbbs(s)->files.batch, file);
}

void session_rtbbs_zmodem_finish(Session *s, int success, unsigned id, uint64_t size,
                                 int recovery) {
    s->connection.zmodem = 0;
    s->connection.zmodem_start = 0;
    unsigned protocol = s->connection.zmodem_protocol;
    static const char *const names[] = {"ZMODEM", "XMODEM", "YMODEM",     "YMODEM-G",
                                        "M-LINK", "TEXT",   "XMODEM-SUM", "XMODEM-1K"};
    const char *name = protocol < sizeof(names) / sizeof(*names) ? names[protocol] : "?";
    TransferNotice notice =
        transfer_notice(success, s->connection.zmodem_receive, protocol, recovery);
    static const DisplayScreen displays[] = {
        [TRANSFER_PROTOCOL_OK] = DISPLAY_TRANSFER_PROTOCOL_OK,
        [TRANSFER_PROTOCOL_FAILED] = DISPLAY_TRANSFER_PROTOCOL_FAILED,
        [TRANSFER_MAIL_BATCH] = DISPLAY_TRANSFER_MAIL_BATCH,
        [TRANSFER_VAULT_BATCH] = DISPLAY_TRANSFER_BATCH_UPLOADED,
        [TRANSFER_MAIL_UPLOAD] = DISPLAY_TRANSFER_MAIL_UPLOAD,
        [TRANSFER_BATCH_SENT] = DISPLAY_TRANSFER_BATCH_SENT,
        [TRANSFER_RECEIVED] = DISPLAY_TRANSFER_RECEIVED,
        [TRANSFER_SENT] = DISPLAY_TRANSFER_SENT};
    DisplayScreen screen = success || notice == TRANSFER_PROTOCOL_FAILED
                               ? displays[notice]
                               : session_display_transfer_error(recovery);
    if (session_display_emit_transfer(
            s, screen, &(DisplayTransferView){.protocol = name, .number = id, .bytes = size})) {
        session_impl_prompt(s);
        return;
    }

    char text[256];
    if (notice == TRANSFER_DETAIL) {
        static const char *ja[] = {
            "再開できる中断データがありません。登録先ボードを確認してください。",
            "再開時の説明文または単一／一括の指定が一致しません。説明文を省略すると保存済みの説明を使います。",
            "受信プログラムの再開検証記録がないか一致しません。管理者は liner-notes-check-resume を実行してください。",
            "転送がタイムアウトしました。受信中はデータの増加がない場合に停止します。"};
        static const char *en[] = {
            "No interrupted transfer in this board. Check the original destination.",
            "Resume description or single/batch mode differs. Omit the description to reuse the saved value.",
            "Resume receiver verification is missing or stale. Ask the administrator to run liner-notes-check-resume.",
            "Transfer timed out. Reception stops when file data makes no progress."};
        snprintf(text, sizeof(text), "%s\r\n",
                 (rtbbs(s)->presentation.ui.language == LANGUAGE_JA ? ja : en)[recovery - 2]);
    } else if (notice == TRANSFER_PROTOCOL_OK || notice == TRANSFER_PROTOCOL_FAILED) {
        if (success)
            snprintf(text, sizeof(text),
                     rtbbs(s)->presentation.ui.language == LANGUAGE_JA
                         ? "%s 転送完了: %u (%llu バイト)\r\n"
                         : "%s transfer completed: %u (%llu bytes)\r\n",
                     name, id, (unsigned long long)size);
        else
            snprintf(text, sizeof(text),
                     rtbbs(s)->presentation.ui.language == LANGUAGE_JA
                         ? "%s 転送は失敗または中断しました。\r\n"
                         : "%s transfer failed or cancelled.\r\n",
                     name);
    } else if (notice == TRANSFER_MAIL_BATCH)
        snprintf(
            text, sizeof(text),
            rtbbs(s)->presentation.ui.language == LANGUAGE_JA
                ? "メール添付用に %u ファイル（%llu バイト）を受信しました。MAILFILES で番号を確認できます。\r\n"
                : "Private mail batch ready: %u files (%llu bytes). Use MAILFILES for IDs.\r\n",
            id, (unsigned long long)size);
    else if (success)
        snprintf(text, sizeof(text),
                 ui_text(&rtbbs(s)->presentation.ui,
                         notice == TRANSFER_VAULT_BATCH   ? MSG_ZMODEM_BATCH_UPLOADED
                         : notice == TRANSFER_MAIL_UPLOAD ? MSG_MAIL_UPLOAD_DONE
                         : notice == TRANSFER_BATCH_SENT  ? MSG_ZMODEM_BATCH_SENT
                         : notice == TRANSFER_RECEIVED    ? MSG_ZMODEM_RECEIVED
                                                          : MSG_ZMODEM_SENT),
                 id, (unsigned long long)size);
    else
        snprintf(text, sizeof(text), "%s",
                 ui_text(&rtbbs(s)->presentation.ui,
                         notice == TRANSFER_RECOVERY ? MSG_ZMODEM_RECOVERY : MSG_ZMODEM_FAILED));
    session_impl_queue_text(s, text);
    session_impl_prompt(s);
}
