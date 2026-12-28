#include "session_transfer_input.h"
#include <string.h>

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
        size_t length = strlen(name);
        if (strncmp(line, name, length) || (line[length] && line[length] != ' ')) {
            continue;
        }
        if (!line[length] && command->requires_space && route != RT_TRANSFER_MAIL_ALIAS) {
            return 0;
        }
        input->mode = command->mode;
        input->argument = line[length] ? line + length + 1 : NULL;
        return 1;
    }
    return 0;
}
