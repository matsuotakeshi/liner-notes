#include "transfer_line.h"
#include "download_line.h"
#include "vault_reply.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
/* Alternate in-memory backend: connector tests link without vault.c, BBS,
 * membership or filesystem implementation. */
#define EXAMPLE_HASH "000102030405060708090a0b0c0d0e0ff0f1f2f3f4f5f6f7f8f9fafbfcfdfeff"

static void sample_digest(unsigned char digest[32]) {
    for (unsigned i = 0; i < 16; i++) {
        digest[i] = (unsigned char)i;
        digest[i + 16] = (unsigned char)(240 + i);
    }
}

static VaultResult fake(void *context, const Principal *p, const TransferRequest *q,
                        TransferReply *r) {
    (*(int *)context)++;
    assert(!strcmp(p->subject, "other-provider:42"));
    if (q->operation == TRANSFER_START) {
        assert(q->size == 2 && !strcmp(q->name, "x") && !*q->description);
        r->id = 7;
    } else if (q->operation == TRANSFER_WRITE) {
        assert(q->id == 7 && q->offset == 0 && q->count == 2 && q->bytes[0] == 255 &&
               q->bytes[1] == 0);
        r->received = 2;
    } else if (q->operation == TRANSFER_READ) {
        r->count = 2;
        r->bytes[0] = 255;
        r->bytes[1] = 0;
    } else if (q->operation == TRANSFER_STATUS) {
        r->upload.state = VAULT_UPLOAD_ACTIVE;
        r->upload.size = 2;
        sample_digest(r->upload.sha256);
        r->upload.received = 2;
    } else if (q->operation == TRANSFER_INFO || q->operation == TRANSFER_FINISH) {
        r->entry.id = 7;
        r->entry.size = 2;
        sample_digest(r->entry.sha256);
    }
    return VAULT_OK;
}

static VaultResult status_reply(void *context, const Principal *p, const TransferRequest *q,
                                TransferReply *reply) {
    assert(p && q->operation == TRANSFER_STATUS && q->id == 7);
    reply->upload.state = *(const int *)context;
    reply->upload.size = 12;
    reply->upload.received = 9;
    sample_digest(reply->upload.sha256);
    return VAULT_OK;
}

static void upload_states(const Principal *actor) {
    static const struct {
        int state;
        const char *line;
    } cases[] = {
        {VAULT_UPLOAD_ACTIVE, "UPLOADSTATUS 7 ACTIVE 9 12 " EXAMPLE_HASH "\r\n"},
        {VAULT_UPLOAD_COMMITTED, "UPLOADSTATUS 7 COMMITTED 9 12 " EXAMPLE_HASH "\r\n"},
        {VAULT_UPLOAD_CANCELLED, "UPLOADSTATUS 7 CANCELLED 9 12 " EXAMPLE_HASH "\r\n"},
        {-1, "UPLOADSTATUS 7 CANCELLED 9 12 " EXAMPLE_HASH "\r\n"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        int state = cases[i].state;
        TransferBackend backend = {&state, status_reply};
        char line[128];
        transfer_line_execute(backend, actor, "FILESTATUS 7", line, sizeof(line));
        assert(!strcmp(line, cases[i].line));
    }
}

static void upload_acknowledgements(const Principal *actor) {
    static const struct {
        const char *command;
        const char *line;
        uint32_t started;
    } cases[] = {
        {"FILESTART 2 " EXAMPLE_HASH " eA== -", "UPLOAD 7\r\n", 7},
        {"FILEPUT 7 0 /wA=", "RECEIVED 7 2\r\n", 0},
        {"FILEPUTBLOCK 7 0 /wA=", "RECEIVED 7 2\r\n", 0},
        {"FILECANCEL 7", "UPLOAD CANCELLED 7\r\n", 0},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        int calls = 0;
        TransferBackend backend = {&calls, fake};
        size_t full = strlen(cases[i].line) + 1;
        for (size_t cap = 0; cap <= full; cap++) {
            char line[64];
            memset(line, '!', sizeof(line));
            uint32_t started = 42;
            assert(transfer_line_result(backend, actor, cases[i].command, line, cap, &started) ==
                   VAULT_OK);
            assert(started == cases[i].started && line[cap] == '!');
            if (cap) {
                assert(!memcmp(line, cases[i].line, cap - 1) && !line[cap - 1]);
            }
        }
        assert((size_t)calls == full + 1);
    }
}

static VaultResult reject_status(void *context, const Principal *p, const TransferRequest *q,
                                 TransferReply *reply) {
    (void)reply;
    assert(p && q->operation == TRANSFER_STATUS && q->id == 7);
    return *(VaultResult *)context;
}

static void rejected_transfers(const Principal *actor) {
    static const struct {
        VaultResult status;
        const char *line;
    } cases[] = {
        {VAULT_DENIED, "ERR vault denied\r\n"},    {VAULT_NOT_FOUND, "ERR no file\r\n"},
        {VAULT_INVALID, "ERR vault syntax\r\n"},   {VAULT_BUSY, "ERR vault busy\r\n"},
        {VAULT_STORAGE, "ERR vault storage\r\n"},  {VAULT_LIMIT, "ERR vault limit\r\n"},
        {(VaultResult)99, "ERR vault syntax\r\n"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        VaultResult status = cases[i].status;
        TransferBackend backend = {&status, reject_status};
        uint32_t started = 42;
        char line[64];
        assert(transfer_line_result(backend, actor, "FILESTATUS 7", line, sizeof(line), &started) ==
               cases[i].status);
        assert(!started && !strcmp(line, cases[i].line));
        const char *command = status == (VaultResult)99 ? "ERR vault storage\r\n" : cases[i].line;
        const char *control = status == VAULT_LIMIT ? "ERR vault storage\r\n" : command;
        assert(!strcmp(vault_error_line(status, VAULT_REPLY_COMMAND), command));
        assert(!strcmp(vault_error_line(status, VAULT_REPLY_MAIL_CONTROL), control));
    }
    puts("PASS: transfer errors retain backend result, CRLF and cleared upload ID");
}

static VaultResult check_request(void *context, const Principal *actor, const TransferRequest *q,
                                 TransferReply *reply) {
    int *calls = context;
    assert(!strcmp(actor->subject, "other-provider:42"));
    (*calls)++;
    if (q->operation == TRANSFER_READ) {
        assert(q->id == 7 && q->offset == 5);
        if (q->count == VAULT_BLOCK) {
            reply->count = VAULT_BLOCK + 1;
        } else {
            assert(q->count == VAULT_CHUNK);
            reply->count = 0;
        }
        return VAULT_OK;
    }
    assert(!strcmp(q->category, "cat"));
    if (q->operation == TRANSFER_START) {
        assert(q->size == 2 && !strcmp(q->name, "x") && !strcmp(q->description, "info"));
        unsigned char expected[32];
        sample_digest(expected);
        assert(!memcmp(q->sha256, expected, sizeof(expected)));
        reply->id = 12;
    } else {
        assert(q->operation == TRANSFER_CHECK);
    }
    return VAULT_OK;
}

static void check_frames(const Principal *actor) {
    int calls = 0;
    TransferBackend backend = {&calls, check_request};
    char out[128];
    uint32_t started = 99;
    const char *start = "FILESTARTIN 0002 " EXAMPLE_HASH " "
                        "eA== aW5mbw== Y2F0";
    assert(transfer_line_result(backend, actor, start, out, sizeof(out), &started) == VAULT_OK);
    assert(started == 12 && !strcmp(out, "UPLOAD 12\r\n"));
    assert(transfer_line_result(backend, actor, "FILECHECK Y2F0", out, sizeof(out), &started) ==
           VAULT_OK);
    assert(!started && !strcmp(out, "FILEBOARD READY\r\n"));
    transfer_line_execute(backend, actor, "FILEGET 7 5", out, sizeof(out));
    assert(!strcmp(out, "FILEDATA 7 5 0 -\r\n"));
    assert(transfer_line_result(backend, actor, "FILEGETBLOCK 7 5", out, sizeof(out), &started) ==
           VAULT_STORAGE);
    assert(!started && !strcmp(out, "ERR vault storage\r\n"));
    assert(calls == 4);
}

typedef struct {
    TransferOperation operation;
    size_t bytes;
    unsigned calls;
} ExpectedRequest;

/* Denial distinguishes a well-formed request from a parser rejection. */
static VaultResult inspect_request(void *context, const Principal *actor, const TransferRequest *q,
                                   TransferReply *reply) {
    ExpectedRequest *expected = context;
    (void)reply;
    assert(actor && q->operation == expected->operation && q->count == expected->bytes);
    expected->calls++;
    return VAULT_DENIED;
}

static void command_shapes(const Principal *actor) {
    static const struct {
        const char *line;
        TransferOperation operation;
        size_t count;
    } cases[] = {{"FILECHECK -", TRANSFER_CHECK, 0},
                 {"FILESTART 2 " EXAMPLE_HASH " eA== -", TRANSFER_START, 0},
                 {"FILESTARTIN 2 " EXAMPLE_HASH " eA== - Y2F0", TRANSFER_START, 0},
                 {"FILEMETA 7", TRANSFER_INFO, 0},
                 {"FILEGET 7 5", TRANSFER_READ, 768},
                 {"FILEGETBLOCK 7 5", TRANSFER_READ, 65536},
                 {"FILEPUT 7 5 /wA=", TRANSFER_WRITE, 2},
                 {"FILEPUTBLOCK 7 5 /wA=", TRANSFER_WRITE, 2},
                 {"FILESTATUS 7", TRANSFER_STATUS, 0},
                 {"FILEFINISH 7", TRANSFER_FINISH, 0},
                 {"FILECANCEL 7", TRANSFER_CANCEL, 0}};
    char out[64];
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        ExpectedRequest expected = {cases[i].operation, cases[i].count, 0};
        TransferBackend backend = {&expected, inspect_request};
        const char *line = cases[i].line;
        char altered[128];
        assert(transfer_line_command(line));
        assert(transfer_line_result(backend, actor, line, out, sizeof(out), NULL) == VAULT_DENIED);
        snprintf(altered, sizeof(altered), "%s extra", line);
        assert(transfer_line_result(backend, actor, altered, out, sizeof(out), NULL) ==
               VAULT_INVALID);
        strcpy(altered, line);
        *strrchr(altered, ' ') = 0;
        assert(transfer_line_command(altered));
        assert(transfer_line_result(backend, actor, altered, out, sizeof(out), NULL) ==
               VAULT_INVALID);
        strcpy(altered, line);
        *strchr(altered, ' ') = '\t';
        assert(!transfer_line_command(altered));
        assert(transfer_line_result(backend, actor, altered, out, sizeof(out), NULL) ==
               VAULT_INVALID);
        assert(expected.calls == 1);
    }
}

/* Leading zeroes count toward the line limit even though the file ID is 7.
 * The caller owns the entire line, including separators and the final NUL. */
static void request_boundaries(const Principal *actor) {
    static char line[90002];
    static char original[sizeof(line)];
    const char prefix[] = "FILEPUTBLOCK ";
    const char suffix[] = "7 0005 /wA=";
    ExpectedRequest expected = {TRANSFER_WRITE, 2, 0};
    TransferBackend backend = {&expected, inspect_request};
    char out[64];
    for (size_t length = 89999; length <= 90001; length++) {
        memset(line, '0', length);
        memcpy(line, prefix, sizeof(prefix) - 1);
        memcpy(line + length - (sizeof(suffix) - 1), suffix, sizeof(suffix));
        memcpy(original, line, length + 1);
        VaultResult status = transfer_line_result(backend, actor, line, out, sizeof(out), NULL);
        assert(status == (length <= 90000 ? VAULT_DENIED : VAULT_INVALID));
        assert(!memcmp(line, original, length + 1));
    }
    assert(expected.calls == 2);
    const char *bad[] = {"FILEPUTBLOCK 7x 5 /wA=",
                         "FILEPUTBLOCK 7 5x /wA=",
                         "FILEPUTBLOCK 7  5 /wA=",
                         "FILEPUTBLOCK 7 5 /wA= ",
                         "FILESTARTIN 2x " EXAMPLE_HASH " eA== - Y2F0",
                         "FILESTARTIN 2 " EXAMPLE_HASH " eA== -x Y2F0",
                         "FILESTARTIN 2 " EXAMPLE_HASH " eA==  Y2F0"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        assert(transfer_line_result(backend, actor, bad[i], out, sizeof(out), NULL) ==
               VAULT_INVALID);
    }
    assert(expected.calls == 2);
}

/* The limits apply to decoded text. Only valid frames reach the denying backend. */
static void start_text_limits(const Principal *actor) {
    ExpectedRequest expected = {TRANSFER_START, 0, 0};
    TransferBackend backend = {&expected, inspect_request};
    char name[137];
    char description[325];
    for (size_t i = 0; i < 132; i += 4) {
        memcpy(name + i, "YWFh", 4);
    }
    for (size_t i = 0; i < 320; i += 4) {
        memcpy(description + i, "YWFh", 4);
    }
    char line[640];
    char out[64];
    for (unsigned i = 0; i < 4; i++) {
        strcpy(name + 132, (i & 1) ? "YWE=" : "YQ==");    /* 101 or 100 bytes */
        strcpy(description + 320, (i & 2) ? "YQ==" : ""); /* 241 or 240 bytes */
        snprintf(line, sizeof(line), "FILESTART 2 " EXAMPLE_HASH " %s %s", name, description);
        VaultResult result = transfer_line_result(backend, actor, line, out, sizeof(out), NULL);
        assert(result == (i == 0 ? VAULT_DENIED : VAULT_INVALID));
        assert(expected.calls == 1);
    }
}

/* Encode zero bytes with canonical Base64 padding, including a partial quartet. */
static void upload_limits(const Principal *actor) {
    static char line[90001];
    static const struct {
        const char *prefix;
        size_t limit;
    } cases[] = {{"FILEPUT 7 0 ", 672}, {"FILEPUTBLOCK 7 0 ", 65536}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        ExpectedRequest expected = {TRANSFER_WRITE, cases[i].limit, 0};
        TransferBackend backend = {&expected, inspect_request};
        strcpy(line, cases[i].prefix);
        char *payload = line + strlen(line);
        for (size_t bytes = cases[i].limit; bytes <= cases[i].limit + 1; bytes++) {
            size_t encoded = (bytes + 2) / 3 * 4;
            size_t padding = (3 - bytes % 3) % 3;
            memset(payload, 'A', encoded);
            memset(payload + encoded - padding, '=', padding);
            payload[encoded] = 0;
            char out[64];
            VaultResult result = transfer_line_result(backend, actor, line, out, sizeof(out), NULL);
            assert(result == (bytes == cases[i].limit ? VAULT_DENIED : VAULT_INVALID));
            assert(expected.calls == 1);
        }
    }
}

static VaultResult check_upload_bytes(void *context, const Principal *actor,
                                      const TransferRequest *q, TransferReply *reply) {
    unsigned *calls = context;
    (void)reply;
    assert(actor && q->operation == TRANSFER_WRITE && q->count == 6145);
    for (size_t i = 0; i < 3072; i++) {
        assert(q->bytes[i] == 0 && q->bytes[i + 3072] == 255);
    }
    assert(q->bytes[6144] == 1);
    (*calls)++;
    return VAULT_DENIED;
}

static void upload_quartets(const Principal *actor) {
    char line[8300] = "FILEPUTBLOCK 7 0 ";
    char *body = line + strlen(line);
    memset(body, 'A', 4096);
    memset(body + 4096, '/', 4096);
    strcpy(body + 8192, "AQ==");
    unsigned calls = 0;
    TransferBackend backend = {&calls, check_upload_bytes};
    char out[64];
    assert(transfer_line_result(backend, actor, line, out, sizeof(out), NULL) == VAULT_DENIED);
    /* Mid-stream padding, a damaged later group, whitespace and nonzero
     * pad bits must never publish a partially decoded request. */
    static const struct {
        size_t index;
        char value;
    } bad[] = {{4095, '='}, {4096, '\t'}, {8100, '!'}, {8191, '='}, {8193, 'R'}, {8195, '\n'}};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        char *at = body + bad[i].index;
        char saved = *at;
        *at = bad[i].value;
        assert(transfer_line_result(backend, actor, line, out, sizeof(out), NULL) == VAULT_INVALID);
        assert(!strcmp(out, "ERR vault syntax\r\n"));
        *at = saved;
    }
    assert(calls == 1);
}

static VaultResult read_ff(void *context, const Principal *actor, const TransferRequest *q,
                           TransferReply *reply) {
    size_t count = *(size_t *)context;
    assert(actor && q->operation == TRANSFER_READ && q->count == VAULT_BLOCK);
    assert(count <= sizeof(reply->bytes));
    memset(reply->bytes, 0xff, count);
    reply->count = count;
    return VAULT_OK;
}

/* A short destination receives the same NUL-terminated prefix, including
 * partial quartets or a lone CR. No byte outside capacity may change. */
static void block_replies(const Principal *actor) {
    static char out[90001];
    static char expected[90001];
    const size_t lengths[] = {0, 1, 2, 3, 3071, 3072, 3073, VAULT_BLOCK - 1, VAULT_BLOCK};
    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
        size_t count = lengths[i];
        TransferBackend backend = {&count, read_ff};
        int header = snprintf(expected, sizeof(expected), "FILEDATA 7 5 %zu ", count);
        assert(header > 0);
        char *body = expected + header;
        size_t encoded = (count + 2) / 3 * 4;
        memset(body, '/', encoded);
        if (!count) {
            strcpy(body, "-");
        } else if (count % 3) {
            strcpy(body + encoded - 4, count % 3 == 1 ? "/w==" : "//8=");
        } else {
            body[encoded] = 0;
        }
        strcat(body, "\r\n");
        size_t length = strlen(expected);
        const size_t limits[] = {0,
                                 1,
                                 12,
                                 19,
                                 20,
                                 21,
                                 4096,
                                 4116,
                                 length - 2,
                                 length - 1,
                                 length,
                                 length + 1,
                                 sizeof(out) - 1};
        for (size_t j = 0; j < sizeof(limits) / sizeof(limits[0]); j++) {
            size_t capacity = limits[j];
            memset(out, '!', sizeof(out));
            assert(transfer_line_result(backend, actor, "FILEGETBLOCK 7 5", out, capacity, NULL) ==
                   VAULT_OK);
            assert(out[capacity] == '!');
            if (capacity) {
                size_t used = capacity > length ? length : capacity - 1;
                assert(!memcmp(out, expected, used) && !out[used]);
            }
        }
    }
}

static void line_commands(void) {
    assert(transfer_line_command("FILEGET 7 0") && !transfer_line_command("FILEGETTING"));
    /* The runtime routes metadata, mail and administration separately. */
    assert(!transfer_line_command("ADMIN"));
    assert(!transfer_line_command("MFILEGET 7 0"));
    assert(!transfer_line_command("FILE 7"));
    assert(transfer_line_file_id("  +007") == 7);
    assert(transfer_line_file_id("2147483646") == VAULT_ID_MAX);
    assert(!transfer_line_file_id("2147483647"));
    assert(!transfer_line_file_id("7 "));
    assert(!transfer_line_file_id("0"));
    assert(!transfer_line_file_id(""));
    const char *tickets[] = {"FILEOPEN", "FILEFETCH", "FILEFETCHBLOCK", "FILEDONE", "FILEABORT"};
    for (size_t i = 0; i < sizeof(tickets) / sizeof(tickets[0]); i++) {
        char line[64];
        assert(transfer_line_command(tickets[i]));
        DownloadLine bare = download_line_match(tickets[i]);
        assert(bare.verb != DOWNLOAD_OTHER && !bare.arguments);
        snprintf(line, sizeof(line), "%s ", tickets[i]);
        assert(transfer_line_command(line));
        DownloadLine empty = download_line_match(line);
        assert(empty.verb == bare.verb && empty.arguments == line + strlen(line));
        snprintf(line, sizeof(line), "%s  Mixed ", tickets[i]);
        DownloadLine text = download_line_match(line);
        assert(text.verb == bare.verb && text.arguments == line + strlen(tickets[i]) + 1);
        assert(!strcmp(text.arguments, " Mixed "));
        snprintf(line, sizeof(line), "%sX arg", tickets[i]);
        assert(!transfer_line_command(line));
        snprintf(line, sizeof(line), "%s\targ", tickets[i]);
        assert(!transfer_line_command(line));
    }
    assert(!transfer_line_command("fileopen 7"));
    assert(!transfer_line_command(" FILEGET 7"));
    assert(!transfer_line_command("FILEGETBLOCKX 7"));
    assert(!transfer_line_command("FILESTARTI 7"));
    assert(!transfer_line_command("FILESTARTIN\t7"));
    assert(!transfer_line_command("FILEFETCHB"));
    assert(!transfer_line_command("FILEDONE\t7"));
    assert(transfer_line_command("FILEFETCHBLOCK 7 0"));
    assert(transfer_line_command("FILEOPEN 7"));
    assert(transfer_line_command("FILEDONE 7"));
}

static void line_dispatch(const Principal *actor) {
    int calls = 0;
    TransferBackend backend = {&calls, fake};
    char out[2048];
    transfer_line_execute(
        backend, actor,
        "FILESTART 2 0000000000000000000000000000000000000000000000000000000000000000 eA== -", out,
        sizeof(out));
    assert(!strcmp(out, "UPLOAD 7\r\n"));
    transfer_line_execute(backend, actor, "FILEPUT 7 0 /wA=", out, sizeof(out));
    assert(!strcmp(out, "RECEIVED 7 2\r\n"));
    transfer_line_execute(backend, actor, "FILEGET 7 0", out, sizeof(out));
    assert(!strcmp(out, "FILEDATA 7 0 2 /wA=\r\n"));
    transfer_line_execute(backend, actor, "FILESTATUS 7", out, sizeof(out));
    assert(!strcmp(out, "UPLOADSTATUS 7 ACTIVE 2 2 " EXAMPLE_HASH "\r\n"));
    transfer_line_execute(backend, actor, "FILEMETA 7", out, sizeof(out));
    assert(!strcmp(out, "FILE 7 2 " EXAMPLE_HASH "\r\nEND FILE\r\n"));
    transfer_line_execute(backend, actor, "FILEFINISH 7", out, sizeof(out));
    assert(!strcmp(out, "UPLOADED 7 2 " EXAMPLE_HASH "\r\n"));
    transfer_line_execute(backend, actor, "FILECANCEL 7", out, sizeof(out));
    assert(!strcmp(out, "UPLOAD CANCELLED 7\r\n"));
    int before = calls;
    const char *bad[] = {
        "FILEPUT 7 0 /x==",
        "FILEPUT 7 0 -",
        "FILEPUT 7 0 AAA= extra",
        "FILEMETA 2147483647",
        "FILEGET 1 1073741825",
        "FILESTART 1073741825 " EXAMPLE_HASH " eA== -",
        "FILESTART 2 " EXAMPLE_HASH "0 eA== -",
        "FILESTART 2 000102030405060708090a0b0c0d0e0ff0f1f2f3f4f5f6f7f8f9fafbfcfdfeFF eA== -",
        "FILEGET 0 0",
        "FILEGET 1 999999999999999999999",
        "FILEMETA 7 ",
        "FILECHECK YQBi",
        "FILECHECK  Y2F0",
        "FILESTARTIN 2 0000000000000000000000000000000000000000000000000000000000000000 eA== -",
        "FILESTARTIN 2 0000000000000000000000000000000000000000000000000000000000000000 eA== - AA==",
        "FILESTART 2 0000000000000000000000000000000000000000000000000000000000000000 eA== AA==",
        "FILESTART 2 bad eA== -",
        "FILESTART 2 0000000000000000000000000000000000000000000000000000000000000000 AA== -"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        transfer_line_execute(backend, actor, bad[i], out, sizeof(out));
        assert(!strcmp(out, "ERR vault syntax\r\n"));
    }
    assert(calls == before);
}

int main(void) {
    Principal actor = {"other-provider:42", CAP_VAULT_UPLOAD | CAP_VAULT_READ, 0, 0, {0}, {0}};
    rejected_transfers(&actor);
    upload_states(&actor);
    upload_acknowledgements(&actor);
    check_frames(&actor);
    command_shapes(&actor);
    request_boundaries(&actor);
    start_text_limits(&actor);
    upload_limits(&actor);
    upload_quartets(&actor);
    block_replies(&actor);
    line_commands();
    line_dispatch(&actor);
    puts(
        "PASS: line connector uses replaceable backend, preserves byte payload/principal and rejects malformed frames before dispatch");
    return 0;
}
