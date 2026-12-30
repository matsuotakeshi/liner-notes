#include "connector_protocol.h"
#include "bounded_text.h"
#include "decimal_input.h"
#include "hex_lower.h"
#include "member_login.h"
#include "reply_text.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <openssl/evp.h>

/* The caller has matched both the verb and the negotiated marker. No byte
 * beyond the supplied frame is available, even for SYNC. */
static ConnectorEnvelope envelope_tail(ConnectorEnvelopeKind kind, const char *tail, size_t size) {
    const ConnectorEnvelope none = {0};
    if (kind == CONNECTOR_LITERAL) {
        return size ? none : (ConnectorEnvelope){CONNECTOR_LITERAL, NULL, 0};
    }
    if (size < 2 || tail[0] != ' ') {
        return none;
    }
    const char *payload = tail + 1;
    size_t bytes = size - 1;
    if (kind == CONNECTOR_SYNC && (bytes != 32 || !hex_lower_valid_span(payload, bytes))) {
        return none;
    }
    return (ConnectorEnvelope){kind, payload, bytes};
}

ConnectorEnvelope connector_envelope(const char *line, size_t size, const char *token) {
    static const char open_prefix[] = "CONNECTOR OPEN ";
    static const struct {
        const char *prefix;
        ConnectorEnvelopeKind kind;
    } forms[] = {
        {"CONNECTOR LINKBLOCK ", CONNECTOR_LINKBLOCK}, {"CONNECTOR TRANSFER ", CONNECTOR_TRANSFER},
        {"CONNECTOR BLOCK ", CONNECTOR_BLOCK},         {"CONNECTOR DATA ", CONNECTOR_DATA},
        {"CONNECTOR VIEW ", CONNECTOR_VIEW},           {"CONNECTOR UPDATE ", CONNECTOR_UPDATE},
        {"CONNECTOR LITERAL ", CONNECTOR_LITERAL},     {"CONNECTOR SYNC ", CONNECTOR_SYNC},
    };
    const size_t prefix = sizeof(open_prefix) - 1;
    if (size == prefix + CONNECTOR_MARKER_BYTES && !memcmp(line, open_prefix, prefix) &&
        hex_lower_valid_span(line + prefix, CONNECTOR_MARKER_BYTES)) {
        return (ConnectorEnvelope){CONNECTOR_OPEN, line + prefix, CONNECTOR_MARKER_BYTES};
    }
    if (!token || !*token) {
        return (ConnectorEnvelope){0};
    }
    for (size_t i = 0; i < sizeof(forms) / sizeof(forms[0]); i++) {
        size_t length = strlen(forms[i].prefix);
        size_t header = length + CONNECTOR_MARKER_BYTES;
        if (size >= header && !memcmp(line, forms[i].prefix, length) &&
            !memcmp(line + length, token, CONNECTOR_MARKER_BYTES)) {
            return envelope_tail(forms[i].kind, line + header, size - header);
        }
    }
    return (ConnectorEnvelope){0};
}

typedef struct {
    const char *prefix;
    char action; /* LINKAPPLY carries the action in its payload. */
} LinkForm;

static const LinkForm *link_form(const char *line) {
    static const LinkForm forms[] = {
        {"LINKSNAP ", 'S'},   {"LINKSCAN ", 'M'}, {"LINKPAGE ", 'B'},
        {"LINKLOOKUP ", 'L'}, {"LINKAPPLY ", 0},
    };
    for (size_t i = 0; i < sizeof(forms) / sizeof(forms[0]); i++) {
        if (!strncmp(line, forms[i].prefix, strlen(forms[i].prefix))) {
            return &forms[i];
        }
    }
    return NULL;
}

int link_wire_command(const char *line) {
    return link_form(line) != NULL;
}

int link_wire_block_command(const char *line) {
    const LinkForm *form = link_form(line);
    return form && !form->action;
}

static int link_decode(const char *in, char *out, size_t capacity) {
    if (!strcmp(in, "-")) {
        out[0] = 0;
        return 1;
    }
    size_t n = strlen(in);
    if (!n || n % 4 || n > 4 * ((capacity - 1 + 2) / 3)) {
        return 0;
    }
    unsigned char *raw = malloc(n / 4 * 3 + 1);
    if (!raw) {
        return 0;
    }
    int length = EVP_DecodeBlock(raw, (const unsigned char *)in, (int)n);
    if (length >= 0) {
        if (in[n - 1] == '=') {
            length--;
        }
        if (n > 1 && in[n - 2] == '=') {
            length--;
        }
    }
    int ok = length >= 0 && (size_t)length < capacity &&
             !memchr(raw, 0, (size_t)(length < 0 ? 0 : length));
    if (ok) {
        memcpy(out, raw, (size_t)length);
        out[length] = 0;
    }
    free(raw);
    return ok;
}

/* The wire format permits the end cursor. Zero is a separate literal
 * only in the parent field of a root article. */
static int link_cursor(const char *text, uint32_t *value) {
    const char *end;
    return decimal_content_prefix(text, value, &end) && !*end;
}

enum {
    APPLY_ORIGIN,
    APPLY_ARTICLE,
    APPLY_CURSOR,
    APPLY_PARENT,
    APPLY_TIME,
    APPLY_ACTION,
    APPLY_AUTHOR,
    APPLY_TITLE,
    APPLY_BODY,
    APPLY_FIELDS
};

/* Borrow fields in place, including empty ones. Reserve one extra slot
 * to detect excess arguments without accepting a truncated request. */
static int split_apply(char *at, const char *fields[APPLY_FIELDS + 1]) {
    unsigned count = 0;
    while (at && count <= APPLY_FIELDS) {
        fields[count++] = at;
        char *space = strchr(at, ' ');
        if (space) {
            *space++ = 0;
        }
        at = space;
    }
    return count == APPLY_FIELDS;
}

static int apply_metadata(const char *const *fields, LinkWireRequest *q) {
    if (!hex_lower_valid_field(fields[APPLY_ORIGIN], 64) ||
        !hex_lower_valid_field(fields[APPLY_ARTICLE], 64)) {
        return 0;
    }
    strcpy(q->origin, fields[APPLY_ORIGIN]);
    strcpy(q->article, fields[APPLY_ARTICLE]);
    if (!link_cursor(fields[APPLY_CURSOR], &q->cursor) ||
        (strcmp(fields[APPLY_PARENT], "0") && !link_cursor(fields[APPLY_PARENT], &q->parent))) {
        return 0;
    }
    if (strlen(fields[APPLY_TIME]) > 12) {
        return 0;
    }
    const char *end = decimal_prefix64(fields[APPLY_TIME], 1, 253402300799ULL, &q->timestamp);
    const char *action = fields[APPLY_ACTION];
    if (!end || *end || strlen(action) != 1 || !strchr("PTDCW", action[0])) {
        return 0;
    }
    q->action = action[0];
    return 1;
}

/* Decode into caller-owned buffers only after checking the complete header.
 * link_wire_parse clears partial results on every failure. */
static int link_apply(char *at, LinkWireRequest *q, char *output, size_t capacity) {
    const char *fields[APPLY_FIELDS + 1];
    if (!split_apply(at, fields) || !apply_metadata(fields, q)) {
        return 0;
    }
    if (!link_decode(fields[APPLY_AUTHOR], q->author, sizeof(q->author)) ||
        !link_decode(fields[APPLY_TITLE], q->title, sizeof(q->title)) ||
        !link_decode(fields[APPLY_BODY], output, capacity)) {
        return 0;
    }
    if (!bounded_text_line(q->author, sizeof(q->author) - 1) ||
        !bounded_text_line(q->title, sizeof(q->title) - 1)) {
        return 0;
    }
    return bounded_text_multiline(output, capacity - 1);
}

int link_wire_parse(char *line, LinkWireRequest *q, char *output, size_t capacity) {
    memset(q, 0, sizeof(*q));
    if (!capacity) {
        return 0;
    }
    output[0] = 0;
    const LinkForm *form = link_form(line);
    if (!form) {
        return 0;
    }
    char *args = line + strlen(form->prefix);
    q->action = form->action;
    if (!form->action) {
        if (!link_apply(args, q, output, capacity)) {
            goto bad;
        }
    } else if (form->action == 'L') {
        char extra;
        if (sscanf(args, "%64s %64s %c", q->origin, q->article, &extra) != 2) {
            goto bad;
        }
    } else if (!link_cursor(args, &q->cursor)) {
        goto bad;
    }
    return 1;
bad:
    memset(q, 0, sizeof(*q));
    output[0] = 0;
    return 0;
}

static int registration_json(const ConnectorState *q, char *out, size_t capacity) {
    static const char *const names[] = {[REG_NONE] = "",           [REG_ACTIVE] = "active",
                                        [REG_PENDING] = "pending", [REG_RESERVED] = "reserved",
                                        [REG_CLOSED] = "closed",   [REG_INVALID] = "invalid",
                                        [REG_STORAGE] = "storage", [REG_REJECTED] = "rejected"};
    const RegistrationReceipt *receipt = q->registration;
    if (!receipt) {
        out[0] = 0;
        return 1;
    }
    if ((unsigned)receipt->status >= sizeof(names) / sizeof(*names) ||
        !memchr(receipt->login, 0, sizeof(receipt->login)) ||
        !member_login_characters(receipt->login)) {
        return 0;
    }
    int n = snprintf(out, capacity,
                     ",\"auto_id\":%d,\"registration_closed\":%d,\"registration_detailed\":%d"
                     ",\"registration_status\":\"%s\",\"issued_id\":\"%s\"",
                     !!q->automatic_id, !!q->registration_closed, !!q->detailed,
                     names[receipt->status], receipt->login);
    return n >= 0 && (size_t)n < capacity;
}

int connector_state_format(const ConnectorState *q, const char *nonce, char *out, size_t capacity) {
    if (!capacity) {
        return 0;
    }
    char registration[224];
    if (!registration_json(q, registration, sizeof(registration))) {
        out[0] = 0;
        return 0;
    }
    /* Preserve the protocol-1 field order. Each group owns its format
     * arguments, but all groups share a single output budget. */
    ReplyText reply = {.text = out, .capacity = capacity};
    reply_append(&reply,
                 "CONNECTOR STATE %.32s {\"version\":1,\"transfer_block\":65536"
                 ",\"core_views\":1,\"core_updates\":1,\"core_conference\":1"
                 ",\"core_topic\":1,\"core_search\":1,\"core_discovery\":1"
                 ",\"core_operations\":1,\"core_session_controls\":1,\"core_runtime_controls\":1"
                 ",\"input_limit\":%u",
                 nonce, q->input_limit);
    reply_append(&reply, ",\"connection\":%lu,\"user\":%u,\"username\":\"%s\"", q->connection,
                 q->user, q->username);
    reply_append(&reply, ",\"board\":%u,\"article\":%u,\"admin\":%d,\"sigop\":%d,\"level\":%u",
                 q->board, q->article, q->admin, q->sigop, q->level);
    reply_append(&reply, ",\"editing\":%d,\"editor_kind\":%u,\"secret\":%d,\"password_mode\":%d",
                 q->editing, q->editor_kind, q->secret, q->password_mode);
    reply_append(&reply, ",\"mail\":%d,\"mail_current\":%u,\"chat\":%d,\"talk\":%d", q->mail,
                 q->mail_current, q->chat, q->talk);
    reply_append(&reply, ",\"pager\":%d,\"gather\":%d,\"input\":%d,\"confirmation\":%u", q->pager,
                 q->gather, q->input, q->confirmation);
    reply_append(&reply, ",\"binary\":%d,\"door\":%d,\"members\":%d%s", q->binary, q->door,
                 q->members, registration);
    reply_append(&reply, ",\"features\":{\"mail\":%d,\"chat\":%d,\"vault\":%d}}\r\n",
                 q->feature_mail, q->feature_chat, q->feature_vault);
    if (reply.failed) {
        out[0] = 0;
        return 0;
    }
    return 1;
}
