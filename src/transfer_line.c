#include "transfer_line.h"
#include "vault_reply.h"
#include <stdio.h>
#include <string.h>
#include <openssl/evp.h>
static void hex(const unsigned char hash[32], char out[65]) {
    static const char digits[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[i * 2] = digits[hash[i] >> 4];
        out[i * 2 + 1] = digits[hash[i] & 15];
    }
    out[64] = 0;
}
int transfer_line_command(const char *s) {
    static const char *names[] = {"FILEOPEN",     "FILEFETCH",  "FILEFETCHBLOCK", "FILEPUTBLOCK",
                                  "FILEGETBLOCK", "FILEDONE",   "FILEABORT",      "FILECHECK",
                                  "FILEMETA",     "FILEGET",    "FILESTART",      "FILESTARTIN",
                                  "FILEPUT",      "FILESTATUS", "FILEFINISH",     "FILECANCEL"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        size_t n = strlen(names[i]);
        if (!strncmp(s, names[i], n) && (!s[n] || s[n] == ' '))
            return 1;
    }
    return 0;
}
static int number(const char *s, uint32_t max, uint32_t *out) {
    uint64_t n = 0;
    if (!*s)
        return 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9')
            return 0;
        n = n * 10 + (unsigned)(*s - '0');
        if (n > max)
            return 0;
    }
    *out = (uint32_t)n;
    return 1;
}
static int hash(const char *s, unsigned char out[32]) {
    if (strlen(s) != 64)
        return 0;
    for (int i = 0; i < 32; i++) {
        unsigned n = 0;
        for (int j = 0; j < 2; j++) {
            unsigned c = (unsigned char)s[2 * i + j];
            if (c >= '0' && c <= '9')
                c -= '0';
            else if (c >= 'a' && c <= 'f')
                c = c - 'a' + 10;
            else
                return 0;
            n = n * 16 + c;
        }
        out[i] = (unsigned char)n;
    }
    return 1;
}
static int decode(const char *s, unsigned char *out, size_t max, size_t *count) {
    if (!strcmp(s, "-")) {
        *count = 0;
        return 1;
    }
    size_t len = strlen(s);
    unsigned char decoded[VAULT_BLOCK + 3], canonical[(VAULT_BLOCK + 2) / 3 * 4 + 1];
    if (!len || len > (VAULT_BLOCK + 2) / 3 * 4 || len % 4)
        return 0;
    int n = EVP_DecodeBlock(decoded, (const unsigned char *)s, (int)len);
    if (n < 0)
        return 0;
    if (s[len - 1] == '=')
        n--;
    if (s[len - 2] == '=')
        n--;
    if (n < 0 || (size_t)n > max)
        return 0;
    EVP_EncodeBlock(canonical, decoded, n);
    if (strcmp((char *)canonical, s))
        return 0;
    memcpy(out, decoded, (size_t)n);
    *count = (size_t)n;
    return 1;
}
/* Token pointers borrow the caller's mutable copy for this request only. */
static size_t split_request(char *cur, char **tokens, size_t capacity) {
    size_t n = 0;
    while (*cur) {
        if (n == capacity || *cur == ' ') {
            return 0;
        }
        tokens[n++] = cur;
        char *space = strchr(cur, ' ');
        if (!space) {
            break;
        }
        *space = 0;
        cur = space + 1;
        if (!*cur) {
            return 0;
        }
    }
    return n;
}

/* The zero-initialized request reserves one more byte than each text limit. */
static int text_field(const char *token, char *out, size_t limit, int required) {
    size_t size;
    return decode(token, (unsigned char *)out, limit, &size) && (!required || size) &&
           !memchr(out, 0, size);
}

static int parse_start(char *const *tokens, size_t n, TransferRequest *q) {
    int category = !strcmp(tokens[0], "FILESTARTIN");
    if (n != (category ? 6u : 5u) || !number(tokens[1], VAULT_MAX_BYTES, &q->size) ||
        !hash(tokens[2], q->sha256) || !text_field(tokens[3], q->name, 100, 1) ||
        !text_field(tokens[4], q->description, 240, 0) ||
        (category && !text_field(tokens[5], q->category, 48, 0))) {
        return 0;
    }
    q->operation = TRANSFER_START;
    return 1;
}

static int parse_file_request(char *const *tokens, size_t n, TransferRequest *q) {
    const char *command = tokens[0];
    if (!number(tokens[1], VAULT_ID_MAX, &q->id) || !q->id) {
        return 0;
    }
    if (!strcmp(command, "FILEGET") || !strcmp(command, "FILEGETBLOCK")) {
        if (n != 3 || !number(tokens[2], VAULT_MAX_BYTES, &q->offset)) {
            return 0;
        }
        q->operation = TRANSFER_READ;
        q->count = !strcmp(command, "FILEGETBLOCK") ? VAULT_BLOCK : VAULT_CHUNK;
    } else if (!strcmp(command, "FILEPUT") || !strcmp(command, "FILEPUTBLOCK")) {
        size_t limit = !strcmp(command, "FILEPUTBLOCK") ? VAULT_BLOCK : TRANSFER_LINE_CHUNK;
        if (n != 4 || !number(tokens[2], VAULT_MAX_BYTES, &q->offset) ||
            !decode(tokens[3], q->bytes, limit, &q->count) || !q->count) {
            return 0;
        }
        q->operation = TRANSFER_WRITE;
    } else if (n != 2) {
        return 0;
    } else if (!strcmp(command, "FILEMETA")) {
        q->operation = TRANSFER_INFO;
    } else if (!strcmp(command, "FILESTATUS")) {
        q->operation = TRANSFER_STATUS;
    } else if (!strcmp(command, "FILEFINISH")) {
        q->operation = TRANSFER_FINISH;
    } else if (!strcmp(command, "FILECANCEL")) {
        q->operation = TRANSFER_CANCEL;
    } else {
        return 0;
    }
    return 1;
}

static int parse_request(const char *line, TransferRequest *q) {
    char copy[90001];
    char *tokens[6];
    if (strlen(line) >= sizeof(copy)) {
        return 0;
    }
    strcpy(copy, line);
    size_t n = split_request(copy, tokens, sizeof(tokens) / sizeof(tokens[0]));
    if (n < 2) {
        return 0;
    }
    if (!strcmp(tokens[0], "FILECHECK")) {
        if (n != 2 || !text_field(tokens[1], q->category, 48, 0)) {
            return 0;
        }
        q->operation = TRANSFER_CHECK;
        return 1;
    }
    if (!strcmp(tokens[0], "FILESTART") || !strcmp(tokens[0], "FILESTARTIN")) {
        return parse_start(tokens, n, q);
    }
    return parse_file_request(tokens, n, q);
}

static VaultResult format_reply(const TransferRequest *q, const TransferReply *reply, char *out,
                                size_t capacity) {
    char digest[65];
    if (q->operation == TRANSFER_INFO || q->operation == TRANSFER_FINISH) {
        hex(reply->entry.sha256, digest);
        snprintf(out, capacity,
                 q->operation == TRANSFER_INFO ? "FILE %u %u %s\r\nEND FILE\r\n"
                                               : "UPLOADED %u %u %s\r\n",
                 reply->entry.id, reply->entry.size, digest);
    } else if (q->operation == TRANSFER_READ) {
        unsigned char encoded[(VAULT_BLOCK + 2) / 3 * 4 + 1];
        if (reply->count > VAULT_BLOCK) {
            return VAULT_STORAGE;
        }
        EVP_EncodeBlock(encoded, reply->bytes, (int)reply->count);
        snprintf(out, capacity, "FILEDATA %u %u %zu %s\r\n", q->id, q->offset, reply->count,
                 reply->count ? (char *)encoded : "-");
    } else if (q->operation == TRANSFER_START) {
        snprintf(out, capacity, "UPLOAD %u\r\n", reply->id);
    } else if (q->operation == TRANSFER_WRITE) {
        snprintf(out, capacity, "RECEIVED %u %u\r\n", q->id, reply->received);
    } else if (q->operation == TRANSFER_STATUS) {
        hex(reply->upload.sha256, digest);
        snprintf(out, capacity, "UPLOADSTATUS %u %s %u %u %s\r\n", q->id,
                 reply->upload.state == VAULT_UPLOAD_ACTIVE      ? "ACTIVE"
                 : reply->upload.state == VAULT_UPLOAD_COMMITTED ? "COMMITTED"
                                                                 : "CANCELLED",
                 reply->upload.received, reply->upload.size, digest);
    } else if (q->operation == TRANSFER_CHECK) {
        snprintf(out, capacity, "FILEBOARD READY\r\n");
    } else {
        snprintf(out, capacity, "UPLOAD CANCELLED %u\r\n", q->id);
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
