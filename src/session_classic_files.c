#define _POSIX_C_SOURCE 200809L
#include "runtime_limits.h"
#include "session_classic_internal.h"
#include "bounded_text.h"
#include "command_word.h"
#include "session_transfer_keys.h"

static void classic_file_action(Session *s, const char *line) {
    char text[INPUT_LINE_MAX + 128];
    if (!strcmp(line, "0")) {
        rtbbs(s)->files.file_selected = 0;
        session_impl_prompt(s);
        return;
    }
    if (!strcmp(line, "E")) {
        session_rtbbs_file_prompt(s, CI_FILE_DESC);
        return;
    }
    if (!strcmp(line, "K")) {
        session_rtbbs_file_prompt(s, CI_FILE_DELETE);
        return;
    }
    if (!strcmp(line, "B")) {
        snprintf(text, sizeof(text), "BATCH ADD %u", rtbbs(s)->files.file_selected);
    } else if (!strcmp(line, "T")) {
        snprintf(text, sizeof(text), "FILETYPE %u", rtbbs(s)->files.file_selected);
    } else {
        if (!*line || line[1] ||
            !session_transfer_key(TRANSFER_KEYS_CLASSIC, *line, &s->connection.transfer_protocol)) {
            rtbbs(s)->presentation.classic_input = CI_FILE_ACTION;
            session_impl_prompt(s);
            return;
        }
        snprintf(text, sizeof(text), "DOWNLOAD %u", rtbbs(s)->files.file_selected);
    }
    classic_run(s, text);
}

/* Only the batch menu accepts single-key choices. Follow-up prompts pass
 * filenames, paths and patterns through unchanged. */
static void classic_batch_choice(Session *s, const char *line) {
    int prompt = CI_BATCH;
    switch (*line && !line[1] ? *line : 0) {
    case '1':
        prompt = CI_BATCH_ADD;
        break;
    case '2':
        prompt = CI_BATCH_REMOVE;
        break;
    case '3':
        prompt = CI_BATCH_MATCH;
        break;
    case '4':
    case 'L':
        classic_run(s, "BATCH LIST");
        return;
    case '5':
    case 'C':
        prompt = CI_BATCH_CLEAR;
        break;
    case '6':
    case 'D':
        s->connection.upload_batch = 1;
        prompt = CI_SEND_PROTOCOL;
        break;
    case 'M':
        prompt = CI_BATCH_COPY;
        break;
    case '0':
        rtbbs(s)->files.batch_screen = 0;
        session_impl_prompt(s);
        return;
    }
    session_rtbbs_file_prompt(s, prompt);
}

static void classic_batch_input(Session *s, int mode, const char *line) {
    char text[INPUT_LINE_MAX + 128];
    if (mode == CI_BATCH_COPY) {
        snprintf(text, sizeof(text), "BATCH COPY %s",
                 *line ? line : (vault_navigation_path(&rtbbs(s)->files.vault)));
        classic_run(s, text);
        return;
    }
    if (mode == CI_BATCH_CLEAR) {
        if (!strcmp(line, "Y") || !strcmp(line, "y")) {
            classic_run(s, "BATCH CLEAR");
        } else {
            session_impl_prompt(s);
        }
        return;
    }
    snprintf(text, sizeof(text), "BATCH %s %s",
             mode == CI_BATCH_ADD      ? "ADD"
             : mode == CI_BATCH_REMOVE ? "REMOVE"
                                       : "MATCH",
             line);
    classic_run(s, text);
}

static void classic_protocol_input(Session *s, int mode, const char *line) {
    unsigned selected = s->connection.transfer_protocol;
    if (*line) {
        char protocol[32];
        snprintf(protocol, sizeof(protocol), "%s", line);
        command_upper_bytes(protocol, protocol, strlen(protocol));
        if (*line >= '1' && *line <= '8' && !line[1]) {
            selected = (unsigned)(*line - '1');
        } else if (!transfer_protocol_parse(protocol, TRANSFER_UPPER, &selected)) {
            session_rtbbs_file_prompt(s, mode);
            return;
        }
    }
    if (s->connection.upload_batch && transfer_single_file_only(selected)) {
        session_rtbbs_file_prompt(s, mode);
        return;
    }
    s->connection.transfer_protocol = selected;
    if (mode == CI_SEND_PROTOCOL) {
        classic_run(s, "BATCH SEND");
        return;
    }
    session_rtbbs_file_prompt(s, CI_UPLOAD);
}

static void classic_upload_input(Session *s, int mode, const char *line) {
    char text[INPUT_LINE_MAX + 128];
    if (mode == CI_FILENAME) {
        if (!*line || !bounded_text_line(line, sizeof(s->connection.upload_filename) - 1) ||
            strpbrk(line, "/\\:|") || !strcmp(line, ".") || !strcmp(line, "..")) {
            session_rtbbs_file_prompt(s, CI_FILENAME);
            return;
        }
        strcpy(s->connection.upload_filename, line);
        session_rtbbs_file_prompt(s, CI_FILESIZE);
        return;
    }
    if (mode == CI_FILESIZE) {
        uint32_t bytes;
        if (!classic_count(line, &bytes) || bytes > ln_file_byte_limit()) {
            session_rtbbs_file_prompt(s, CI_FILESIZE);
            return;
        }
        snprintf(text, sizeof(text), "UPLOAD %s|%s|%u|%s",
                 vault_navigation_path(&rtbbs(s)->files.vault), s->connection.upload_filename,
                 bytes, s->connection.upload_description);
        classic_run(s, text);
        return;
    }
    if (!bounded_text_pipe_field(line, sizeof(s->connection.upload_description) - 1)) {
        session_rtbbs_file_prompt(s, CI_UPLOAD);
        return;
    }
    strcpy(s->connection.upload_description, line);
    if (transfer_single_file_only(s->connection.transfer_protocol)) {
        session_rtbbs_file_prompt(s, CI_FILENAME);
        return;
    }
    snprintf(text, sizeof(text), "%s %s|%s", s->connection.upload_batch ? "UPLOADBATCH" : "UPLOAD",
             vault_navigation_path(&rtbbs(s)->files.vault), line);
    classic_run(s, text);
}

int session_classic_transfer_input(Session *s, int mode, const char *line) {
    switch (mode) {
    case CI_BATCH:
        classic_batch_choice(s, line);
        break;
    case CI_BATCH_COPY:
    case CI_BATCH_CLEAR:
    case CI_BATCH_ADD:
    case CI_BATCH_REMOVE:
    case CI_BATCH_MATCH:
        classic_batch_input(s, mode, line);
        break;
    case CI_FILE_ACTION:
        classic_file_action(s, line);
        break;
    case CI_PROTOCOL:
    case CI_SEND_PROTOCOL:
        classic_protocol_input(s, mode, line);
        break;
    case CI_UPLOAD:
    case CI_FILENAME:
    case CI_FILESIZE:
        classic_upload_input(s, mode, line);
        break;
    default:
        return 0;
    }
    return 1;
}
