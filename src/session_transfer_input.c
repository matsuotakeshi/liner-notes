#include "session_transfer_input.h"
#include "command_word.h"
#include "batch_core.h"
#include "bounded_text.h"
#include "decimal_input.h"
#include "vault_types.h"

enum {
    TRANSFER_NAME_MAX = 80,
    TRANSFER_PATH_TEXT_MAX = BATCH_PATH_MAX + 1 + VAULT_DESCRIPTION_BYTES
};
_Static_assert((int)TRANSFER_PATH_TEXT_MAX <= TRANSFER_TEXT_MAX &&
                   (int)TRANSFER_NAME_MAX <= TRANSFER_TEXT_MAX,
               "all argument limits must fit the connection text buffer");

typedef struct {
    const char *name;
    TransferMode mode;
    RtbbsTransferRoute route;
    int requires_space;
    int mail_alias;
} TransferCommand;

static const TransferCommand commands[] = {
    {"DOWNLOAD", VAULT_DOWNLOAD, RT_TRANSFER_PROTOCOL, 1, 0},
    {"UPLOAD", VAULT_UPLOAD_IN, RT_TRANSFER_PROTOCOL, 1, 0},
    {"UPLOADBATCH", VAULT_UPLOAD_BATCH, RT_TRANSFER_PROTOCOL, 1, 0},
    {"ZDOWNLOAD", VAULT_DOWNLOAD, RT_TRANSFER_DIRECT, 1, 0},
    {"ZUPLOAD", VAULT_UPLOAD, RT_TRANSFER_DIRECT, 0, 0},
    {"ZUPLOADIN", VAULT_UPLOAD_IN, RT_TRANSFER_DIRECT, 1, 0},
    {"ZUPLOADBATCH", VAULT_UPLOAD_BATCH, RT_TRANSFER_DIRECT, 0, 0},
    {"ZUPLOADBATCHRESUME", VAULT_RESUME_BATCH, RT_TRANSFER_DIRECT, 0, 0},
    {"ZRESUME", VAULT_RESUME, RT_TRANSFER_DIRECT, 0, 0},
    {"ZMAILRESUME", MAIL_RESUME, RT_TRANSFER_DIRECT, 0, 0},
    {"ZMAILUPLOAD", MAIL_UPLOAD, RT_TRANSFER_DIRECT, 0, 1},
    {"ZMAILDOWNLOAD", MAIL_DOWNLOAD, RT_TRANSFER_DIRECT, 1, 1},
    {"ZMAILUPLOADBATCH", MAIL_UPLOAD_BATCH, RT_TRANSFER_MAIL_BATCH, 0, 1},
    {"ZMAILRESUMEBATCH", MAIL_RESUME_BATCH, RT_TRANSFER_MAIL_BATCH, 0, 0},
    {"ZMAILDOWNLOADALL", MAIL_SEND_BATCH, RT_TRANSFER_MAIL_LIST, 1, 1},
};

int session_transfer_input(RtbbsTransferRoute route, const char *line, RtbbsTransferInput *input) {
    for (size_t i = 0; i < sizeof(commands) / sizeof(*commands); i++) {
        const TransferCommand *command = &commands[i];
        const char *name = command->name;
        if (route == RT_TRANSFER_MAIL_ALIAS) {
            if (!command->mail_alias) {
                continue;
            }
            /* Only these four aliases re-enter dispatch with a leading Z.
             * Enforce the separator on the mapped command, not the alias. */
            name++;
        } else if (route != command->route) {
            continue;
        }
        const char *argument;
        if (!command_exact_argument(line, name, &argument)) {
            continue;
        }
        if (!argument && command->requires_space && route != RT_TRANSFER_MAIL_ALIAS) {
            return 0;
        }
        input->mode = command->mode;
        input->argument = argument;
        return 1;
    }
    return 0;
}

/** Only the direct download verbs allow a separator and an optional name. */
static int download_argument(const char *argument, uint32_t *id, const char **name) {
    const char *tail;
    if (!decimal_content_prefix(argument, id, &tail) || *id > VAULT_ID_MAX) {
        return 0;
    }
    if (!name) {
        return !*tail;
    }
    if (*tail && *tail != ' ') {
        return 0;
    }
    *name = *tail ? tail + 1 : "";
    return 1;
}

/** Only ZUPLOADIN imposes a separate description limit. Resume and batch commands
 * bound the path and the combined argument, including the optional separator. */
static int vault_argument(const char *text, TransferMode mode) {
    size_t path = strcspn(text, "|");
    if (!path || path > BATCH_PATH_MAX) {
        return 0;
    }
    return mode != VAULT_UPLOAD_IN || !text[path] ||
           bounded_text_fits(text + path + 1, VAULT_DESCRIPTION_BYTES);
}

/** Selected-protocol uploads carry the full text, not a direct ZUPLOADIN path. */
static int protocol_arguments(RtbbsTransferInput input, RtbbsTransferArguments *out) {
    if (!input.argument) {
        return 0;
    }
    if (input.mode == VAULT_DOWNLOAD) {
        uint32_t id;
        if (!download_argument(input.argument, &id, NULL)) {
            return 0;
        }
        *out = (RtbbsTransferArguments){.text = "", .id = id};
        return 1;
    }
    if ((input.mode != VAULT_UPLOAD_IN && input.mode != VAULT_UPLOAD_BATCH) ||
        !bounded_text_line(input.argument, TRANSFER_TEXT_MAX)) {
        return 0;
    }
    *out = (RtbbsTransferArguments){.text = input.argument};
    return 1;
}

/** The caller resolves omitted resume paths. Only a new batch defaults to root. */
static int direct_arguments(RtbbsTransferInput input, RtbbsTransferArguments *out) {
    TransferMode mode = input.mode;
    const char *argument = input.argument;
    const char *text = argument ? argument : "";
    size_t limit = TRANSFER_NAME_MAX;
    uint32_t id = 0;
    switch (mode) {
    case VAULT_DOWNLOAD:
    case MAIL_DOWNLOAD:
        if (!download_argument(text, &id, &text)) {
            return 0;
        }
        limit = mode == MAIL_DOWNLOAD ? TRANSFER_TEXT_MAX : TRANSFER_NAME_MAX;
        break;
    case VAULT_UPLOAD_IN:
    case VAULT_UPLOAD_BATCH:
    case VAULT_RESUME:
    case VAULT_RESUME_BATCH:
        if (!argument && mode == VAULT_UPLOAD_BATCH) {
            text = "-";
        }
        if (!vault_argument(text, mode)) {
            return 0;
        }
        limit = TRANSFER_PATH_TEXT_MAX;
        break;
    case MAIL_UPLOAD:
    case MAIL_RESUME:
        limit = TRANSFER_TEXT_MAX;
        break;
    case MAIL_UPLOAD_BATCH:
    case MAIL_RESUME_BATCH:
        break;
    case VAULT_UPLOAD:
        break;
    default:
        return 0;
    }
    if (!bounded_text_line(text, limit)) {
        return 0;
    }
    *out = (RtbbsTransferArguments){.text = text, .id = id};
    return 1;
}

int session_transfer_arguments(RtbbsTransferRoute route, RtbbsTransferInput input,
                               RtbbsTransferArguments *out) {
    switch (route) {
    case RT_TRANSFER_MAIL_LIST: {
        /* A message number, not a vault ID. No file name may follow it. */
        uint32_t id;
        const char *tail;
        if (input.mode != MAIL_SEND_BATCH || !input.argument ||
            !decimal_content_prefix(input.argument, &id, &tail) || *tail) {
            return 0;
        }
        *out = (RtbbsTransferArguments){.id = id, .text = ""};
        return 1;
    }
    case RT_TRANSFER_PROTOCOL:
        return protocol_arguments(input, out);
    case RT_TRANSFER_DIRECT:
    case RT_TRANSFER_MAIL_BATCH:
        return direct_arguments(input, out);
    default:
        return 0;
    }
}

RtbbsBatchInput session_batch_input(const char *line) {
    if (!line || !strcmp(line, "LIST")) {
        return (RtbbsBatchInput){.action = RT_BATCH_LIST};
    }
    if (!strcmp(line, "CLEAR")) {
        return (RtbbsBatchInput){.action = RT_BATCH_CLEAR};
    }
    if (!strcmp(line, "SEND")) {
        return (RtbbsBatchInput){.action = RT_BATCH_SEND};
    }
    const char *argument;
    if (command_exact_argument(line, "MATCH", &argument) && argument) {
        return (RtbbsBatchInput){.action = RT_BATCH_MATCH, .text = argument};
    }
    if (command_exact_argument(line, "COPY", &argument) && argument) {
        return (RtbbsBatchInput){.action = RT_BATCH_COPY, .text = argument};
    }
    RtbbsBatchAction action;
    if (command_exact_argument(line, "ADD", &argument)) {
        action = RT_BATCH_ADD;
    } else if (command_exact_argument(line, "REMOVE", &argument)) {
        action = RT_BATCH_REMOVE;
    } else {
        return (RtbbsBatchInput){.action = RT_BATCH_INVALID};
    }
    uint32_t id;
    if (!argument || !decimal_bounded_field(argument, 1, VAULT_ID_MAX, &id)) {
        return (RtbbsBatchInput){.action = RT_BATCH_INVALID};
    }
    return (RtbbsBatchInput){.action = action, .id = id};
}
