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

int session_impl_transfer_command(Session *s, char *line) {
    if (!strcmp(line, "BATCH") || !strncmp(line, "BATCH ", 6)) {
        batch_command(s, line);
        return 1;
    }
    if (!strcmp(line, "ZMAILRESUME") || !strncmp(line, "ZMAILRESUME ", 12) ||
        !strcmp(line, "ZMAILUPLOAD") || !strncmp(line, "ZMAILUPLOAD ", 12) ||
        !strncmp(line, "ZMAILDOWNLOAD ", 14)) {
        if (!s->core.user) {
            session_impl_emit(s, "ERR login required\r\n");
            return 1;
        }
        if (!s->connection.zmodem_available || !s->connection.binary_allowed) {
            session_rtbbs_transfer_unavailable(s);
            return 1;
        }
        const char *arg = "", *tail;
        uint32_t id = 0;
        int resume = !strncmp(line, "ZMAILRESUME", 11);
        int receive = resume || !strncmp(line, "ZMAILUPLOAD", 11);
        if (receive)
            arg = line[11] ? line + 12 : "";
        else {
            if (!session_impl_number_arg(line + 14, &id, &tail) || id > VAULT_ID_MAX ||
                (*tail && *tail != ' ')) {
                session_impl_emit(s, "ERR vault syntax\r\n");
                return 1;
            }
            arg = *tail ? tail + 1 : "";
        }
        if (strlen(arg) > 512 || (*arg && !session_impl_safe_text(arg))) {
            session_impl_emit(s, "ERR vault syntax\r\n");
            return 1;
        }
        s->connection.zmodem_protocol = 0;
        s->connection.zmodem_receive = resume ? 8 : receive ? 4 : 5;
        s->connection.zmodem_id = id;
        strcpy(s->connection.zmodem_text, arg);
        s->connection.zmodem_start = 1;
        BoardRequest q = {0};
        q.op = '@';
        q.action = 1;
        session_impl_submit(s, &q);
        if (!s->core.pending)
            s->connection.zmodem_start = 0;
        return 1;
    }
    if (!strncmp(line, "ZUPLOADBATCHRESUME ", 19) || !strcmp(line, "ZUPLOADBATCHRESUME") ||
        !strncmp(line, "ZUPLOADBATCH ", 13) || !strcmp(line, "ZUPLOADBATCH") ||
        !strncmp(line, "ZRESUME ", 8) || !strcmp(line, "ZRESUME")) {
        if (!s->core.user) {
            session_impl_emit(s, "ERR login required\r\n");
            return 1;
        }
        if (!s->connection.zmodem_available || !s->connection.binary_allowed) {
            session_rtbbs_transfer_unavailable(s);
            return 1;
        }
        int batch_resume = !strncmp(line, "ZUPLOADBATCHRESUME", 18);
        int resume = !strncmp(line, "ZRESUME", 7);
        size_t prefix = batch_resume ? 18 : resume ? 7 : 12;
        const char *arg =
            line[prefix]
                ? line + prefix + 1
                : ((resume || batch_resume) ? vault_navigation_path(&rtbbs(s)->files.vault) : "-");
        size_t n = strcspn(arg, "|");
        if (!n || n > 48 || strlen(arg) > 289 || !session_impl_safe_text(arg)) {
            session_impl_emit(s, "ERR vault syntax\r\n");
            return 1;
        }
        s->connection.zmodem_protocol = 0;
        s->connection.zmodem_receive = batch_resume ? 9 : resume ? 7 : 6;
        s->connection.zmodem_id = 0;
        strcpy(s->connection.zmodem_text, arg);
        s->connection.zmodem_start = 1;
        BoardRequest q = {0};
        q.op = '@';
        session_impl_submit(s, &q);
        if (!s->core.pending)
            s->connection.zmodem_start = 0;
        return 1;
    }
    if (!strncmp(line, "ZUPLOADIN ", 10) || !strcmp(line, "ZUPLOAD") ||
        !strncmp(line, "ZUPLOAD ", 8) || !strncmp(line, "ZDOWNLOAD ", 10)) {
        if (!s->core.user) {
            session_impl_emit(s, "ERR login required\r\n");
            return 1;
        }
        if (!s->connection.zmodem_available || !s->connection.binary_allowed) {
            session_rtbbs_transfer_unavailable(s);
            return 1;
        }
        const char *arg = "";
        uint32_t id = 0;
        int receive = !strncmp(line, "ZUPLOAD", 7);
        if (!strncmp(line, "ZUPLOADIN ", 10)) {
            receive = 3;
            arg = line + 10;
            size_t n = strcspn(arg, "|");
            if (!n || n > 48 || (arg[n] && strlen(arg + n + 1) > 240)) {
                session_impl_emit(s, "ERR vault syntax\r\n");
                return 1;
            }
        } else if (receive)
            arg = line[7] ? line + 8 : "";
        else {
            const char *tail;
            if (!session_impl_number_arg(line + 10, &id, &tail) || id > VAULT_ID_MAX ||
                (*tail && *tail != ' ')) {
                session_impl_emit(s, "ERR vault syntax\r\n");
                return 1;
            }
            arg = *tail ? tail + 1 : "";
        }
        if (strlen(arg) > (receive == 3 ? 289u : 80u) || (*arg && !session_impl_safe_text(arg))) {
            session_impl_emit(s, "ERR vault syntax\r\n");
            return 1;
        }
        s->connection.zmodem_protocol = 0;
        s->connection.zmodem_receive = receive;
        s->connection.zmodem_id = id;
        strcpy(s->connection.zmodem_text, arg);
        s->connection.zmodem_start = 1;
        BoardRequest q = {0};
        q.op = '@';
        session_impl_submit(s, &q);
        if (!s->core.pending)
            s->connection.zmodem_start = 0;
        return 1;
    }
    if (!strcmp(line, "TRANSFER BINARY")) {
        if (!s->connection.binary_allowed) {
            session_impl_emit(s, "ERR binary negotiation\r\n");
            return 1;
        }
        if (!s->core.board_enabled || !s->core.user) {
            session_impl_emit(s, "ERR login required\r\n");
            return 1;
        }
        BoardRequest q = {0};
        q.op = '@';
        session_impl_submit(s, &q);
        return 1;
    }
    if (!strncmp(line, "MFILE", 5)) {
        if (rtbbs(s)->presentation.ui.enabled) {
            session_impl_emit(s, "ERR vault client\r\n");
            return 1;
        }
        BoardRequest q = {0};
        q.op = BOARD_MAIL_TRANSFER;
        snprintf(q.body, sizeof(q.body), "%s", line + 1);
        session_impl_submit(s, &q);
        return 1;
    }
    if (transfer_line_command(line)) {
        if (!s->core.board_enabled) {
            session_impl_emit(s, "ERR no board\r\n");
            return 1;
        }
        if (rtbbs(s)->presentation.ui.enabled) {
            session_impl_emit(s, "ERR vault client\r\n");
            return 1;
        }
        BoardRequest q = {0};
        q.op = '$';
        snprintf(q.body, sizeof(q.body), "%s", line);
        session_impl_submit(s, &q);
        return 1;
    }

    return 0;
}

int session_impl_mail_batch_command(Session *s, char *line) {
    if (!strcmp(line, "ZMAILUPLOADBATCH") || !strncmp(line, "ZMAILUPLOADBATCH ", 17) ||
        !strcmp(line, "ZMAILRESUMEBATCH") || !strncmp(line, "ZMAILRESUMEBATCH ", 17)) {
        if (!s->core.user) {
            session_impl_emit(s, "ERR login required\r\n");
            return 1;
        }
        if (!s->connection.zmodem_available || !s->connection.binary_allowed) {
            session_rtbbs_transfer_unavailable(s);
            return 1;
        }
        const char *description = line[16] ? line + 17 : "";
        if (strlen(description) > 80 || (*description && !session_impl_safe_text(description))) {
            session_impl_emit(s, "ERR command\r\n");
            return 1;
        }
        s->connection.zmodem_protocol = 0;
        s->connection.zmodem_receive = line[5] == 'R' ? 12 : 11;
        s->connection.zmodem_id = 0;
        snprintf(s->connection.zmodem_text, sizeof(s->connection.zmodem_text), "%s", description);
        s->connection.zmodem_start = 1;
        BoardRequest q = {0};
        q.op = '@';
        q.action = 1;
        session_impl_submit(s, &q);
        if (!s->core.pending)
            s->connection.zmodem_start = 0;
        return 1;
    }

    return 0;
}

int session_impl_mail_batch_result(Session *s, const BoardResult *completion, uint64_t now) {
    (void)now;
    if (completion->feedback.mail_batch) {
        BatchIds ids = {.count = completion->feedback.count};
        memcpy(ids.ids, completion->feedback.ids, sizeof(ids.ids));
        if (ids.count &&
            batch_format_ids(&ids, s->connection.zmodem_text, sizeof(s->connection.zmodem_text))) {
            s->connection.zmodem_receive = 10;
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
            int uploading = mode == 6 || mode == 9 || mode == 11 || mode == 12;
            int downloading = mode == 2 || mode == 10;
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
