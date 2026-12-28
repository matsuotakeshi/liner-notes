#include "transfer_line.h"
#include "download_line.h"
#include "command_word.h"
#include "transfer_payload.h"
#include "decimal_input.h"
#include "hex_lower.h"
#include "vault_reply.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <openssl/evp.h>

uint32_t transfer_line_file_id(const char *argument) {
    char *end;
    unsigned long id = strtoul(argument, &end, 10);
    if (end == argument || *end || !id || id > VAULT_ID_MAX) {
        return 0;
    }
    return (uint32_t)id;
}

typedef struct {
    const char *name;
    TransferOperation operation;
    size_t tokens;
    size_t byte_limit;
} LineCommand;

/** Match only the verb here. The router must still forward malformed argument
 * lists so the worker can report the error after resolving the principal. */
static const LineCommand *line_command(const char *line) {
    static const LineCommand commands[] = {
        {"FILECHECK", TRANSFER_CHECK, 2, 0},
        {"FILESTART", TRANSFER_START, 5, 0},
        {"FILESTARTIN", TRANSFER_START, 6, 0},
        {"FILEMETA", TRANSFER_INFO, 2, 0},
        {"FILEGET", TRANSFER_READ, 3, VAULT_CHUNK},
        {"FILEGETBLOCK", TRANSFER_READ, 3, VAULT_BLOCK},
        {"FILEPUT", TRANSFER_WRITE, 4, TRANSFER_LINE_CHUNK},
        {"FILEPUTBLOCK", TRANSFER_WRITE, 4, VAULT_BLOCK},
        {"FILESTATUS", TRANSFER_STATUS, 2, 0},
        {"FILEFINISH", TRANSFER_FINISH, 2, 0},
        {"FILECANCEL", TRANSFER_CANCEL, 2, 0},
    };
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
        if (command_exact_argument(line, commands[i].name, NULL)) {
            return &commands[i];
        }
    }
    return NULL;
}

int transfer_line_command(const char *s) {
    return download_line_match(s).verb != DOWNLOAD_OTHER || line_command(s) != NULL;
}

typedef struct {
    const char *text;
    size_t length;
} LineField;

/* Keep the scratch space independent of the largest permitted file block.
 * Only the final slice may contain padding. Re-encoding rejects noncanonical
 * pad bits and any whitespace tolerated by the library decoder. */
enum { ENCODED_SLICE = 4096 };

static size_t decode_slice(const char *s, size_t length, int final, unsigned char *out,
                           size_t available) {
    if (!length || length > ENCODED_SLICE || length % 4) {
        return 0;
    }
    unsigned char decoded[ENCODED_SLICE / 4 * 3];
    unsigned char canonical[ENCODED_SLICE + 1];
    int n = EVP_DecodeBlock(decoded, (const unsigned char *)s, (int)length);
    if (n != (int)(length / 4 * 3)) {
        return 0;
    }
    if (final) {
        n -= (s[length - 1] == '=') + (s[length - 2] == '=');
    }
    if ((size_t)n > available || EVP_EncodeBlock(canonical, decoded, n) != (int)length ||
        memcmp(canonical, s, length)) {
        return 0;
    }
    memcpy(out, decoded, (size_t)n);
    return (size_t)n;
}

/* Write only into the private request under construction. A failed parse
 * discards that request, including any complete slices preceding the error. */
static int decode(LineField field, unsigned char *out, size_t max, size_t *count) {
    const char *s = field.text;
    if (field.length == 1 && *s == '-') {
        *count = 0;
        return 1;
    }
    size_t remaining = field.length;
    if (!remaining || remaining % 4 || remaining > (max + 2) / 3 * 4) {
        return 0;
    }
    size_t used = 0;
    while (remaining) {
        size_t length = remaining < ENCODED_SLICE ? remaining : ENCODED_SLICE;
        size_t n = decode_slice(s, length, length == remaining, out + used, max - used);
        if (!n) {
            return 0;
        }
        used += n;
        s += length;
        remaining -= length;
    }
    *count = used;
    return 1;
}

/* Borrow fields only until parse_request returns. Decimal parsing can stop
 * at the space or NUL following a field. Binary and text decoders need the
 * exact byte length, without either delimiter. */
static size_t split_request(const char *line, LineField *fields, size_t capacity) {
    enum { LINE_BYTES_MAX = 90000 };
    size_t count = 0;
    size_t start = 0;
    for (size_t i = 0; i <= LINE_BYTES_MAX; i++) {
        if (line[i] && line[i] != ' ') {
            continue;
        }
        if (start == i || count == capacity) {
            return 0;
        }
        fields[count++] = (LineField){line + start, i - start};
        if (!line[i]) {
            return count;
        }
        start = i + 1;
    }
    return 0;
}

static int number_field(LineField field, uint32_t minimum, uint32_t maximum, uint32_t *out) {
    uint32_t value;
    if (decimal_prefix(field.text, minimum, maximum, &value) != field.text + field.length) {
        return 0;
    }
    *out = value;
    return 1;
}

/* The zero-initialized request reserves one more byte than each text limit. */
static int text_field(LineField token, char *out, size_t limit, int required) {
    size_t size;
    return decode(token, (unsigned char *)out, limit, &size) && (!required || size) &&
           !memchr(out, 0, size);
}

_Static_assert(sizeof(((TransferRequest *)0)->name) > VAULT_NAME_BYTES,
               "name must have room for its terminator");
_Static_assert(sizeof(((TransferRequest *)0)->description) > VAULT_DESCRIPTION_BYTES,
               "description must have room for its terminator");
_Static_assert(sizeof(((TransferRequest *)0)->category) > VAULT_CATEGORY_BYTES,
               "category must have room for its terminator");

static int parse_start(const LineField *tokens, size_t count, TransferRequest *q) {
    return number_field(tokens[1], 0, VAULT_MAX_BYTES, &q->size) &&
           hex_lower_decode_span(tokens[2].text, tokens[2].length, q->sha256, sizeof(q->sha256)) &&
           text_field(tokens[3], q->name, VAULT_NAME_BYTES, 1) &&
           text_field(tokens[4], q->description, VAULT_DESCRIPTION_BYTES, 0) &&
           (count == 5 || text_field(tokens[5], q->category, VAULT_CATEGORY_BYTES, 0));
}

static int parse_file_request(const LineCommand *command, const LineField *tokens,
                              TransferRequest *q) {
    if (!number_field(tokens[1], 1, VAULT_ID_MAX, &q->id)) {
        return 0;
    }
    switch (command->operation) {
    case TRANSFER_READ:
        q->count = command->byte_limit;
        return number_field(tokens[2], 0, VAULT_MAX_BYTES, &q->offset);
    case TRANSFER_WRITE:
        return number_field(tokens[2], 0, VAULT_MAX_BYTES, &q->offset) &&
               decode(tokens[3], q->bytes, command->byte_limit, &q->count) && q->count;
    case TRANSFER_INFO:
    case TRANSFER_STATUS:
    case TRANSFER_FINISH:
    case TRANSFER_CANCEL:
        return 1;
    default:
        return 0;
    }
}

static int parse_request(const char *line, TransferRequest *q) {
    LineField tokens[6];
    const LineCommand *command = line_command(line);
    if (!command) {
        return 0;
    }
    size_t count = split_request(line, tokens, sizeof(tokens) / sizeof(tokens[0]));
    if (count != command->tokens) {
        return 0;
    }
    q->operation = command->operation;
    if (q->operation == TRANSFER_CHECK) {
        return text_field(tokens[1], q->category, VAULT_CATEGORY_BYTES, 0);
    }
    if (q->operation == TRANSFER_START) {
        return parse_start(tokens, count, q);
    }
    return parse_file_request(command, tokens, q);
}

static VaultResult format_reply(const TransferRequest *q, const TransferReply *reply, char *out,
                                size_t capacity) {
    char digest[65];
    if (q->operation == TRANSFER_INFO || q->operation == TRANSFER_FINISH) {
        hex_lower_encode(digest, reply->entry.sha256, sizeof(reply->entry.sha256));
        snprintf(out, capacity,
                 q->operation == TRANSFER_INFO ? "FILE %u %u %s\r\nEND FILE\r\n"
                                               : "UPLOADED %u %u %s\r\n",
                 reply->entry.id, reply->entry.size, digest);
    } else if (q->operation == TRANSFER_READ) {
        if (reply->count > VAULT_BLOCK) {
            return VAULT_STORAGE;
        }
        int header = snprintf(out, capacity, "FILEDATA %u %u %zu ", q->id, q->offset, reply->count);
        transfer_payload_end(out, capacity, header, reply->bytes, reply->count);
    } else if (q->operation == TRANSFER_START) {
        snprintf(out, capacity, "UPLOAD %u\r\n", reply->id);
    } else if (q->operation == TRANSFER_WRITE) {
        vault_reply_received(out, capacity, q->id, reply->received);
    } else if (q->operation == TRANSFER_STATUS) {
        hex_lower_encode(digest, reply->upload.sha256, sizeof(reply->upload.sha256));
        snprintf(out, capacity, "UPLOADSTATUS %u %s %u %u %s\r\n", q->id,
                 reply->upload.state == VAULT_UPLOAD_ACTIVE      ? "ACTIVE"
                 : reply->upload.state == VAULT_UPLOAD_COMMITTED ? "COMMITTED"
                                                                 : "CANCELLED",
                 reply->upload.received, reply->upload.size, digest);
    } else if (q->operation == TRANSFER_CHECK) {
        snprintf(out, capacity, "FILEBOARD READY\r\n");
    } else {
        vault_reply_cancelled(out, capacity, q->id);
    }
    return VAULT_OK;
}

VaultResult transfer_line_result(TransferBackend backend, const Principal *p, const char *line,
                                 char *out, size_t capacity, uint32_t *started) {
    if (started) {
        *started = 0;
    }
    TransferRequest q = {0};
    TransferReply reply = {0};
    VaultResult r = VAULT_INVALID;
    if (parse_request(line, &q) && backend.execute) {
        r = backend.execute(backend.context, p, &q, &reply);
    }
    if (r == VAULT_OK) {
        r = format_reply(&q, &reply, out, capacity);
    }
    if (r != VAULT_OK) {
        snprintf(out, capacity, "%s", vault_error_line(r, VAULT_REPLY_TRANSFER));
        return r;
    }
    if (started && q.operation == TRANSFER_START) {
        *started = reply.id;
    }
    return VAULT_OK;
}

void transfer_line_execute(TransferBackend backend, const Principal *p, const char *line, char *out,
                           size_t capacity) {
    (void)transfer_line_result(backend, p, line, out, capacity, NULL);
}
