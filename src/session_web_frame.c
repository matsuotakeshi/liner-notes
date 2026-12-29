#include "session_web_frame.h"
#include "decimal_input.h"
#include "hex_lower.h"
#include "mail_attachments.h"
#include "vault_types.h"
#include <stdio.h>
#include <string.h>

int session_web_view_frame(WebViewFrame *frame, const char *payload) {
    int used = 0;
    if (sscanf(payload, "%32[0-9a-f] %15[a-z_] %10[0-9] %10[0-9]%n", frame->nonce, frame->kind,
               frame->number, frame->start, &used) != 4 ||
        strlen(frame->nonce) != 32 || !used || (payload[used] && payload[used] != ' ')) {
        return 0;
    }
    frame->argument = payload + used + (payload[used] != 0);
    return 1;
}

int session_web_frame_number(const char *value, uint32_t *out) {
    if (!strcmp(value, "0")) {
        *out = 0;
        return 1;
    }
    return decimal_field(value, 1, out);
}

static int decode(const char *hex, char *out, size_t capacity) {
    size_t limit = strlen(hex);
    if (limit % 2 || limit / 2 >= capacity) {
        return 0;
    }
    for (size_t i = 0; i < limit; i += 2) {
        int byte = hex_lower_decode_byte(hex + i);
        /* UPDATE fields are strings. A decoded NUL cannot terminate one early. */
        if (byte <= 0) {
            return 0;
        }
        out[i / 2] = (char)byte;
    }
    out[limit / 2] = 0;
    return 1;
}

/** Read one intact UPDATE field. Publish the ordered IDs only after the last
 * item passes validation. The mail worker checks file ownership. */
static int attachments(const char *csv, MailAttachments *out) {
    MailAttachments items = {0};
    if (!*csv) {
        *out = items;
        return 1;
    }
    while (items.count < MAIL_ATTACH_MAX) {
        uint32_t id;
        const char *end = decimal_prefix(csv, 1, VAULT_ID_MAX, &id);
        if (!end || (*end && *end != ',') || mail_has(&items, id)) {
            return 0;
        }
        items.ids[items.count++] = id;
        if (!*end) {
            *out = items;
            return 1;
        }
        csv = end + 1;
    }
    return 0;
}

WebFrameStatus session_web_frame_split(WebUpdateFrame *frame, char *payload) {
    char *end = strchr(payload, '|');
    if (!end || end - payload != 32 || !hex_lower_valid_span(payload, 32)) {
        return WEB_FRAME_BAD_NONCE;
    }
    *end = 0;
    frame->nonce = payload;
    char *field = end + 1;
    frame->kind = field;
    for (unsigned i = 0; i < WEB_FIELDS; i++) {
        end = strchr(field, '|');
        if (!end) {
            return WEB_FRAME_INCOMPLETE;
        }
        *end = 0;
        field = end + 1;
        frame->encoded[i] = field;
    }
    return WEB_FRAME_READY;
}

int session_web_frame_decode(WebUpdateFrame *frame, OperationRequest *q) {
    const char *const *value = frame->encoded;
    return session_web_frame_number(value[WEB_BOARD], &frame->board) &&
           frame->board < sizeof(q->board_grants) / sizeof(*q->board_grants) &&
           session_web_frame_number(value[WEB_ID], &frame->id) &&
           session_web_frame_number(value[WEB_ARG], &frame->arg) &&
           session_web_frame_number(value[WEB_FLAG], &frame->flag) && frame->flag <= 1 &&
           attachments(value[WEB_ITEMS], &q->mail_attachments) &&
           decode(value[WEB_NAME], q->username, sizeof(q->username)) &&
           decode(value[WEB_TITLE], q->title, sizeof(q->title)) &&
           decode(value[WEB_BODY], q->body, sizeof(q->body));
}
