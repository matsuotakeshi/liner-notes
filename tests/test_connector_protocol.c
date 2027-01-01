#include "connector_protocol.h"
#include "content_limits.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <openssl/evp.h>
static const char token[] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
static const char nonce[] = "0123456789abcdef0123456789abcdef";

static void *test_alloc(size_t size) {
    void *buffer = malloc(size);
    if (!buffer) {
        fputs("connector test allocation failed\n", stderr);
        abort();
    }
    return buffer;
}

static void envelopes(void) {
    const char *names[] = {"LINKBLOCK", "TRANSFER", "BLOCK", "DATA", "VIEW",
                           "UPDATE",    "LITERAL",  "OPEN",  "SYNC"};
    ConnectorEnvelopeKind kinds[] = {CONNECTOR_LINKBLOCK, CONNECTOR_TRANSFER, CONNECTOR_BLOCK,
                                     CONNECTOR_DATA,      CONNECTOR_VIEW,     CONNECTOR_UPDATE,
                                     CONNECTOR_LITERAL,   CONNECTOR_OPEN,     CONNECTOR_SYNC};
    char line[256];
    for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
        int payload = i < 6;
        const char *suffix = payload  ? " payload"
                             : i == 8 ? " 0123456789abcdef0123456789abcdef"
                                      : "";
        snprintf(line, sizeof(line), "CONNECTOR %s %s%s", names[i], token, suffix);
        size_t size = strlen(line);
        ConnectorEnvelope e = connector_envelope(line, size, token);
        assert(e.kind == kinds[i]);
        if (payload) {
            assert(e.size == 7 && !memcmp(e.payload, "payload", 7));
            assert(e.payload == line + size - 7);
            line[size - 7] = 0;
            e = connector_envelope(line, size - 6, token);
            assert(e.kind == kinds[i] && e.size == 1 && e.payload == line + size - 7);
            assert(!e.payload[0]);
            line[size - 7] = 'p';
            line[size - 8] = '\t';
            assert(connector_envelope(line, size, token).kind == CONNECTOR_NONE);
            line[size - 8] = ' ';
        } else if (kinds[i] == CONNECTOR_LITERAL) {
            assert(!e.payload && !e.size);
        } else if (kinds[i] == CONNECTOR_SYNC) {
            assert(e.size == 32 && e.payload == line + size - 32);
            line[size - 33] = '\t';
            assert(connector_envelope(line, size, token).kind == CONNECTOR_NONE);
            line[size - 33] = ' ';
        } else {
            assert(e.size == 64 && e.payload == line + size - 64);
            assert(connector_envelope(line, size, NULL).kind == CONNECTOR_OPEN);
            assert(connector_envelope(line, size, "").kind == CONNECTOR_OPEN);
        }
        for (size_t n = 0; n < size; n++) {
            e = connector_envelope(line, n, token);
            if (!payload || n <= size - 7) {
                assert(e.kind == CONNECTOR_NONE);
            }
        }
        if (kinds[i] != CONNECTOR_OPEN) {
            assert(connector_envelope(line, size, "").kind == CONNECTOR_NONE);
            assert(connector_envelope(line, size, NULL).kind == CONNECTOR_NONE);
            char other[65];
            memset(other, 'f', 64);
            other[64] = 0;
            assert(connector_envelope(line, size, other).kind == CONNECTOR_NONE);
        }
        if (!payload) {
            assert(connector_envelope(line, size + 1, token).kind == CONNECTOR_NONE);
        }
    }
    snprintf(line, sizeof(line), "CONNECTOR OPEN %s", token);
    line[15] = 'A';
    assert(connector_envelope(line, 79, token).kind == CONNECTOR_NONE);
    snprintf(line, sizeof(line), "CONNECTOR SYNC %s %s", token, nonce);
    line[80] = 'g';
    assert(connector_envelope(line, 112, token).kind == CONNECTOR_NONE);
    /* A bounded frame may be followed immediately by the next frame. */
    memcpy(line + 80, nonce, 32);
    line[112] = 'a';
    line[113] = 0;
    assert(connector_envelope(line, 112, token).kind == CONNECTOR_SYNC);
    line[111] = 0;
    assert(connector_envelope(line, 112, token).kind == CONNECTOR_NONE);
    snprintf(line, sizeof(line), "CONNECTOR OPEN %sx", token);
    assert(connector_envelope(line, 79, token).kind == CONNECTOR_OPEN);
    line[78] = (char)0xff;
    assert(connector_envelope(line, 79, token).kind == CONNECTOR_NONE);
    assert(connector_envelope("", 0, NULL).kind == CONNECTOR_NONE);
}
static int parse(const char *input, LinkWireRequest *q, char *body, size_t cap) {
    char *line = test_alloc(strlen(input) + 1);
    assert(line);
    strcpy(line, input);
    int ok = link_wire_parse(line, q, body, cap);
    free(line);
    return ok;
}
static void link_body_controls(void) {
    for (unsigned byte = 0; byte <= 255; byte++) {
        unsigned char raw[] = {'a', (unsigned char)byte, 'b'};
        unsigned char encoded[5];
        assert(EVP_EncodeBlock(encoded, raw, sizeof(raw)) == 4);
        char line[256], body[4];
        snprintf(line, sizeof(line), "LINKAPPLY %s %s 1 0 1 P - - %s", token, token,
                 (char *)encoded);
        LinkWireRequest q;
        if (byte == '\r' || byte == '\n' || byte == '\t' || (byte >= 32 && byte != 127)) {
            assert(parse(line, &q, body, sizeof(body)));
            assert(!memcmp(body, raw, sizeof(raw)) && !body[3]);
        } else {
            assert(!parse(line, &q, body, sizeof(body)));
            assert(!q.action && !body[0]);
        }
    }
}

static void links(void) {
    LinkWireRequest q;
    char body[128], line[1024];
    const char *commands[] = {"LINKSNAP 1", "LINKSCAN 2147483647", "LINKPAGE 001",
                              "LINKLOOKUP origin article"};
    const char actions[] = "SMBL";
    const char *verbs[] = {"LINKSNAP", "LINKSCAN", "LINKPAGE", "LINKLOOKUP", "LINKAPPLY"};
    for (size_t i = 0; i < sizeof(verbs) / sizeof(verbs[0]); i++) {
        assert(!link_wire_command(verbs[i]));
        snprintf(line, sizeof(line), "%sX 1", verbs[i]);
        assert(!link_wire_command(line));
        snprintf(line, sizeof(line), "%s ", verbs[i]);
        assert(link_wire_command(line));
        assert(!parse(line, &q, body, sizeof(body)));
        assert(!q.action && !*body);
    }
    for (size_t i = 0; i < 4; i++) {
        assert(link_wire_command(commands[i]));
        assert(parse(commands[i], &q, body, sizeof(body)));
        assert(q.action == actions[i] && !*body);
    }
    assert(parse("LINKSCAN 0002147483647", &q, body, sizeof(body)) && q.cursor == 2147483647u);
    assert(!parse("LINKSCAN 12x", &q, body, sizeof(body)) && !q.cursor && !q.action);
    const char *bad[] = {"LINKSNAP 0",  "LINKSCAN 2147483648", "LINKPAGE -1", "LINKPAGE 1 ",
                         "LINKSNAP +1", "LINKLOOKUP a b c",    "LINKAPPLY x", "LINK"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        assert(!parse(bad[i], &q, body, sizeof(body)));
        assert(!q.action && !*body);
    }
    for (const char *a = "PTDCW"; *a; a++) {
        snprintf(line, sizeof(line),
                 "LINKAPPLY %s %s 7 2 253402300799 %c YWxpY2U= 5pel5pys6Kqe YQ0KYgk=", token, token,
                 *a);
        assert(parse(line, &q, body, sizeof(body)) && q.action == *a && q.cursor == 7 &&
               q.parent == 2 && q.timestamp == 253402300799ULL);
        assert(!strcmp(q.author, "alice") &&
               !strcmp(q.title, "\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e") &&
               !strcmp(body, "a\r\nb\t"));
    }
    snprintf(line, sizeof(line), "LINKAPPLY %s %s 01 002 000000000001 P - - -", token, token);
    assert(link_wire_command(line) && parse(line, &q, body, sizeof(body)));
    assert(q.action == 'P' && q.cursor == 1 && q.parent == 2 && q.timestamp == 1);
    snprintf(line, sizeof(line), "LINKAPPLY %s %s 1 0 1 P gA== /w== -", token, token);
    assert(parse(line, &q, body, sizeof(body)));
    assert(!strcmp(q.author, "\200") && !strcmp(q.title, "\377"));
    const char *invalid_times[] = {"", "0000000000001", "000", "-1", "+1", "1x", "1.0"};
    for (size_t i = 0; i < sizeof(invalid_times) / sizeof(invalid_times[0]); i++) {
        snprintf(line, sizeof(line), "LINKAPPLY %s %s 1 2 %s P - - -", token, token,
                 invalid_times[i]);
        memset(&q, 1, sizeof(q));
        strcpy(body, "previous");
        assert(!parse(line, &q, body, sizeof(body)));
        assert(!q.cursor && !q.parent && !q.timestamp && !q.action && !q.origin[0] && !*body);
    }
    const char *tails[] = {
        "7 0 1 P - - -", /* empty strings remain accepted */
        "7 0 0 P - - -",    "7 0 253402300800 P - - -", "7 0 1 X - - -",       "7 0 1 P YQA= - -",
        "7 0 1 P YQo= - -", "7 0 1 P - fw== -",         "7 0 1 P - - Gw==",    "7 0 1 P - - ????",
        "7 0 1 P - - YQ=",  "7 00 1 P - - -",           "7 0 1 P - - - extra", "7 0 1 P - - - "};
    for (size_t i = 0; i < sizeof(tails) / sizeof(tails[0]); i++) {
        snprintf(line, sizeof(line), "LINKAPPLY %s %s %s", token, token, tails[i]);
        int ok = parse(line, &q, body, sizeof(body));
        assert(ok == (i == 0));
        if (!ok) {
            assert(!q.action && !q.origin[0] && !body[0]);
        }
    }
    snprintf(line, sizeof(line), "LINKAPPLY %s %s 1 0 1 P - - YWI=", token, token);
    assert(!parse(line, &q, body, 2) && !body[0]);
    assert(parse(line, &q, body, 3) && !strcmp(body, "ab"));
    line[10] = 'A';
    assert(!parse(line, &q, body, sizeof(body)));
    assert(!parse("LINKSNAP 1", &q, body, 0));
}
static void large_body(void) {
    size_t size = CONTENT_BODY;
    unsigned char *raw = test_alloc(size + 2);
    char *encoded = test_alloc(4 * ((size + 3) / 3) + 1);
    char *line = test_alloc(4 * ((size + 3) / 3) + 256);
    char *out = test_alloc(size + 1);
    assert(raw && encoded && line && out);
    memset(raw, 'x', size + 1);
    LinkWireRequest q;
    for (size_t n = size; n <= size + 1; n++) {
        EVP_EncodeBlock((unsigned char *)encoded, raw, (int)n);
        sprintf(line, "LINKAPPLY %s %s 1 0 1 P - - %s", token, token, encoded);
        int ok = link_wire_parse(line, &q, out, size + 1);
        assert(ok == (n == size));
        if (ok) {
            assert(strlen(out) == size && !memcmp(out, raw, size));
        } else {
            assert(!q.action && !out[0]);
        }
    }
    free(raw);
    free(encoded);
    free(line);
    free(out);
}
static void snapshot(void) {
    ConnectorState q = {.connection = 77,
                        .username = "alice",
                        .user = 2,
                        .board = 3,
                        .article = 4,
                        .admin = 1,
                        .sigop = 1,
                        .level = 5,
                        .input_limit = 4096,
                        .editing = 1,
                        .editor_kind = 109,
                        .secret = 1,
                        .password_mode = 2,
                        .mail = 1,
                        .mail_current = 8,
                        .chat = 1,
                        .talk = 1,
                        .pager = 1,
                        .gather = 1,
                        .input = 6,
                        .confirmation = 7,
                        .binary = 1,
                        .door = 1,
                        .members = 1,
                        .feature_mail = 1,
                        .feature_chat = 0,
                        .feature_vault = 1};
    const char *expected =
        "CONNECTOR STATE 0123456789abcdef0123456789abcdef {\"version\":1,\"transfer_block\":65536,\"core_views\":1,\"core_updates\":1,\"core_conference\":1,\"core_topic\":1,\"core_search\":1,\"core_discovery\":1,\"core_operations\":1,\"core_session_controls\":1,\"core_runtime_controls\":1,\"input_limit\":4096,\"connection\":77,\"user\":2,\"username\":\"alice\",\"board\":3,\"article\":4,\"admin\":1,\"sigop\":1,\"level\":5,\"editing\":1,\"editor_kind\":109,\"secret\":1,\"password_mode\":2,\"mail\":1,\"mail_current\":8,\"chat\":1,\"talk\":1,\"pager\":1,\"gather\":1,\"input\":6,\"confirmation\":7,\"binary\":1,\"door\":1,\"members\":1,\"features\":{\"mail\":1,\"chat\":0,\"vault\":1}}\r\n";
    char out[2048];
    assert(connector_state_format(&q, nonce, out, sizeof(out)) && !strcmp(out, expected));
    size_t n = strlen(expected);
    assert(connector_state_format(&q, nonce, out, n + 1));
    for (size_t cap = 1; cap <= n; cap++) {
        assert(!connector_state_format(&q, nonce, out, cap) && !out[0]);
    }
    assert(!connector_state_format(&q, nonce, out, 0));
    RegistrationReceipt receipt = {.status = REG_PENDING, .automatic = 1, .login = "ln00042"};
    q.registration = &receipt;
    q.automatic_id = 1;
    assert(connector_state_format(&q, nonce, out, sizeof(out)));
    assert(strstr(out, "\"auto_id\":1") &&
           strstr(out, "\"registration_status\":\"pending\",\"issued_id\":\"ln00042\""));
    receipt.login[0] = 0;
    assert(connector_state_format(&q, nonce, out, sizeof(out)));
    assert(strstr(out, "\"issued_id\":\"\""));
    strcpy(receipt.login, "abcdefghijklmnopqrstuvwxyz0123_-");
    assert(connector_state_format(&q, nonce, out, sizeof(out)));
    memset(receipt.login, 'a', sizeof(receipt.login));
    assert(!connector_state_format(&q, nonce, out, sizeof(out)) && !out[0]);
    strcpy(receipt.login, "Upper");
    assert(!connector_state_format(&q, nonce, out, sizeof(out)) && !out[0]);
    receipt.login[0] = '"';
    assert(!connector_state_format(&q, nonce, out, sizeof(out)) && !out[0]);
}
static void registration_states(void) {
    static const struct {
        RegistrationStatus status;
        const char *wire;
    } cases[] = {
        {REG_NONE, ""},           {REG_ACTIVE, "active"},
        {REG_PENDING, "pending"}, {REG_RESERVED, "reserved"},
        {REG_CLOSED, "closed"},   {REG_INVALID, "invalid"},
        {REG_STORAGE, "storage"}, {REG_REJECTED, "rejected"},
    };
    RegistrationReceipt receipt = {0};
    ConnectorState state = {.username = "", .registration = &receipt};
    char out[2048], expected[160];
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        receipt.status = cases[i].status;
        state.registration_closed = receipt.status == REG_CLOSED;
        state.detailed = 1;
        assert(connector_state_format(&state, nonce, out, sizeof(out)));
        snprintf(expected, sizeof(expected),
                 "\"auto_id\":0,\"registration_closed\":%d,\"registration_detailed\":1,"
                 "\"registration_status\":\"%s\",\"issued_id\":\"\"",
                 state.registration_closed, cases[i].wire);
        assert(strstr(out, expected));
        assert(!connector_state_format(&state, nonce, out, strlen(out)) && !out[0]);
    }
    receipt.status = (RegistrationStatus)255;
    strcpy(out, "previous response");
    assert(!connector_state_format(&state, nonce, out, sizeof(out)) && !out[0]);
}

int main(void) {
    envelopes();
    link_body_controls();
    links();
    large_body();
    snapshot();
    registration_states();
    puts(
        "PASS: connector envelopes, token/length rejection, link operations and malformed payloads, 256KiB boundary, exact state snapshot and capacity");
    return 0;
}
