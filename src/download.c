#include "download.h"
#include "download_line.h"
#include "transfer_payload.h"
#include "download_report.h"
#include "vault_reply.h"
#include "hex_lower.h"
#include "reply_text.h"
#include <string.h>
#include <stdio.h>
#include <inttypes.h>

/* Ticket failures belong to the download protocol. For vault failures keep
 * the same line-v1 spelling and CRLF as the upload and read adapters. */
static const char *download_error_line(DownloadOutcome status) {
    switch (status) {
    case DOWNLOAD_DENIED:
        return vault_error_line(VAULT_DENIED, VAULT_REPLY_TRANSFER);
    case DOWNLOAD_NOT_FOUND:
        return vault_error_line(VAULT_NOT_FOUND, VAULT_REPLY_TRANSFER);
    case DOWNLOAD_BUSY:
        return vault_error_line(VAULT_BUSY, VAULT_REPLY_TRANSFER);
    case DOWNLOAD_STORAGE:
        return vault_error_line(VAULT_STORAGE, VAULT_REPLY_TRANSFER);
    case DOWNLOAD_TICKET:
        return "ERR download ticket\r\n";
    default:
        return vault_error_line(VAULT_INVALID, VAULT_REPLY_TRANSFER);
    }
}

static DownloadOutcome open_reply(Vault *v, const Principal *p, const char *args,
                                  const char *protocol, char *out, size_t size) {
    uint32_t id;
    int n = 0;
    if (sscanf(args, "%u%n", &id, &n) != 1 || args[n]) {
        return DOWNLOAD_INVALID;
    }
    DownloadOpened opened;
    DownloadOutcome status =
        download_core_open(v, p, id, download_protocol_parse(protocol), &opened);
    if (status == DOWNLOAD_OK) {
        char hash[65];
        vault_hex(opened.sha256, hash);
        snprintf(out, size, "DOWNLOAD %s %u %s\r\n", opened.token, opened.size, hash);
    }
    return status;
}

static DownloadOutcome fetch_reply(Vault *v, const Principal *p, DownloadLine command, char *out,
                                   size_t size) {
    char token[33];
    uint32_t offset;
    int n = 0;
    if (sscanf(command.arguments, "%32s %u%n", token, &offset, &n) != 2 || command.arguments[n]) {
        return DOWNLOAD_INVALID;
    }
    size_t limit = command.verb == DOWNLOAD_FETCH_BLOCK ? VAULT_BLOCK : VAULT_CHUNK;
    DownloadBlock data;
    DownloadOutcome status = download_core_fetch(v, p, token, offset, limit, &data);
    if (status == DOWNLOAD_OK) {
        int header = snprintf(out, size, "DOWNLOADDATA %u %zu ", data.offset, data.size);
        transfer_payload_end(out, size, header, data.bytes, data.size);
    }
    return status;
}

static DownloadOutcome finish_reply(Vault *v, const Principal *p, const char *args, char *out,
                                    size_t size, uint32_t *downloaded_file) {
    char token[33], hash[65];
    int n = 0;
    if (sscanf(args, "%32s %64s%n", token, hash, &n) != 2 || args[n]) {
        return DOWNLOAD_INVALID;
    }
    /* The Core checks the ticket and current file before the digest. */
    DownloadDigest digest = {0};
    digest.valid = hex_lower_decode(hash, digest.bytes, sizeof(digest.bytes));
    DownloadCompleted completed;
    DownloadOutcome status = download_core_finish(v, p, token, &digest, &completed);
    if (status == DOWNLOAD_OK) {
        *downloaded_file = completed.file;
        snprintf(out, size, "DOWNLOADED %u\r\n", completed.file);
    }
    return status;
}

static DownloadOutcome abort_reply(const Principal *p, const char *args, char *out, size_t size) {
    char token[33];
    int n = 0;
    if (sscanf(args, "%32s%n", token, &n) != 1 || args[n]) {
        return DOWNLOAD_INVALID;
    }
    DownloadOutcome status = download_core_abort(p, token);
    if (status == DOWNLOAD_OK) {
        snprintf(out, size, "DOWNLOAD ABORTED\r\n");
    }
    return status;
}

int downloads_command_result(Vault *v, const Principal *p, const char *line, const char *protocol,
                             char *out, size_t size, int *failed, uint32_t *downloaded_file) {
    *failed = 0;
    *downloaded_file = 0;
    DownloadLine command = download_line_match(line);
    const char *args = command.arguments;
    if (!args) {
        return 0;
    }
    DownloadOutcome status = download_core_access(p);
    if (status == DOWNLOAD_OK) {
        switch (command.verb) {
        case DOWNLOAD_OPEN:
            status = open_reply(v, p, args, protocol, out, size);
            break;
        case DOWNLOAD_FETCH:
        case DOWNLOAD_FETCH_BLOCK:
            status = fetch_reply(v, p, command, out, size);
            break;
        case DOWNLOAD_DONE:
            status = finish_reply(v, p, args, out, size, downloaded_file);
            break;
        case DOWNLOAD_ABORT:
            status = abort_reply(p, args, out, size);
            break;
        default:
            status = DOWNLOAD_INVALID;
            break;
        }
    }
    if (status != DOWNLOAD_OK) {
        *failed = 1;
        snprintf(out, size, "%s", download_error_line(status));
    }
    return 1;
}

static void append_history_rows(ReplyText *reply, const DownloadHistory *page) {
    reply_append(reply, "FILEHISTORY\r\n");
    for (size_t i = 0; i < page->count; i++) {
        const DownloadHistoryRow *r = &page->rows[i];
        reply_append(reply, "DOWNLOADROW %zu %u %s %" PRIu64 " %u %s\r\n", r->sequence,
                     r->file, r->subject, r->at, r->size, r->protocol);
    }
}

static void append_stats_rows(ReplyText *reply, const DownloadStats *page) {
    reply_append(reply, "FILESTATS\r\n");
    for (size_t i = 0; i < page->count; i++) {
        reply_append(reply, "DOWNLOADCOUNT %u %" PRIu64 "\r\n", page->rows[i].file,
                     page->rows[i].count);
    }
}

int downloads_report_page(Vault *v, const Principal *p, int history, uint32_t file, uint32_t cursor,
                          char *out, size_t size, uint32_t *next) {
    *next = 0;
    DownloadReport report;
    DownloadOutcome status = download_report_read(v, p, history, file, cursor, &report);
    if (status != DOWNLOAD_OK) {
        snprintf(out, size, "%s", download_error_line(status));
        return 0;
    }
    ReplyText reply = {.text = out, .capacity = size};
    if (report.history) {
        append_history_rows(&reply, &report.data.history);
    } else {
        append_stats_rows(&reply, &report.data.stats);
    }
    size_t continuation = download_report_next(&report);
    reply_append(&reply, "END NEXT %zu\r\n", continuation);
    if (reply.failed) {
        if (size) {
            out[0] = '\0';
        }
        return 0;
    }
    *next = (uint32_t)continuation;
    return 1;
}

void downloads_report(Vault *v, const Principal *p, int history, uint32_t file, uint32_t cursor,
                      char *out, size_t size) {
    uint32_t next;
    (void)downloads_report_page(v, p, history, file, cursor, out, size, &next);
}

int downloads_command(Vault *v, const Principal *p, const char *line, const char *protocol,
                      char *out, size_t size) {
    int failed;
    uint32_t file;
    return downloads_command_result(v, p, line, protocol, out, size, &failed, &file);
}
