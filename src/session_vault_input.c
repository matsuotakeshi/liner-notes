#include "session_vault_input.h"
#include "vault_commands.h"
#include <string.h>

typedef struct {
    const char *name;
    int action;
    VaultArguments arguments;
    int display;
} VaultCommand;

int session_vault_input(const char *line, RtbbsVaultInput *input) {
    static const VaultCommand commands[] = {
        {"FILES", VAULT_CMD_LIST, VAULT_OPTIONAL_NUMBER, 1},
        {"FILEBOARDS", VAULT_CMD_BOARDS, VAULT_OPTIONAL_NUMBER, 1},
        {"FILECATEGORIES", VAULT_CMD_CATEGORIES, VAULT_OPTIONAL_NUMBER, 1},
        {"FILEAUDIT", VAULT_CMD_AUDIT, VAULT_OPTIONAL_NUMBER, 1},
        {"FILE", VAULT_CMD_INFO, VAULT_NUMBER, 1},
        {"FILENEWS", VAULT_CMD_NEWS, VAULT_TEXT, 1},
        {"FILENEWSFROM", VAULT_CMD_NEWS, VAULT_NUMBER_TEXT, 1},
        {"FILESEARCH", VAULT_CMD_SEARCH, VAULT_TEXT, 1},
        {"FILESEARCHFROM", VAULT_CMD_SEARCH, VAULT_NUMBER_TEXT, 1},
        {"FILESIN", VAULT_CMD_IN, VAULT_TEXT, 1},
        {"FILESINFROM", VAULT_CMD_IN, VAULT_NUMBER_TEXT, 1},
        {"FILECATEGORY", VAULT_CMD_CATEGORY, VAULT_NUMBER_TEXT, 0},
        {"FILEDESC", VAULT_CMD_DESCRIPTION, VAULT_DESCRIPTION, 0},
        {"FILEHIDE", VAULT_CMD_HIDE, VAULT_CONFIRM, 0},
        {"FILERESTORE", VAULT_CMD_RESTORE, VAULT_CONFIRM, 0},
        {"FILEDELETE", VAULT_CMD_DELETE, VAULT_CONFIRM, 0},
        {"FILECOPY", VAULT_CMD_COPY, VAULT_METADATA, 0},
        {"FILEOWNER", VAULT_CMD_OWNER, VAULT_METADATA, 0},
        {"FILEASCII", VAULT_CMD_ASCII, VAULT_METADATA, 0},
        {"FILETYPE", VAULT_CMD_TEXT, VAULT_METADATA, 1},
        {"FILEBOARDNAME", VAULT_CMD_BOARDNAME, VAULT_METADATA, 0},
        {"FILEBOARDSIGOP", VAULT_CMD_BOARDSIGOP, VAULT_METADATA, 0},
        {"FILEINFOEDIT", VAULT_CMD_BOARDEDIT, VAULT_METADATA, 0},
    };
    if (strncmp(line, "FILE", 4)) {
        return 0;
    }
    const char *space = strchr(line, ' ');
    size_t length = space ? (size_t)(space - line) : strlen(line);
    for (size_t i = 0; i < sizeof(commands) / sizeof(*commands); i++) {
        const VaultCommand *command = &commands[i];
        if (!space && command->arguments != VAULT_OPTIONAL_NUMBER) {
            continue;
        }
        if (strlen(command->name) == length && !memcmp(line, command->name, length)) {
            input->action = command->action;
            input->arguments = command->arguments;
            input->display = command->display;
            input->argument = space ? space + 1 : NULL;
            return 1;
        }
    }
    return 0;
}
