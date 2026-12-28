#include "session_vault_input.h"
#include "vault_commands.h"
#include "command_word.h"
#include <string.h>

typedef struct {
    RtbbsVaultRoute route;
    const char *name;
    int action;
    VaultArguments arguments;
    int display;
} VaultCommand;

int session_vault_input(RtbbsVaultRoute route, const char *line, RtbbsVaultInput *input) {
    static const VaultCommand commands[] = {
        {RT_VAULT_SERVICE, "FILEBOARDINFO", VAULT_CMD_BOARDINFO, VAULT_TEXT, 1},
        {RT_VAULT_SERVICE, "FILEBOARDSET", VAULT_CMD_BOARDSET, VAULT_TEXT, 0},
        {RT_VAULT_SERVICE, "FILEHISTORY", VAULT_CMD_HISTORY, VAULT_OPTIONAL_REPORT, 1},
        {RT_VAULT_SERVICE, "FILESTATS", VAULT_CMD_STATS, VAULT_OPTIONAL_REPORT, 1},
        {RT_VAULT_NAVIGATION, "FILECHILDREN", VAULT_CMD_CHILDREN, VAULT_OPTIONAL_PATH, 1},
        {RT_VAULT_NAVIGATION, "FILEBOARD", VAULT_CMD_BOARDINFO, VAULT_OPTIONAL_PATH, 1},
        {RT_VAULT_PASSWORD, "FILEBOARDPASS", VAULT_CMD_PASSWORD, VAULT_EXTENDED_ARGUMENT, 0},
        {RT_VAULT_PASSWORD, "FILEUNLOCK", VAULT_CMD_UNLOCK, VAULT_EXTENDED_ARGUMENT, 0},
        {RT_VAULT_OPTIONS, "FILERENAME", VAULT_CMD_RENAME, VAULT_EXTENDED_ARGUMENT, 0},
        {RT_VAULT_OPTIONS, "FILEBOARDOPTIONS", VAULT_CMD_OPTIONS, VAULT_EXTENDED_ARGUMENT, 0},
        {RT_VAULT_METADATA, "FILECOPY", VAULT_CMD_COPY, VAULT_EXTENDED_ARGUMENT, 0},
        {RT_VAULT_METADATA, "FILEOWNER", VAULT_CMD_OWNER, VAULT_EXTENDED_ARGUMENT, 0},
        {RT_VAULT_METADATA, "FILEASCII", VAULT_CMD_ASCII, VAULT_EXTENDED_ARGUMENT, 0},
        {RT_VAULT_METADATA, "FILETYPE", VAULT_CMD_TEXT, VAULT_EXTENDED_ARGUMENT, 1},
        {RT_VAULT_METADATA, "FILEBOARDNAME", VAULT_CMD_BOARDNAME, VAULT_EXTENDED_ARGUMENT, 0},
        {RT_VAULT_METADATA, "FILEBOARDSIGOP", VAULT_CMD_BOARDSIGOP, VAULT_EXTENDED_ARGUMENT, 0},
        {RT_VAULT_METADATA, "FILEINFOEDIT", VAULT_CMD_BOARDEDIT, VAULT_EXTENDED_ARGUMENT, 0},
        {RT_VAULT_COMMAND, "FILES", VAULT_CMD_LIST, VAULT_OPTIONAL_NUMBER, 1},
        {RT_VAULT_COMMAND, "FILEBOARDS", VAULT_CMD_BOARDS, VAULT_OPTIONAL_NUMBER, 1},
        {RT_VAULT_COMMAND, "FILECATEGORIES", VAULT_CMD_CATEGORIES, VAULT_OPTIONAL_NUMBER, 1},
        {RT_VAULT_COMMAND, "FILEAUDIT", VAULT_CMD_AUDIT, VAULT_OPTIONAL_NUMBER, 1},
        {RT_VAULT_COMMAND, "FILE", VAULT_CMD_INFO, VAULT_NUMBER, 1},
        {RT_VAULT_COMMAND, "FILENEWS", VAULT_CMD_NEWS, VAULT_TEXT, 1},
        {RT_VAULT_COMMAND, "FILENEWSFROM", VAULT_CMD_NEWS, VAULT_NUMBER_TEXT, 1},
        {RT_VAULT_COMMAND, "FILESEARCH", VAULT_CMD_SEARCH, VAULT_TEXT, 1},
        {RT_VAULT_COMMAND, "FILESEARCHFROM", VAULT_CMD_SEARCH, VAULT_NUMBER_TEXT, 1},
        {RT_VAULT_COMMAND, "FILESIN", VAULT_CMD_IN, VAULT_TEXT, 1},
        {RT_VAULT_COMMAND, "FILESINFROM", VAULT_CMD_IN, VAULT_NUMBER_TEXT, 1},
        {RT_VAULT_COMMAND, "FILECATEGORY", VAULT_CMD_CATEGORY, VAULT_NUMBER_TEXT, 0},
        {RT_VAULT_COMMAND, "FILEDESC", VAULT_CMD_DESCRIPTION, VAULT_DESCRIPTION, 0},
        {RT_VAULT_COMMAND, "FILEHIDE", VAULT_CMD_HIDE, VAULT_CONFIRM, 0},
        {RT_VAULT_COMMAND, "FILERESTORE", VAULT_CMD_RESTORE, VAULT_CONFIRM, 0},
        {RT_VAULT_COMMAND, "FILEDELETE", VAULT_CMD_DELETE, VAULT_CONFIRM, 0},
    };
    if (strncmp(line, "FILE", 4)) {
        return 0;
    }
    for (size_t i = 0; i < sizeof(commands) / sizeof(*commands); i++) {
        const VaultCommand *command = &commands[i];
        if (command->route != route) {
            continue;
        }
        const char *argument;
        if (!command_exact_argument(line, command->name, &argument)) {
            continue;
        }
        if (!argument && command->arguments != VAULT_OPTIONAL_NUMBER &&
            command->arguments != VAULT_OPTIONAL_PATH &&
            command->arguments != VAULT_OPTIONAL_REPORT) {
            return 0;
        }
        input->action = command->action;
        input->arguments = command->arguments;
        input->display = command->display;
        input->argument = argument;
        return 1;
    }
    return 0;
}
