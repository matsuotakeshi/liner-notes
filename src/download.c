#include "download.h"
#include "download_line.h"
#include "download_core.h"
#include "hex_lower.h"
#include "reply_text.h"
#include <string.h>
#include <stdio.h>
#include <inttypes.h>
#include <openssl/evp.h>

static const char *download_error(DownloadOutcome r) {
    switch (r) {
    case DOWNLOAD_DENIED:
        return "ERR vault denied";
    case DOWNLOAD_NOT_FOUND:
        return "ERR no file";
    case DOWNLOAD_BUSY:
        return "ERR vault busy";
    case DOWNLOAD_STORAGE:
        return "ERR vault storage";
    case DOWNLOAD_TICKET:
        return "ERR download ticket";
    default:
        return "ERR vault syntax";
    }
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
    if (status != DOWNLOAD_OK) {
        goto fail;
    }
    status = DOWNLOAD_INVALID;
    char token[33] = {0};
    char hash[65] = {0};
    uint32_t id = 0;
    uint32_t offset = 0;
    int n = 0;
    if (command.verb == DOWNLOAD_OPEN) {
        if (sscanf(args, "%u%n", &id, &n) != 1 || args[n]) {
            goto fail;
        }
        DownloadOpened opened;
        status = download_core_open(v, p, id, download_protocol_parse(protocol), &opened);
        if (status != DOWNLOAD_OK) {
            goto fail;
        }
        vault_hex(opened.sha256, hash);
        snprintf(out, size, "DOWNLOAD %s %u %s\r\n", opened.token, opened.size, hash);
        return 1;
    }
    if (command.verb == DOWNLOAD_FETCH_BLOCK || command.verb == DOWNLOAD_FETCH) {
        int block = command.verb == DOWNLOAD_FETCH_BLOCK;
        if (sscanf(args, "%32s %u%n", token, &offset, &n) != 2 || args[n]) {
            goto fail;
        }
        DownloadBlock data;
        status = download_core_fetch(v, p, token, offset, block ? VAULT_BLOCK : VAULT_CHUNK, &data);
        if (status != DOWNLOAD_OK) {
            goto fail;
        }
        unsigned char encoded[(VAULT_BLOCK + 2) / 3 * 4 + 1];
        EVP_EncodeBlock(encoded, data.bytes, (int)data.size);
        snprintf(out, size, "DOWNLOADDATA %u %zu %s\r\n", data.offset, data.size,
                 data.size ? (char *)encoded : "-");
        return 1;
    }
    if (command.verb == DOWNLOAD_DONE) {
        if (sscanf(args, "%32s %64s%n", token, hash, &n) != 2 || args[n]) {
            goto fail;
        }
        DownloadDigest digest = {0};
        digest.valid = hex_lower_decode(hash, digest.bytes, sizeof(digest.bytes));
        DownloadCompleted completed;
        status = download_core_finish(v, p, token, &digest, &completed);
        if (status != DOWNLOAD_OK) {
            goto fail;
        }
        *downloaded_file = completed.file;
        snprintf(out, size, "DOWNLOADED %u\r\n", completed.file);
        return 1;
    }
    if (command.verb != DOWNLOAD_ABORT || sscanf(args, "%32s%n", token, &n) != 1 || args[n]) {
        goto fail;
    }
    status = download_core_abort(p, token);
    if (status != DOWNLOAD_OK) {
        goto fail;
    }
    snprintf(out, size, "DOWNLOAD ABORTED\r\n");
    return 1;
fail:
    *failed = 1;
    snprintf(out, size, "%s\r\n", download_error(status));
    return 1;
}
int downloads_report_page(Vault *v, const Principal *p, int history, uint32_t file, uint32_t cursor,
                          char *out, size_t size, uint32_t *next) {
    *next = 0;
    ReplyText reply = {.text = out, .capacity = size};
    size_t continuation;
    DownloadOutcome status;
    if (history) {
        DownloadHistory page;
        status = download_core_history(p, file, cursor, &page);
        if (status != DOWNLOAD_OK) {
            goto fail;
        }
        reply_append(&reply, "FILEHISTORY\r\n");
        for (size_t i = 0; i < page.count; i++) {
            const DownloadHistoryRow *r = &page.rows[i];
            reply_append(&reply, "DOWNLOADROW %zu %u %s %" PRIu64 " %u %s\r\n", r->sequence,
                         r->file, r->subject, r->at, r->size, r->protocol);
        }
        continuation = page.next;
    } else {
        DownloadStats page;
        status = download_core_stats(v, p, file, cursor, &page);
        if (status != DOWNLOAD_OK) {
            goto fail;
        }
        reply_append(&reply, "FILESTATS\r\n");
        for (size_t i = 0; i < page.count; i++) {
            reply_append(&reply, "DOWNLOADCOUNT %u %" PRIu64 "\r\n", page.rows[i].file,
                         page.rows[i].count);
        }
        continuation = page.next;
    }
    reply_append(&reply, "END NEXT %zu\r\n", continuation);
    if (reply.failed) {
        if (size) {
            out[0] = '\0';
        }
        return 0;
    }
    *next = (uint32_t)continuation;
    return 1;
fail:
    snprintf(out, size, "%s\r\n", download_error(status));
    return 0;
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
