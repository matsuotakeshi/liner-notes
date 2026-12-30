#include "session_vault_request.h"
#include "command_word.h"
#include "decimal_input.h"
#include "list_navigation_protocol.h"
#include "vault_commands.h"

enum {
    VAULT_QUERY_BYTES = 129,
    VAULT_OPTIONS_BYTES = 160,
    VAULT_BOARD_NAME_FIELDS = VAULT_CATEGORY_BYTES + 1 + VAULT_BOARD_DISPLAY_BYTES
};

/* Rename and options historically accept control bytes at this layer.
 * Leave their validation to the worker, unlike descriptions and searches. */
static int parse_options(OperationRequest *q, const char *argument) {
    if (q->action == VAULT_CMD_RENAME) {
        const char *tail;
        if (!decimal_content_prefix(argument, &q->number, &tail) || *tail != ' ' ||
            !bounded_text_fits(tail + 1, VAULT_NAME_BYTES)) {
            return 0;
        }
        strcpy(q->body, tail + 1);
        return 1;
    }
    if (q->action != VAULT_CMD_OPTIONS || !bounded_text_fits(argument, VAULT_OPTIONS_BYTES) ||
        !strchr(argument, '|')) {
        return 0;
    }
    strcpy(q->body, argument);
    return 1;
}

static int parse_vault_board_fields(const char *arg, OperationRequest *q) {
    const char *tail;
    const char *bar = strchr(arg, '|');
    if (!bar || bar - arg > VAULT_CATEGORY_BYTES) {
        return 0;
    }
    if (q->action == VAULT_CMD_BOARDSIGOP) {
        if (strcmp(bar + 1, "NONE") &&
            (!decimal_content_prefix(bar + 1, &q->cursor, &tail) || *tail)) {
            return 0;
        }
        memcpy(q->title, arg, (size_t)(bar - arg));
    } else {
        if (!bounded_text_line(arg, VAULT_BOARD_NAME_FIELDS)) {
            return 0;
        }
        strcpy(q->body, arg);
    }
    return 1;
}

static int parse_vault_metadata(OperationRequest *q, const char *arg) {
    if (q->action == VAULT_CMD_BOARDNAME || q->action == VAULT_CMD_BOARDSIGOP) {
        return parse_vault_board_fields(arg, q);
    }
    if (q->action == VAULT_CMD_BOARDEDIT) {
        if (!*arg || !bounded_text_line(arg, VAULT_CATEGORY_BYTES)) {
            return 0;
        }
        strcpy(q->body, arg);
        return 1;
    }
    const char *tail;
    if (!decimal_content_prefix(arg, &q->number, &tail)) {
        return 0;
    }
    if (q->action == VAULT_CMD_TEXT) {
        if (*tail &&
            (*tail != ' ' || !decimal_content_prefix(tail + 1, &q->cursor, &tail) || *tail)) {
            return 0;
        }
        snprintf(q->body, sizeof(q->body), "%u", q->cursor);
        return 1;
    }
    if (*tail != ' ') {
        return 0;
    }
    const char *value = tail + 1;
    switch (q->action) {
    case VAULT_CMD_COPY:
        if (!bounded_text_line(value, VAULT_CATEGORY_BYTES)) {
            return 0;
        }
        strcpy(q->body, value);
        return 1;
    case VAULT_CMD_OWNER:
        return decimal_content_prefix(value, &q->cursor, &tail) && !*tail;
    case VAULT_CMD_ASCII:
        if (!bounded_text_fits(value, 3)) {
            return 0;
        }
        command_upper_bytes(q->body, value, strlen(value) + 1);
        return 1;
    default:
        return 0;
    }
}

void session_vault_children_request(OperationRequest *q, const char *path, uint32_t cursor) {
    _Static_assert(sizeof(q->body) > VAULT_CATEGORY_BYTES, "directory path must fit");
    q->op = 'Y';
    q->action = VAULT_CMD_CHILDREN;
    q->number = cursor;
    strcpy(q->body, path);
}

void session_vault_password_request(OperationRequest *q, int action, const char *path,
                                    const char *value) {
    _Static_assert(sizeof(q->body) >= VAULT_CATEGORY_BYTES + 1 + sizeof(q->password),
                   "path, separator and password must fit");
    q->op = 'Y';
    q->action = action;
    snprintf(q->body, sizeof(q->body), "%s|%s", path, value);
}

static int parse_vault_text(OperationRequest *q, const char *text) {
    int query = q->action == VAULT_CMD_SEARCH || q->action == VAULT_CMD_NEWS;
    size_t limit = query ? VAULT_QUERY_BYTES : VAULT_CATEGORY_BYTES;
    if (!*text || !bounded_text_line(text, limit)) {
        return 0;
    }
    strcpy(query ? q->body : q->title, text);
    return 1;
}

static int parse_vault_description(OperationRequest *q, const char *tail) {
    if (!*tail) {
        return 1;
    }
    if (*tail != ' ') {
        return 0;
    }
    const char *text = tail + 1;
    if (!bounded_text_line(text, VAULT_DESCRIPTION_BYTES)) {
        return 0;
    }
    strcpy(q->body, text);
    return 1;
}

static int parse_vault_report(OperationRequest *q, const char *argument) {
    ReportArguments fields;
    if (!report_arguments_parse(argument, 1, &fields)) {
        return 0;
    }
    /* Both omitted and explicit ALL use zero for the vault target.
     * The worker also expects the decimal continuation in the title. */
    q->number = fields.target;
    q->cursor = fields.cursor;
    snprintf(q->title, sizeof(q->title), "%u", fields.cursor);
    return 1;
}

static int parse_vault_path(OperationRequest *q, VaultArguments kind, const char *argument) {
    /* FILEBOARDINFO accepts an empty field. A navigation command with a
     * separator but no path must not silently select the root. */
    if ((kind == VAULT_OPTIONAL_PATH && !*argument) ||
        !bounded_text_line(argument, VAULT_CATEGORY_BYTES)) {
        return 0;
    }
    if (q->action == VAULT_CMD_CHILDREN) {
        session_vault_children_request(q, argument, 0);
    } else if (q->action == VAULT_CMD_BOARDINFO) {
        strcpy(q->title, argument);
    } else {
        return 0;
    }
    return 1;
}

/* Ordinary file commands enforce the file ID limit before checking the suffix.
 * Extended option and metadata parsers also accept the end cursor. */
static int parse_vault_number(OperationRequest *q, VaultArguments kind, const char *argument) {
    const char *tail = NULL;
    if (!decimal_content_prefix(argument, &q->number, &tail) || q->number > VAULT_ID_MAX) {
        return 0;
    }
    switch (kind) {
    case VAULT_OPTIONAL_NUMBER:
    case VAULT_NUMBER:
        return !*tail;
    case VAULT_CONFIRM:
        return !strcmp(tail, " CONFIRM");
    case VAULT_DESCRIPTION:
        return parse_vault_description(q, tail);
    case VAULT_NUMBER_TEXT:
        return *tail == ' ' && parse_vault_text(q, tail + 1);
    default:
        return 0;
    }
}

int session_vault_prepare_request(OperationRequest *q, const RtbbsVaultInput *input) {
    q->op = 'Y';
    q->action = input->action;
    VaultArguments kind = input->arguments;
    const char *argument = input->argument;
    if (kind == VAULT_OPTIONAL_REPORT) {
        return parse_vault_report(q, argument);
    }
    if (!argument) {
        return kind == VAULT_OPTIONAL_NUMBER;
    }
    switch (kind) {
    case VAULT_OPTION_FIELDS:
        return parse_options(q, argument);
    case VAULT_METADATA_FIELDS:
        return parse_vault_metadata(q, argument);
    case VAULT_OPTIONAL_PATH:
        return parse_vault_path(q, kind, argument);
    case VAULT_TEXT:
        if (q->action == VAULT_CMD_BOARDINFO) {
            return parse_vault_path(q, kind, argument);
        }
        return parse_vault_text(q, argument);
    default:
        return parse_vault_number(q, kind, argument);
    }
}
